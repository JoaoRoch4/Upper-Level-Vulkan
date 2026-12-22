#pragma once
#include "error.hpp"
#include <vkl/file.hpp>
#include <vkl/vk_config.hpp>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

namespace vkc
{
    /** The compilers vkc drives. Each runs as a process: found in $VKC_<NAME> first, then in PATH. */
    enum class tool : std::uint8_t
    {
        glslang,   ///< GLSL and HLSL -> SPIR-V (Khronos reference compiler)
        slangc,    ///< Slang -> SPIR-V
        dxc,       ///< HLSL -> SPIR-V (Microsoft's compiler, -spirv)
        clspv,     ///< OpenCL C -> SPIR-V for Vulkan compute (Google)
    };

    struct ToolInfo
    {
        tool                            kind;
        std::string_view                name;
        std::array<std::string_view, 2> executables;   ///< Names tried in PATH, in order ("" = none)
        std::string_view                env;           ///< Variable that overrides the path
        std::string_view                install;       ///< Where to get it
    };

    inline constexpr std::array<ToolInfo, 4> tools{ {
        { tool::glslang, "glslang", { "glslangValidator", "glslang" }, "VKC_GLSLANG",
          "apt install glslang-tools | dnf install glslang | pacman -S glslang | Vulkan SDK" },
        { tool::slangc, "slangc", { "slangc", "" }, "VKC_SLANGC",
          "Vulkan SDK, or github.com/shader-slang/slang/releases" },
        { tool::dxc, "dxc", { "dxc", "" }, "VKC_DXC",
          "Vulkan SDK | pacman -S directx-shader-compiler | github.com/microsoft/DirectXShaderCompiler/releases" },
        { tool::clspv, "clspv", { "clspv", "" }, "VKC_CLSPV", "build from github.com/google/clspv" },
    } };

    [[nodiscard]] constexpr auto info(tool t) noexcept -> const ToolInfo& { return tools[std::to_underlying(t)]; }

    /** Can this tool compile this kind of file? */
    [[nodiscard]] constexpr auto accepts(tool t, vkl::file::type source) noexcept -> bool
    {
        using vkl::file::type;
        switch (t)
        {
            case tool::glslang: return source == type::glsl || source == type::hlsl;
            case tool::slangc:  return source == type::slang;
            case tool::dxc:     return source == type::hlsl;
            case tool::clspv:   return source == type::opencl;
        }
        return false;
    }

    /** First choice per source type. HLSL falls back to glslang when dxc is missing (see build.cpp). */
    [[nodiscard]] constexpr auto default_tool(vkl::file::type source) noexcept -> std::optional<tool>
    {
        using vkl::file::type;
        switch (source)
        {
            case type::glsl:   return tool::glslang;
            case type::hlsl:   return tool::dxc;
            case type::slang:  return tool::slangc;
            case type::opencl: return tool::clspv;
            case type::spirv:  return std::nullopt;   // already compiled
        }
        return std::nullopt;
    }

    static_assert(info(tool::clspv).env == "VKC_CLSPV", "tools[] is in enum order");
    static_assert(accepts(tool::glslang, vkl::file::type::hlsl) && !accepts(tool::dxc, vkl::file::type::glsl));
    static_assert(default_tool(vkl::file::type::slang) == tool::slangc && !default_tool(vkl::file::type::spirv));

    /** The executable: $VKC_<NAME> if set, else the first name found in PATH. */
    [[nodiscard]] auto find(tool t) -> Result<std::filesystem::path>;

    // ───────────── shader stages ─────────────

    enum class Stage : std::uint8_t
    {
        vertex,
        fragment,
        compute,
        geometry,
        tess_control,
        tess_eval,
        task,
        mesh,
    };

    struct StageInfo
    {
        Stage                    kind;
        std::string_view         short_name;   ///< glslang's -S and the file name: blur.comp.glsl
        std::string_view         slang_name;   ///< slangc -stage
        std::string_view         hlsl;         ///< dxc's profile: mesh shaders came with shader model 6.5
        vk::ShaderStageFlagBits  flag;
    };

    inline constexpr std::array<StageInfo, 8> stages{ {
        { Stage::vertex, "vert", "vertex", "vs_6_0", vk::ShaderStageFlagBits::eVertex },
        { Stage::fragment, "frag", "fragment", "ps_6_0", vk::ShaderStageFlagBits::eFragment },
        { Stage::compute, "comp", "compute", "cs_6_0", vk::ShaderStageFlagBits::eCompute },
        { Stage::geometry, "geom", "geometry", "gs_6_0", vk::ShaderStageFlagBits::eGeometry },
        { Stage::tess_control, "tesc", "hull", "hs_6_0", vk::ShaderStageFlagBits::eTessellationControl },
        { Stage::tess_eval, "tese", "domain", "ds_6_0", vk::ShaderStageFlagBits::eTessellationEvaluation },
        { Stage::task, "task", "amplification", "as_6_5", vk::ShaderStageFlagBits::eTaskEXT },
        { Stage::mesh, "mesh", "mesh", "ms_6_5", vk::ShaderStageFlagBits::eMeshEXT },
    } };

    [[nodiscard]] constexpr auto info(Stage s) noexcept -> const StageInfo& { return stages[std::to_underlying(s)]; }

    /** "comp" -> Stage::compute: the stage written in a file name (blur.comp.glsl). */
    [[nodiscard]] constexpr auto stage_from_name(std::string_view name) noexcept -> std::optional<Stage>
    {
        for (const StageInfo& s : stages)
            if (s.short_name == name) return s.kind;
        return std::nullopt;
    }

    static_assert(info(Stage::mesh).short_name == "mesh", "stages[] is in enum order");
    static_assert(stage_from_name("frag") == Stage::fragment && !stage_from_name("pixel"));
}
