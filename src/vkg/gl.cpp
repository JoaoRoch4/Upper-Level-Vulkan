#include "gl.hpp"
#include <owl/async/mutex.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <format>
#include <string>
#include <vector>

namespace vkg
{
    namespace
    {
        /**
         * Tables of GL functions, one per distinct loader answer. A published table
         * is never written again: a glesk::GpuThread and Qt's render thread both call
         * init(), and each may be calling through the current table while the other
         * does. One driver gives one answer, so in practice one slot is used; a few
         * more cover a second loader (eglGetProcAddress and Qt's may give different
         * stubs for the same function). Plain arrays: nothing to destroy at exit,
         * when GL objects may still be calling through them.
         */
        struct Tables
        {
            owl::async::mutex<std::jthread> mutex;
            std::array<detail::Gl, 4> made OWL_GUARDED_BY(mutex){};
            std::size_t               count OWL_GUARDED_BY(mutex) = 0;
        };
        constinit Tables               g_tables;
        const detail::Gl               g_none{};             // before init(): every pointer null
        constinit std::atomic<const detail::Gl*> g_current{ &g_none };

        // What supports() answered, per Format: asked once, forgotten when another table is published
        enum class Known : std::uint8_t { Unasked, Yes, No };
        std::array<std::atomic<Known>, format_count> g_supported{};

        /** Whether the current context lists extension (glGetStringi, GLES 3's way: no one long string). */
        auto has_extension(std::string_view extension) -> bool
        {
            GLint count = 0;
            detail::gl().GetIntegerv(GL_NUM_EXTENSIONS, &count);
            for (GLint i = 0; i < count; ++i)
            {
                const GLubyte* name = detail::gl().GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
                // GLubyte* is unsigned char*: the API's own character type, read as text
                if (name != nullptr && std::string_view{ std::bit_cast<const char*>(name) } == extension) return true;
            }
            return false;
        }

        /** One function through the caller's loader; a missing one is remembered by name. */
        template <typename Fn>
        void load(Fn& slot, const char* name, GetProc get, std::vector<std::string>& missing)
        {
            const Proc found = get(name);
            // Every PFNGL* is a function pointer of the same size as Proc: bit_cast is the only cast that fits
            slot = std::bit_cast<Fn>(found);
            if (found == nullptr) missing.emplace_back(name);
        }
    }

    auto detail::gl() noexcept -> const Gl& { return *g_current.load(std::memory_order_acquire); }

    auto ready() noexcept -> bool { return g_current.load(std::memory_order_acquire) != &g_none; }

