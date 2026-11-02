#pragma once
#include "annotations.hpp"
#include "image_state.hpp"
#include <cstdint>

namespace vkl
{
    /** Where an image lands inside a target, in target pixels. */
    struct VKL_REFLECT Rect
    {
        std::int32_t  x;   ///< Left edge in the target, texels
        std::int32_t  y;   ///< Top edge in the target, texels
        std::uint32_t w;   ///< Width of the fitted image
        std::uint32_t h;   ///< Height of the fitted image
        friend constexpr auto operator==(const Rect&, const Rect&) -> bool = default;
    };

    /**
     * Largest rect with src's aspect ratio that fits in dst, centered
     * (letterbox or pillarbox). Integer math only: instead of comparing
     * sw/sh with dw/dh, it compares sw*dh with sh*dw (no float, no rounding drift).
     */
    constexpr auto fit(vk::Extent2D src, vk::Extent2D dst) noexcept -> Rect
    {
        if (src.width == 0U || src.height == 0U) return {};

        const std::uint64_t sw_dh = std::uint64_t{ src.width } * dst.height;
        const std::uint64_t sh_dw = std::uint64_t{ src.height } * dst.width;
        const bool tall = sw_dh <= sh_dw;   // src is relatively taller: height decides

        const std::uint32_t w = tall ? static_cast<std::uint32_t>(sw_dh / src.height) : dst.width;
        const std::uint32_t h = tall ? dst.height : static_cast<std::uint32_t>(sh_dw / src.width);
        return { static_cast<std::int32_t>((dst.width - w) / 2U),
                 static_cast<std::int32_t>((dst.height - h) / 2U), w, h };
    }

    static_assert(fit({ 1920, 1080 }, { 1280, 1024 }) == Rect{ 0, 152, 1280, 720 });   // letterbox
    static_assert(fit({ 640, 480 }, { 1920, 1080 }) == Rect{ 240, 0, 1440, 1080 });    // pillarbox
    static_assert(fit({ 1920, 1080 }, { 3840, 2160 }) == Rect{ 0, 0, 3840, 2160 });    // same ratio
    static_assert(fit({ 0, 1080 }, { 1280, 720 }) == Rect{});                         // empty source

    void blit_fit(vk::CommandBuffer cmd, ImageState& src, ImageState& dst);
}
