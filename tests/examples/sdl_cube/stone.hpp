#pragma once
// The cube's stone: three images, each with every smaller size of itself.

#include <owl/sdl/picture.h>

#include <expected>
#include <string>
#include <vector>

/** An image and its halves, the largest first, down to one texel. */
using Pyramid = std::vector<owl::sdl::Picture>;

struct Stone
{
    Pyramid color;    ///< sRGB bytes; halved as light
    Pyramid normal;   ///< Which way the surface leans, X right, Y up
    Pyramid arm;      ///< Occlusion, roughness and metal, one per channel

    /** From examples/qml_cube/textures; the error says which file and why. */
    [[nodiscard]] static auto load() -> std::expected<Stone, std::string>;
};
