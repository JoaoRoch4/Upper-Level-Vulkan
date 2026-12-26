#include "gl.hpp"
#include <algorithm>
#include <bit>
#include <format>

namespace vkg
{
    using detail::gl;

    namespace
    {
        constexpr auto kind_name(Kind k) noexcept -> std::string_view
        {
            switch (k)
            {
                case Kind::storage_buffer: return "storage buffer";
                case Kind::uniform_buffer: return "uniform buffer";
                case Kind::texture:        return "texture";
                case Kind::external:       return "external texture";
                case Kind::storage_image:  return "storage image";
            }
            return "";
        }

        auto describe(const Binding& b) -> std::string { return std::format("\"{}\" ({} at {})", b.name, kind_name(b.kind), b.gl); }
    }

    auto Bound::fail(Error error) -> Bound&
    {
        if (!error_) error_ = std::move(error);   // the first is the cause
        return *this;
    }

    auto Bound::bind(std::string_view name, const Buffer& buffer) -> Bound&
    {
        const auto it = std::ranges::find_if(program_->bindings, [name](const Binding& b) { return b.named(name); });
        if (it == program_->bindings.end())
        {
            std::string known;
            for (const Binding& b : program_->bindings) known += (known.empty() ? "" : ", ") + describe(b);
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("no binding called \"{}\"; the shaders have: {}", name, known.empty() ? "none" : known) });
        }
        if (it->kind != Kind::storage_buffer && it->kind != Kind::uniform_buffer)
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("{} is not a buffer", describe(*it)) });
        uses_.push_back(Use{ &*it, buffer.id(), it->kind == Kind::storage_buffer ? GLenum{ GL_SHADER_STORAGE_BUFFER } : GLenum{ GL_UNIFORM_BUFFER } });
        return *this;
    }

    auto Bound::bind(std::string_view name, const Texture& texture) -> Bound&
    {
        const auto it = std::ranges::find_if(program_->bindings, [name](const Binding& b) { return b.named(name); });
        if (it == program_->bindings.end()) return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("no binding called \"{}\"", name) });
        if (it->kind != Kind::texture && it->kind != Kind::external)
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("{} is not a texture", describe(*it)) });
        // The sampler type is fixed in the shader: a 2D texture on a samplerExternalOES (or back) samples nothing
        if ((it->kind == Kind::external) != texture.external())
            return fail(Error{ .kind    = ErrorKind::WrongType,
                               .message = std::format("{} needs {} texture", describe(*it), it->kind == Kind::external ? "an external (Texture::adopt_external)" : "a 2D") });
        uses_.push_back(Use{ &*it, texture.id(), texture.target() });
        return *this;
    }

    auto Bound::push_bytes(std::span<const std::byte> bytes) -> Bound&
    {
        if (!program_->push_layout) return fail(Error{ .kind = ErrorKind::WrongType, .message = "push(): the shaders have no push constants" });
        if (bytes.size() > program_->push_layout->size)
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("push(): {} bytes, the block is {}", bytes.size(), program_->push_layout->size) });
        push_.assign(bytes.begin(), bytes.end());
        return *this;
    }

    auto Bound::into(const Target& target) -> Bound&
    {
        framebuffer_ = target.id();
        if (!viewport_) viewport_ = std::array{ target.width(), target.height() };
        return *this;
    }

    auto Bound::viewport(std::uint32_t width, std::uint32_t height) -> Bound&
    {
        viewport_ = std::array{ width, height };
        return *this;
    }

    /** Program, resources and state, in that order; refuses before touching GL if anything is missing. */
    auto Bound::apply(bool graphics) -> Result<void>
    {
        if (error_) return std::unexpected{ *error_ };
        if (graphics == program_->compute)
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = graphics ? "draw() on a compute pipeline" : "dispatch() on a graphics pipeline" } };
        for (const Binding& b : program_->bindings)
            if (std::ranges::none_of(uses_, [&b](const Use& u) { return u.binding == &b; }))
                return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("{} was never bound", describe(b)) } };
        if (program_->push_layout && push_.empty())
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "the shaders read push constants: push() them" } };
        if (graphics && !viewport_) return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "draw() without viewport() or into()" } };

        gl().UseProgram(program_->program);
        for (const Use& u : uses_)
        {
            if (u.binding->kind == Kind::texture || u.binding->kind == Kind::external)
            {
                gl().ActiveTexture(GL_TEXTURE0 + u.binding->gl);   // the unit vkc wrote into layout(binding = ...)
                gl().BindTexture(u.target, u.id);
            }
            else gl().BindBufferBase(u.target, u.binding->gl, u.id);
        }
        if (program_->push_layout)
        {
            gl().BindBuffer(GL_UNIFORM_BUFFER, program_->push);
            gl().BufferSubData(GL_UNIFORM_BUFFER, 0, static_cast<GLsizeiptr>(push_.size()), push_.data());
            gl().BindBufferBase(GL_UNIFORM_BUFFER, program_->push_layout->gl, program_->push);
        }
        if (graphics)
        {
            if (framebuffer_) gl().BindFramebuffer(GL_FRAMEBUFFER, *framebuffer_);
            gl().Viewport(0, 0, static_cast<GLsizei>((*viewport_)[0]), static_cast<GLsizei>((*viewport_)[1]));
            const DrawState& s = program_->state;
            if (s.blend)
            {
                gl().Enable(GL_BLEND);
                gl().BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);   // premultiplied, like Qt Quick
            }
            else gl().Disable(GL_BLEND);
            if (s.cull == Cull::none) gl().Disable(GL_CULL_FACE);
            else
            {
                gl().Enable(GL_CULL_FACE);
                gl().CullFace(s.cull == Cull::back ? GL_BACK : GL_FRONT);
            }
            if (s.depth_test) gl().Enable(GL_DEPTH_TEST);
            else gl().Disable(GL_DEPTH_TEST);
            gl().DepthMask(s.depth_write ? GL_TRUE : GL_FALSE);
            gl().BindVertexArray(program_->vao);
        }
        return {};
    }

    /**
     * The barrier makes every write of this dispatch visible to whatever comes
     * next (a draw sampling it, a map, another dispatch): the same promise vkl's
     * finish_writes makes on Vulkan, at the cost of a little parallelism.
     */
    auto Bound::dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z) -> Result<void>
    {
        if (auto applied = apply(false); !applied) return applied;
        gl().DispatchCompute(x, y, z);
        gl().MemoryBarrier(GL_ALL_BARRIER_BITS);
        return {};
    }

    auto Bound::draw(std::uint32_t vertices, std::uint32_t instances) -> Result<void>
    {
        if (auto applied = apply(true); !applied) return applied;
        if (instances == 1) gl().DrawArrays(program_->state.mode, 0, static_cast<GLsizei>(vertices));
        else gl().DrawArraysInstanced(program_->state.mode, 0, static_cast<GLsizei>(vertices), static_cast<GLsizei>(instances));
        return {};
    }

    auto Bound::draw_indexed(GLuint vertex_array, std::uint32_t first, std::uint32_t count) -> Result<void>
    {
        if (auto applied = apply(true); !applied) return applied;
        gl().BindVertexArray(vertex_array);   // in the place of the program's empty one
        // GL takes the place in the index buffer as a pointer: the same number
        const auto from = std::bit_cast<const void*>(std::size_t{ first } * sizeof(std::uint32_t));
        gl().DrawElements(program_->state.mode, static_cast<GLsizei>(count), GL_UNSIGNED_INT, from);
        gl().BindVertexArray(0);
        return {};
    }
}
