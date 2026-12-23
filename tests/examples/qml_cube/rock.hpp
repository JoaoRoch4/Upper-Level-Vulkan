#pragma once

#include <vkg/vkg.hpp>

/** A photographed rock, as the maps physically based rendering asks for. */
struct Rock
{
    vkg::Texture color;    ///< What a matte surface sends back, in sRGB
    vkg::Texture normal;   ///< Where each point faces: x and y along the picture, z out of it
    vkg::Texture arm;      ///< Ambient occlusion, roughness, metalness

    /** Decodes the three pictures and sends them to the GPU: call it on the thread of the context. */
    [[nodiscard]] static auto load() -> vkg::Result<Rock>;
};
