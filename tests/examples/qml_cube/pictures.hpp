#pragma once
// The rock's pictures, decoded and with their smaller copies (mipmaps), still in memory.
// Without the copies, a cube smaller than the picture would skip texels, and the stone
// would sparkle as it turns.

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

/** One size of a picture: RGBA8, the first row at the texture's v = 0. */
struct Picture
{
    using Texel = std::array<std::uint8_t, 4>;

    std::uint32_t      width;
    std::uint32_t      height;
    std::vector<Texel> texels;
};

/** Largest first, down to 1x1. */
using Pyramid = std::vector<Picture>;

/** A photographed rock, as the maps physically based rendering asks for. */
struct Pictures
{
    Pyramid color;    ///< What a matte surface sends back, in sRGB
    Pyramid normal;   ///< Where each point faces: x and y along the picture, z out of it
    Pyramid arm;      ///< Ambient occlusion, roughness, metalness

    /** From the program's resources. The error names the file. */
    [[nodiscard]] static auto load() -> std::expected<Pictures, std::string>;
};
