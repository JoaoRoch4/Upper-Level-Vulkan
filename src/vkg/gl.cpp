#include "gl.hpp"
#include <bit>
#include <format>
#include <string>
#include <vector>

namespace vkg
{
    namespace
    {
        detail::Gl g_gl;           // GL functions are the same for every context of one driver
        bool       g_ready = false;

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

    auto detail::gl() noexcept -> const Gl& { return g_gl; }

    auto ready() noexcept -> bool { return g_ready; }

    auto init(GetProc get) -> Result<void>
    {
        if (get == nullptr) return std::unexpected{ Error{ .kind = ErrorKind::Missing, .message = "vkg::init: no loader" } };
        detail::Gl               gl;
        std::vector<std::string> missing;
        load(gl.GetError, "glGetError", get, missing);
        load(gl.GetIntegerv, "glGetIntegerv", get, missing);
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
        load(gl.TexParameteri, "glTexParameteri", get, missing);
        load(gl.GenFramebuffers, "glGenFramebuffers", get, missing);
        load(gl.DeleteFramebuffers, "glDeleteFramebuffers", get, missing);
        load(gl.BindFramebuffer, "glBindFramebuffer", get, missing);
        load(gl.FramebufferTexture2D, "glFramebufferTexture2D", get, missing);
        load(gl.CheckFramebufferStatus, "glCheckFramebufferStatus", get, missing);
        load(gl.ReadPixels, "glReadPixels", get, missing);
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
        load(gl.DispatchCompute, "glDispatchCompute", get, missing);
        if (!missing.empty())
        {
            std::string names;
            for (const auto& n : missing) names += (names.empty() ? "" : ", ") + n;
            return std::unexpected{ Error{ .kind = ErrorKind::Missing, .message = "GL functions not found (a GLES 3.2 context must be current)", .output = names } };
        }
        g_gl    = gl;
        g_ready = true;
        return {};
    }

    auto Error::report() const -> std::string
    {
        std::string out = std::format("vkg: {}: {}\n", to_string(kind), message);
        if (!file.empty()) out += std::format("  file     {}\n", file);
        if (!output.empty()) out += std::format("  output\n    {}\n", output);
        return out;
    }
}
