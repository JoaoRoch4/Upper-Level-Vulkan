#include <pbr/gl.hpp>
#include "../vkg/gl.hpp"
#include <array>
#include <bit>
#include <cstddef>
#include <format>
#include <utility>

namespace pbr::detail
{
    using vkg::detail::gl;

    namespace
    {
        auto failed(const vkg::Error& error) -> std::unexpected<Error> { return std::unexpected{ Error{ error.report() } }; }

        /** Gives the framebuffer bound at its start back at the end of the scope: making a target binds its own. */
        class Bound
        {
        public:
            Bound() { gl().GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &id_); }
            ~Bound() { gl().BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(id_)); }
            Bound(const Bound&)                    = delete;
            auto operator=(const Bound&) -> Bound& = delete;

        private:
            GLint id_ = 0;
        };

        struct Attribute
        {
            GLint       numbers;
            GLenum      type;
            std::size_t offset;
        };
        /** Vertex, by the locations of renderer.slang's Corner. */
        constexpr std::array attributes{
            Attribute{ .numbers = 4, .type = GL_SHORT, .offset = offsetof(Vertex, at) },
            Attribute{ .numbers = 4, .type = GL_INT_2_10_10_10_REV, .offset = offsetof(Vertex, normal) },
            Attribute{ .numbers = 4, .type = GL_INT_2_10_10_10_REV, .offset = offsetof(Vertex, tangent) },
            Attribute{ .numbers = 2, .type = GL_UNSIGNED_SHORT, .offset = offsetof(Vertex, uv) },
        };

        template <typename T>
        void send(GLenum target, GLuint buffer, std::span<const T> values)
        {
            gl().BindBuffer(target, buffer);
            gl().BufferData(target, static_cast<GLsizeiptr>(values.size_bytes()), values.data(), GL_STATIC_DRAW);
        }
    }

    GlObject::GlObject(GlKind kind) : kind_{ kind }
    {
        switch (kind_)
        {
            case GlKind::buffer:       gl().GenBuffers(1, &id_); return;
            case GlKind::vertex_array: gl().GenVertexArrays(1, &id_); return;
            case GlKind::framebuffer:  gl().GenFramebuffers(1, &id_); return;
            case GlKind::renderbuffer: gl().GenRenderbuffers(1, &id_); return;
        }
    }

    GlObject::~GlObject()
    {
        if (id_ == 0) return;   // moved from
        switch (kind_)
        {
            case GlKind::buffer:       gl().DeleteBuffers(1, &id_); return;
            case GlKind::vertex_array: gl().DeleteVertexArrays(1, &id_); return;
            case GlKind::framebuffer:  gl().DeleteFramebuffers(1, &id_); return;
            case GlKind::renderbuffer: gl().DeleteRenderbuffers(1, &id_); return;
        }
    }

    GlBackend::Frame::Frame()
    {
        GLint id = 0;
        gl().GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &id);
        framebuffer_ = static_cast<GLuint>(id);
    }

    auto GlBackend::mesh(Device&, const MeshData& data) -> Result<Mesh>
    {
        if (!vkg::ready()) return std::unexpected{ Error{ "vkg::init() first, with the context current" } };
        Mesh made;
        // The array keeps the indices' buffer, and each attribute the vertices'
        gl().BindVertexArray(made.array.id());
        send(GL_ELEMENT_ARRAY_BUFFER, made.indices.id(), data.indices);
        send(GL_ARRAY_BUFFER, made.vertices.id(), data.vertices);
        for (GLuint i = 0; i < attributes.size(); ++i)
        {
            const Attribute& a = attributes.at(i);
            gl().EnableVertexAttribArray(i);
            // GL takes the place in the buffer as a pointer: the same number
            gl().VertexAttribPointer(i, a.numbers, a.type, GL_TRUE, sizeof(Vertex), std::bit_cast<const void*>(a.offset));
        }
        gl().BindVertexArray(0);
        gl().BindBuffer(GL_ARRAY_BUFFER, 0);
        if (const GLenum error = gl().GetError(); error != GL_NO_ERROR)
            return std::unexpected{ Error{ std::format("a mesh of {} vertices: GL error 0x{:04x}", data.vertices.size(), error) } };
        return made;
    }

    auto GlBackend::texture(Device&, const Picture& picture) -> Result<Texture>
    {
        if (picture.width == 0)
        {
            auto file = vkg::Texture::from_ktx2(picture.bytes, picture.repeats);
            if (!file) return failed(file.error());
            return std::move(*file);
        }
        const auto levels = pyramid(picture);
        if (!levels) return std::unexpected{ levels.error() };
        std::vector<vkg::Level> sent;
        for (const Level& level : *levels) sent.push_back({ .width = level.width, .height = level.height, .bytes = level.bytes });
        auto made = vkg::Texture::create({ .width = picture.width, .height = picture.height, .levels = sent, .repeats = picture.repeats });
        if (!made) return failed(made.error());
        return std::move(*made);
    }

    auto GlBackend::target(Device&, const TargetDesc& desc) -> Result<Target>
    {
        const Bound before;
        auto picture = vkg::Texture::create({ .width = desc.width, .height = desc.height, .format = desc.shadow ? vkg::Format::depth24 : vkg::Format::rgba8 });
        if (!picture) return failed(picture.error());
        auto whole = vkg::Target::create(*picture);
        if (!whole) return failed(whole.error());
        Target made{ .picture = std::move(*picture), .whole = std::move(*whole), .averaged = desc.samples > 1, .shadow = desc.shadow };
        if (desc.shadow) return made;   // Its picture is its depth

        const auto attach = [&desc](const GlObject& surface, GLenum format, GLenum as) {
            gl().BindRenderbuffer(GL_RENDERBUFFER, surface.id());
            // One sample is none at all
            gl().RenderbufferStorageMultisample(GL_RENDERBUFFER, desc.samples > 1 ? static_cast<GLsizei>(desc.samples) : 0, format,
                                                static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height));
            gl().FramebufferRenderbuffer(GL_FRAMEBUFFER, as, GL_RENDERBUFFER, surface.id());
        };
        gl().BindFramebuffer(GL_FRAMEBUFFER, made.averaged ? made.samples.id() : made.whole.id());
        if (made.averaged) attach(made.color, GL_RGBA8, GL_COLOR_ATTACHMENT0);
        attach(made.depth, GL_DEPTH_COMPONENT24, GL_DEPTH_ATTACHMENT);
        if (const GLenum status = gl().CheckFramebufferStatus(GL_FRAMEBUFFER); status != GL_FRAMEBUFFER_COMPLETE)
            return std::unexpected{ Error{ std::format("a target of {}x{} with {} samples: status 0x{:04x}", desc.width, desc.height, desc.samples, status) } };
        return made;
    }

    auto GlBackend::most_samples(const Device&) -> std::uint32_t
    {
        GLint most = 1;
        gl().GetIntegerv(GL_MAX_SAMPLES, &most);
        return static_cast<std::uint32_t>(most);
    }

    auto GlBackend::pipeline(Device&, const PipelineDesc& desc) -> Result<Pipeline>
    {
        const bool             skin  = desc.program == Program::skin;
        const std::string_view names[]{ desc.code ? "ownVertex" : skin ? "skinVertex" : "sunVertex", skin ? "skinFragment" : "sunFragment" };
        auto vertex = vkg::shader<vkg::Stage::vertex>::from_text(std::string{ gles_text(names[0]) }, std::string{ names[0] });
        if (!vertex) return failed(vertex.error());
        auto fragment = vkg::shader<vkg::Stage::fragment>::from_text(std::string{ desc.code ? desc.code->gles : gles_text(names[1]) }, std::string{ names[1] });
        if (!fragment) return failed(fragment.error());
        auto made = Pipeline::create({ .vertex   = std::move(*vertex),
                                       .fragment = std::move(*fragment),
                                       .state    = { .blend = desc.see_through, .depth_test = true, .depth_write = !desc.see_through },
                                       .name     = desc.code ? "pbr own skin" : skin ? "pbr skin" : "pbr shadow" });
        if (!made) return failed(made.error());
        return std::move(*made);
    }

    auto GlBackend::reads(const Pipeline& pipeline, std::string_view name) -> bool
    {
        return std::ranges::any_of(pipeline.data().bindings, [name](const vkg::Binding& one) { return one.name == name; });
    }

    auto GlBackend::block(Device&) -> Result<Block>
    {
        auto made = vkg::Buffer::create({ .size = sizeof(Scene), .usage = vkg::Usage::uniform });
        if (!made) return failed(made.error());
        return std::move(*made);
    }

    auto GlBackend::fill(Device&, Frame&, Block& block, const Scene& scene) -> Result<void>
    {
        block.update(std::as_bytes(std::span{ &scene, 1 }));
        return {};
    }

    void GlBackend::begin(Frame&, Target& target, const Vec4& clear)
    {
        gl().BindFramebuffer(GL_FRAMEBUFFER, target.averaged ? target.samples.id() : target.whole.id());
        gl().Viewport(0, 0, static_cast<GLsizei>(target.whole.width()), static_cast<GLsizei>(target.whole.height()));
        gl().Disable(GL_SCISSOR_TEST);
        gl().ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl().DepthMask(GL_TRUE);
        gl().DepthFunc(GL_LEQUAL);
        gl().ClearColor(clear[0], clear[1], clear[2], clear[3]);
        gl().ClearDepthf(1.0F);
        gl().Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }

    auto GlBackend::draw(Frame&, Target& target, const Pipeline& pipeline, const Block& block, const Item& item, std::span<const Named<Texture>> textures, const Mesh& mesh,
                         std::uint32_t first, std::uint32_t count) -> Result<void>
    {
        auto bound = vkg::use(pipeline);
        bound.bind("scene", block).push(item).viewport(target.whole.width(), target.whole.height());
        for (const auto& [name, texture] : textures) bound.bind(name, *texture);
        if (auto drawn = bound.draw_indexed(mesh.array.id(), first, count); !drawn) return failed(drawn.error());
        return {};
    }

    void GlBackend::end(Frame& frame, Target& target)
    {
        constexpr std::array<GLenum, 2> spent{ GL_DEPTH_ATTACHMENT, GL_COLOR_ATTACHMENT0 };
        const auto                      width = static_cast<GLint>(target.whole.width()), height = static_cast<GLint>(target.whole.height());
        if (target.averaged)
        {
            gl().BindFramebuffer(GL_READ_FRAMEBUFFER, target.samples.id());
            gl().BindFramebuffer(GL_DRAW_FRAMEBUFFER, target.whole.id());
            gl().BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        if (target.shadow)
        {
            gl().BindFramebuffer(GL_FRAMEBUFFER, frame.framebuffer());
            return;
        }
        // A phone's GPU needn't write out of its tiles what nobody reads again
        gl().InvalidateFramebuffer(GL_READ_FRAMEBUFFER, target.averaged ? 2 : 1, spent.data());
        gl().BindFramebuffer(GL_FRAMEBUFFER, frame.framebuffer());
    }
}
