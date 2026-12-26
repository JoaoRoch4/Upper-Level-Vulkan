#pragma once
#include "error.hpp"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/**
 * SPIR-V -> GLSL ES 3.20 (or 3.10) for vkg (the GLES runtime): the same shader source
 * serves Vulkan on the PC and OpenGL ES on Android. Runs at build time
 * (SPIRV-Cross lives in libvkc); the phone only loads the text.
 *
 * The output starts with comment lines vkg reads as reflection
 * (GLSL ES allows comments before #version):
 *   // vkg 1
 *   // vkg stage compute
 *   // vkg local_size 64 1 1
 *   // vkg binding values storage_buffer 0 Values
 *   // vkg push Push 23 8
 *   // vkg member angle 0 4
 *
 * Bindings: GL has no descriptor sets, so (set, binding) becomes the GL
 * binding set * 8 + binding. Each stage is translated alone, and the same
 * Vulkan descriptor lands on the same GL binding in every stage.
 *
 * A video frame from MediaCodec is a samplerExternalOES, which SPIR-V
 * can't express. The source declares it as a sampler2D and names it in a
 * comment; the GLES output gets the external sampler and the extension:
 *   // vkg:external frame
 *   layout(set = 0, binding = 1) uniform sampler2D frame;
 */
namespace vkc::gles
{
    inline constexpr std::uint32_t set_stride   = 8;    ///< GL binding = set * 8 + binding
    inline constexpr std::uint32_t push_binding = 23;   ///< UBO binding of the push constants (ES 3.0 guarantees 24)

    struct Options
    {
        bool flip_y = true;   ///< Same picture as Vulkan on screen (Vulkan's clip-space Y points down, GL's up)
        bool highp  = true;   ///< Default float precision in fragment shaders; mediump is faster on Adreno, at fp16
        std::uint32_t version = 320;   ///< The text's #version ... es: 320 or 310
    };

    /** One entry point as GLSL ES: a GL shader has only one. */
    struct Text
    {
        std::string entry;   ///< Its name in the module ("main", or Slang's "vertexMain")
        std::string text;
    };

    /**
     * Every entry point of the module: one from GLSL and HLSL, as many as the
     * file has from Slang, sorted by name. 'source' is the original text, read only for the
     * // vkg:external lines.
     */
    [[nodiscard]] auto translate(std::span<const std::uint32_t> words, std::string_view source, const Options& options = {})
        -> Result<std::vector<Text>>;

    /** The entry points' names, sorted: what translate() writes, in its order. */
    [[nodiscard]] auto entry_points(std::span<const std::uint32_t> words) -> Result<std::vector<std::string>>;
}