    auto init(GetProc get) -> Result<void>
    {
        if (get == nullptr) return std::unexpected{ Error{ .kind = ErrorKind::Missing, .message = "vkg::init: no loader" } };
        detail::Gl               gl;
        std::vector<std::string> missing;
        load(gl.GetError, "glGetError", get, missing);
        load(gl.GetIntegerv, "glGetIntegerv", get, missing);
        load(gl.GetStringi, "glGetStringi", get, missing);
        load(gl.Enable, "glEnable", get, missing);
        load(gl.Disable, "glDisable", get, missing);
        load(gl.BlendFunc, "glBlendFunc", get, missing);
        load(gl.CullFace, "glCullFace", get, missing);
        load(gl.DepthMask, "glDepthMask", get, missing);
        load(gl.Viewport, "glViewport", get, missing);
        load(gl.GenBuffers, "glGenBuffers", get, missing);
        load(gl.DeleteBuffers, "glDeleteBuffers", get, missing);
        load(gl.BindBuffer, "glBindBuffer", get, missing);
        load(gl.BindBufferBase, "glBindBufferBase", get, missing);
        load(gl.BufferData, "glBufferData", get, missing);
        load(gl.BufferSubData, "glBufferSubData", get, missing);
        load(gl.MapBufferRange, "glMapBufferRange", get, missing);
        load(gl.UnmapBuffer, "glUnmapBuffer", get, missing);
        load(gl.GenTextures, "glGenTextures", get, missing);
        load(gl.DeleteTextures, "glDeleteTextures", get, missing);
        load(gl.BindTexture, "glBindTexture", get, missing);
        load(gl.ActiveTexture, "glActiveTexture", get, missing);
        load(gl.TexStorage2D, "glTexStorage2D", get, missing);
        load(gl.TexSubImage2D, "glTexSubImage2D", get, missing);
        load(gl.CompressedTexSubImage2D, "glCompressedTexSubImage2D", get, missing);
        load(gl.TexParameteri, "glTexParameteri", get, missing);
        load(gl.GenFramebuffers, "glGenFramebuffers", get, missing);
        load(gl.DeleteFramebuffers, "glDeleteFramebuffers", get, missing);
        load(gl.BindFramebuffer, "glBindFramebuffer", get, missing);
        load(gl.FramebufferTexture2D, "glFramebufferTexture2D", get, missing);
        load(gl.CheckFramebufferStatus, "glCheckFramebufferStatus", get, missing);
        load(gl.ReadPixels, "glReadPixels", get, missing);
        load(gl.GenRenderbuffers, "glGenRenderbuffers", get, missing);
        load(gl.DeleteRenderbuffers, "glDeleteRenderbuffers", get, missing);
        load(gl.BindRenderbuffer, "glBindRenderbuffer", get, missing);
        load(gl.RenderbufferStorageMultisample, "glRenderbufferStorageMultisample", get, missing);
        load(gl.FramebufferRenderbuffer, "glFramebufferRenderbuffer", get, missing);
        load(gl.BlitFramebuffer, "glBlitFramebuffer", get, missing);
        load(gl.InvalidateFramebuffer, "glInvalidateFramebuffer", get, missing);
        load(gl.ColorMask, "glColorMask", get, missing);
        load(gl.DepthFunc, "glDepthFunc", get, missing);
        load(gl.ClearColor, "glClearColor", get, missing);
        load(gl.ClearDepthf, "glClearDepthf", get, missing);
        load(gl.Clear, "glClear", get, missing);
        load(gl.FenceSync, "glFenceSync", get, missing);
        load(gl.ClientWaitSync, "glClientWaitSync", get, missing);
        load(gl.DeleteSync, "glDeleteSync", get, missing);
        load(gl.MemoryBarrier, "glMemoryBarrier", get, missing);
        load(gl.CreateShader, "glCreateShader", get, missing);
        load(gl.ShaderSource, "glShaderSource", get, missing);
        load(gl.CompileShader, "glCompileShader", get, missing);
        load(gl.GetShaderiv, "glGetShaderiv", get, missing);
        load(gl.GetShaderInfoLog, "glGetShaderInfoLog", get, missing);
        load(gl.DeleteShader, "glDeleteShader", get, missing);
        load(gl.CreateProgram, "glCreateProgram", get, missing);
        load(gl.AttachShader, "glAttachShader", get, missing);
        load(gl.LinkProgram, "glLinkProgram", get, missing);
        load(gl.GetProgramiv, "glGetProgramiv", get, missing);
        load(gl.GetProgramInfoLog, "glGetProgramInfoLog", get, missing);
        load(gl.DeleteProgram, "glDeleteProgram", get, missing);
        load(gl.UseProgram, "glUseProgram", get, missing);
        load(gl.GetUniformIndices, "glGetUniformIndices", get, missing);
        load(gl.GetActiveUniformsiv, "glGetActiveUniformsiv", get, missing);
        load(gl.GenVertexArrays, "glGenVertexArrays", get, missing);
        load(gl.DeleteVertexArrays, "glDeleteVertexArrays", get, missing);
        load(gl.BindVertexArray, "glBindVertexArray", get, missing);
        load(gl.DrawArrays, "glDrawArrays", get, missing);
        load(gl.DrawArraysInstanced, "glDrawArraysInstanced", get, missing);
        load(gl.DrawElements, "glDrawElements", get, missing);
        load(gl.EnableVertexAttribArray, "glEnableVertexAttribArray", get, missing);
        load(gl.VertexAttribPointer, "glVertexAttribPointer", get, missing);
        load(gl.DispatchCompute, "glDispatchCompute", get, missing);
        if (!missing.empty())
        {
            std::string names;
            for (const auto& n : missing) names += (names.empty() ? "" : ", ") + n;
            return std::unexpected{ Error{ .kind = ErrorKind::Missing, .message = "GL functions not found (a GLES 3.2 context must be current)", .output = names } };
        }

        const owl::async::lock lock{ g_tables.mutex };
        const std::span<detail::Gl> made{ g_tables.made.data(), g_tables.count };
        const auto                  same  = std::ranges::find(made, gl);
        const detail::Gl*           table = same == made.end() ? nullptr : std::to_address(same);
        if (table == nullptr)
        {
            if (g_tables.count == g_tables.made.size())
                return std::unexpected{ Error{ .kind = ErrorKind::Limit, .message = "vkg::init: too many different GL loaders in one process" } };
            g_tables.made[g_tables.count] = gl;
            table                         = &g_tables.made[g_tables.count++];
        }
        // The same table again (a second context of the same driver) changes nothing for whoever is using it
        if (g_current.exchange(table, std::memory_order_acq_rel) != table)
            for (auto& known : g_supported) known.store(Known::Unasked, std::memory_order_relaxed);
        return {};
    }

    auto supports(Format format) -> bool
    {
        if (!ready()) return false;
        auto& known = g_supported.at(static_cast<std::size_t>(format));
        if (const Known answer = known.load(std::memory_order_relaxed); answer != Known::Unasked) return answer == Known::Yes;
        bool has = false;
        switch (format)
        {
            case Format::rgba8:
            case Format::depth24:
            case Format::rgba16f:  has = true; break;   // smooth filtering of half floats is OpenGL ES 3.0's
            case Format::astc_4x4:   // one extension has every block size
            case Format::astc_8x8: has = has_extension("GL_KHR_texture_compression_astc_ldr"); break;
        }
        // Two threads asking at once both get the driver's one answer
        known.store(has ? Known::Yes : Known::No, std::memory_order_relaxed);
        return has;
    }

    auto Error::report() const -> std::string
    {
        std::string out = std::format("vkg: {}: {}\n", to_string(kind), message);
        if (!file.empty()) out += std::format("  file     {}\n", file);
        if (!output.empty()) out += std::format("  output\n    {}\n", output);
        return out;
    }
}
