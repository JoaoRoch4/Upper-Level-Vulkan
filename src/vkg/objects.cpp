#include "gl.hpp"
#include <algorithm>
#include <cstring>
#include <array>
#include <format>
#include <optional>
#include <string>

namespace vkg
{
    using detail::gl;

    namespace
    {
        /** Restores a framebuffer binding at end of scope: inside Qt's render node, Qt's FBO must stay bound. */
        class FramebufferScope
        {
        public:
            explicit FramebufferScope(GLenum which) : which_{ which }, previous_{ 0 }
            {
                gl().GetIntegerv(which == GL_READ_FRAMEBUFFER ? GL_READ_FRAMEBUFFER_BINDING : GL_DRAW_FRAMEBUFFER_BINDING, &previous_);
            }
            ~FramebufferScope() { gl().BindFramebuffer(which_, static_cast<GLuint>(previous_)); }
            FramebufferScope(const FramebufferScope&)                    = delete;
            auto operator=(const FramebufferScope&) -> FramebufferScope& = delete;

        private:
            GLenum which_;
            GLint  previous_;
        };

        auto not_ready() -> Error { return Error{ .kind = ErrorKind::Missing, .message = "vkg::init() first, with the GL context current" }; }
    }

    // ───────────── Buffer ─────────────

    /** Uploads go through GL_COPY_WRITE_BUFFER: the targets Qt uses (array, element) are left alone. */
    auto Buffer::create(const Desc& desc) -> Result<Buffer>
    {
        if (!ready()) return std::unexpected{ not_ready() };
        if (desc.size == 0) return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "Buffer of 0 bytes" } };
        GLuint id = 0;
        gl().GenBuffers(1, &id);
        gl().BindBuffer(GL_COPY_WRITE_BUFFER, id);
        const GLenum hint = desc.usage == Usage::readback ? GL_STREAM_READ : GL_DYNAMIC_DRAW;
        gl().BufferData(GL_COPY_WRITE_BUFFER, static_cast<GLsizeiptr>(desc.size), desc.data.empty() ? nullptr : desc.data.data(), hint);
        gl().BindBuffer(GL_COPY_WRITE_BUFFER, 0);
        if (const GLenum e = gl().GetError(); e != GL_NO_ERROR)
        {
            gl().DeleteBuffers(1, &id);
            return std::unexpected{ Error{ .kind = ErrorKind::Limit, .message = std::format("glBufferData({} bytes): GL error 0x{:04x}", desc.size, e) } };
        }
        return Buffer{ id, desc.size };
    }

    Buffer::~Buffer()
    {
        if (id_ != 0 && ready()) gl().DeleteBuffers(1, &id_);
    }

    Buffer::Buffer(Buffer&& other) noexcept : id_{ std::exchange(other.id_, 0) }, size_{ other.size_ } {}

    auto Buffer::operator=(Buffer&& other) noexcept -> Buffer&
    {
        if (this != &other)
        {
            if (id_ != 0 && ready()) gl().DeleteBuffers(1, &id_);
            id_   = std::exchange(other.id_, 0);
            size_ = other.size_;
        }
        return *this;
    }

    void Buffer::update(std::span<const std::byte> bytes, std::size_t offset) const
    {
        gl().BindBuffer(GL_COPY_WRITE_BUFFER, id_);
        gl().BufferSubData(GL_COPY_WRITE_BUFFER, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(std::min(bytes.size(), size_ - offset)), bytes.data());
        gl().BindBuffer(GL_COPY_WRITE_BUFFER, 0);
    }

    auto Buffer::read() const -> std::vector<std::byte>
    {
        std::vector<std::byte> out(size_);
        gl().BindBuffer(GL_COPY_READ_BUFFER, id_);
        // Mapping waits for every command writing it: the dispatch's memory barrier made the writes visible
        const void* mapped = gl().MapBufferRange(GL_COPY_READ_BUFFER, 0, static_cast<GLsizeiptr>(size_), GL_MAP_READ_BIT);
        if (mapped != nullptr) std::memcpy(out.data(), mapped, size_);
        gl().UnmapBuffer(GL_COPY_READ_BUFFER);
        gl().BindBuffer(GL_COPY_READ_BUFFER, 0);
        return out;
    }

    // ───────────── Texture ─────────────

    namespace
    {
        /** The GL internal format of a Format (the sized one TexStorage2D wants). */
        constexpr auto internal_format(Format format) noexcept -> GLenum
        {
            switch (format)
            {
                case Format::rgba8:    return GL_RGBA8;
                case Format::astc_4x4: return GL_COMPRESSED_RGBA_ASTC_4x4;   // 0x93B0, core in GLES 3.2
                case Format::astc_8x8: return GL_COMPRESSED_RGBA_ASTC_8x8;   // 0x93B7
                case Format::rgba16f:  return GL_RGBA16F;
                case Format::depth24:  return GL_DEPTH_COMPONENT24;
            }
            std::unreachable();
        }
        static_assert(internal_format(Format::astc_4x4) == 0x93B0);
        static_assert(internal_format(Format::astc_8x8) == 0x93B7);

        auto refused(std::string message) -> Error { return Error{ .kind = ErrorKind::WrongType, .message = std::move(message) }; }

        /**
         * Why levels can't make a texture of format, or nothing: every level
         * next_level() of the one before and with exactly level_bytes() bytes.
         * An RGBA8 level may come without bytes (storage only); an ASTC one can't.
         */
        auto check_levels(Format format, std::span<const Level> levels) -> std::optional<Error>
        {
            if (levels.empty() || levels[0].width == 0 || levels[0].height == 0) return refused("a texture needs a level of at least 1x1");
            for (std::size_t i = 0; i < levels.size(); ++i)
            {
                const Level& level = levels[i];
                if (i > 0)
                {
                    const std::uint32_t w = next_level(levels[i - 1].width), h = next_level(levels[i - 1].height);
                    if (level.width != w || level.height != h)
                        return refused(std::format("level {} is {}x{}: after {}x{} comes {}x{}", i, level.width, level.height, levels[i - 1].width, levels[i - 1].height, w, h));
                }
                const std::size_t want = level_bytes(format, level.width, level.height);
                // A render target's, filled later; how far is only ever drawn
                const bool        none_ok = (format == Format::rgba8 || format == Format::depth24) && level.bytes.empty();
                if (format == Format::depth24 && !none_ok) return refused("a depth texture is drawn, not sent");
                if (!none_ok && level.bytes.size() != want)
                    return refused(std::format("level {} ({}x{}) has {} bytes, {} wants {}", i, level.width, level.height, level.bytes.size(), to_string(format), want));
            }
            return std::nullopt;
        }
    }

    auto Texture::create(const Desc& desc) -> Result<Texture>
    {
        if (!ready()) return std::unexpected{ not_ready() };
        // One level from width, height and pixels when no levels were given
        const std::array               one{ Level{ .width = desc.width, .height = desc.height, .bytes = desc.pixels } };
        const std::span<const Level>   levels = desc.levels.empty() ? std::span<const Level>{ one } : desc.levels;
        if (auto why = check_levels(desc.format, levels)) return std::unexpected{ std::move(*why) };
        if (!supports(desc.format))
            return std::unexpected{ Error{ .kind = ErrorKind::Missing, .message = "this GL samples no ASTC (no GL_KHR_texture_compression_astc_ldr)" } };

        const auto count = static_cast<GLsizei>(levels.size());
        const auto width = levels[0].width, height = levels[0].height;
        GLuint id = 0;
        gl().GenTextures(1, &id);
        gl().BindTexture(GL_TEXTURE_2D, id);
        gl().TexStorage2D(GL_TEXTURE_2D, count, internal_format(desc.format), static_cast<GLsizei>(width), static_cast<GLsizei>(height));   // immutable: one allocation
        for (GLint i = 0; i < count; ++i)
        {
            const Level& level = levels[static_cast<std::size_t>(i)];
            if (level.bytes.empty()) continue;   // Filled later: a render target
            const auto w = static_cast<GLsizei>(level.width), h = static_cast<GLsizei>(level.height);
            if (block_side(desc.format) == 1)
                gl().TexSubImage2D(GL_TEXTURE_2D, i, 0, 0, w, h, GL_RGBA, desc.format == Format::rgba16f ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, level.bytes.data());
            else
                gl().CompressedTexSubImage2D(GL_TEXTURE_2D, i, 0, 0, w, h, internal_format(desc.format), static_cast<GLsizei>(level.bytes.size()), level.bytes.data());
        }
        // With a pyramid, trilinear: the level nearest the drawn size, blended with the next
        gl().TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, count > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        gl().TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, count - 1);
        gl().TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        const GLint past = desc.repeats ? GL_REPEAT : GL_CLAMP_TO_EDGE;
        gl().TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, past);
        gl().TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, past);
        if (desc.format == Format::depth24)
        {
            // Read by a sampler2DShadow: 1 where what is asked is no farther, and between the texels, some of it
            gl().TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            gl().TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        }
        gl().BindTexture(GL_TEXTURE_2D, 0);
        if (const GLenum e = gl().GetError(); e != GL_NO_ERROR)
        {
            gl().DeleteTextures(1, &id);
            return std::unexpected{ Error{ .kind = ErrorKind::Limit, .message = std::format("texture {}x{} ({} levels): GL error 0x{:04x}", width, height, count, e) } };
        }
        return Texture{ id, width, height, false, true, static_cast<std::uint32_t>(count), desc.format };
    }

    /** External textures allow only linear/nearest filtering and clamp-to-edge (OES_EGL_image_external). */
    auto Texture::adopt_external(GLuint id, std::uint32_t width, std::uint32_t height) -> Texture
    {
        gl().BindTexture(texture_external, id);
        gl().TexParameteri(texture_external, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl().TexParameteri(texture_external, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl().TexParameteri(texture_external, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl().TexParameteri(texture_external, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl().BindTexture(texture_external, 0);
        return Texture{ id, width, height, true, false };
    }

    Texture::~Texture()
    {
        if (owned_ && id_ != 0 && ready()) gl().DeleteTextures(1, &id_);
    }

    Texture::Texture(Texture&& other) noexcept
        : id_{ std::exchange(other.id_, 0) }, width_{ other.width_ }, height_{ other.height_ }, levels_{ other.levels_ }, format_{ other.format_ }, external_{ other.external_ }, owned_{ other.owned_ }
    {
    }

    auto Texture::operator=(Texture&& other) noexcept -> Texture&
    {
        if (this != &other)
        {
            if (owned_ && id_ != 0 && ready()) gl().DeleteTextures(1, &id_);
            id_       = std::exchange(other.id_, 0);
            width_    = other.width_;
            height_   = other.height_;
            levels_   = other.levels_;
            format_   = other.format_;
            external_ = other.external_;
            owned_    = other.owned_;
        }
        return *this;
    }

    // ───────────── Target ─────────────

    auto Target::create(const Texture& picture) -> Result<Target>
    {
        if (!ready()) return std::unexpected{ not_ready() };
        if (picture.external()) return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "an external texture can't be a render target" } };
        const FramebufferScope keep{ GL_DRAW_FRAMEBUFFER };
        GLuint fbo = 0;
        gl().GenFramebuffers(1, &fbo);
        gl().BindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        gl().FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, picture.format() == Format::depth24 ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0,
                                  GL_TEXTURE_2D, picture.id(), 0);
        if (const GLenum status = gl().CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER); status != GL_FRAMEBUFFER_COMPLETE)
        {
            gl().DeleteFramebuffers(1, &fbo);
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("framebuffer incomplete: 0x{:04x}", status) } };
        }
        return Target{ fbo, picture.width(), picture.height() };
    }

    Target::~Target()
    {
        if (fbo_ != 0 && ready()) gl().DeleteFramebuffers(1, &fbo_);
    }

    Target::Target(Target&& other) noexcept : fbo_{ std::exchange(other.fbo_, 0) }, width_{ other.width_ }, height_{ other.height_ } {}

    auto Target::operator=(Target&& other) noexcept -> Target&
    {
        if (this != &other)
        {
            if (fbo_ != 0 && ready()) gl().DeleteFramebuffers(1, &fbo_);
            fbo_    = std::exchange(other.fbo_, 0);
            width_  = other.width_;
            height_ = other.height_;
        }
        return *this;
    }

    // ───────────── Readback ─────────────

    auto Readback::start(const Target& from, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height) -> Result<Readback>
    {
        if (!vkg::ready()) return std::unexpected{ not_ready() };   // qualified: Readback has its own ready()
        if (x + width > from.width() || y + height > from.height())
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "readback rectangle outside the target" } };
        const std::size_t      bytes = std::size_t{ width } * height * 4;
        const FramebufferScope keep{ GL_READ_FRAMEBUFFER };
        GLuint pbo = 0;
        gl().GenBuffers(1, &pbo);
        gl().BindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
        gl().BufferData(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr, GL_STREAM_READ);
        gl().BindFramebuffer(GL_READ_FRAMEBUFFER, from.id());
        // With a pack buffer bound, the last argument is an offset into it: the copy runs on the GPU, no wait
        gl().ReadPixels(static_cast<GLint>(x), static_cast<GLint>(y), static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        gl().BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        const GLsync fence = gl().FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        return Readback{ pbo, fence, bytes };
    }

    Readback::~Readback()
    {
        if (!vkg::ready()) return;   // qualified: inside Readback, ready() is the fence check
        if (fence_ != nullptr) gl().DeleteSync(fence_);
        if (pbo_ != 0) gl().DeleteBuffers(1, &pbo_);
    }

    Readback::Readback(Readback&& other) noexcept
        : pbo_{ std::exchange(other.pbo_, 0) }, fence_{ std::exchange(other.fence_, nullptr) }, bytes_{ other.bytes_ }
    {
    }

    auto Readback::operator=(Readback&& other) noexcept -> Readback&
    {
        if (this != &other)
        {
            if (vkg::ready())   // what the destructor does, without ending this object's lifetime
            {
                if (fence_ != nullptr) gl().DeleteSync(fence_);
                if (pbo_ != 0) gl().DeleteBuffers(1, &pbo_);
            }
            pbo_   = std::exchange(other.pbo_, 0);
            fence_ = std::exchange(other.fence_, nullptr);
            bytes_ = other.bytes_;
        }
        return *this;
    }

    auto Readback::ready() const -> bool
    {
        // Timeout 0 = just look. FLUSH: without it the fence may sit in a command buffer the driver hasn't sent
        const GLenum state = gl().ClientWaitSync(fence_, GL_SYNC_FLUSH_COMMANDS_BIT, 0);
        return state == GL_ALREADY_SIGNALED || state == GL_CONDITION_SATISFIED;
    }

    auto Readback::pixels() const -> std::vector<std::byte>
    {
        while (gl().ClientWaitSync(fence_, GL_SYNC_FLUSH_COMMANDS_BIT, 1'000'000'000) == GL_TIMEOUT_EXPIRED) {}   // 1 s slices
        std::vector<std::byte> out(bytes_);
        gl().BindBuffer(GL_PIXEL_PACK_BUFFER, pbo_);
        const void* mapped = gl().MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(bytes_), GL_MAP_READ_BIT);
        if (mapped != nullptr) std::memcpy(out.data(), mapped, bytes_);
        gl().UnmapBuffer(GL_PIXEL_PACK_BUFFER);
        gl().BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        return out;
    }
}
