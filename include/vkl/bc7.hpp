#pragma once
#include "vk_config.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

/**
 * BC7 blocks out of RGBA8 pixels, for a desktop's GPU (the user, 2026-12-26: "faz ser compativel com bc
 * pro vk"): 16 bytes a 4x4 block, a fourth of RGBA8, sampled as they are. Made for textures that come as
 * ASTC, which those GPUs don't sample: decoded on the CPU, and made these once, when they are read.
 *
 * Every block is mode 6 (two colors with alpha, and 16 steps between them): one mode to try instead of
 * eight, so it is quick, and what ASTC 8x8 left of a picture is smooth enough for it.
 */
namespace vkl::bc7
{
    inline constexpr std::uint32_t block_side  = 4;
    inline constexpr std::size_t   block_bytes = 16;

    /** What a picture takes: a block on its edge is whole. */
    [[nodiscard]] constexpr auto size_of(vk::Extent2D extent) noexcept -> std::size_t
    {
        return std::size_t{ (extent.width + 3U) / 4U } * ((extent.height + 3U) / 4U) * block_bytes;
    }
    static_assert(size_of({ 8, 8 }) == 64U && size_of({ 5, 1 }) == 32U && size_of({ 1, 1 }) == 16U);

    /**
     * The blocks of tightly packed RGBA8 pixels, row by row. Empty if there aren't as many pixels as
     * extent says. Any thread; it uses some of its own for a large picture.
     */
    [[nodiscard]] auto encode(std::span<const std::byte> pixels, vk::Extent2D extent) -> std::vector<std::byte>;
}
