#pragma once
#include "barrier.hpp"
#include <cstdint>

namespace vkl
{
    /** Where an image lands inside a target, in target pixels. */
    struct Rect
    {
        std::int32_t  x;
        std::int32_t  y;
        std::uint32_t w;
        std::uint32_t h;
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

    // ── texture side ──

    // Read after read needs no memory dependency, only an execution one:
    // src_access stays eNone
    inline constexpr Transition tex_to_blit_src{
        .from       = Layout::eShaderRead,
        .to         = Layout::eCopySrc,
        .src_stage  = Stage::eFrag,
        .src_access = Access::eNone,
        .dst_stage  = Stage::eBlit,
        .dst_access = Access::eCopyRead,
    };

    inline constexpr Transition tex_back_to_read{
        .from       = Layout::eCopySrc,
        .to         = Layout::eShaderRead,
        .src_stage  = Stage::eBlit,
        .src_access = Access::eNone,
        .dst_stage  = Stage::eFrag,
        .dst_access = Access::eSampled,
    };

    // ── target side (a swapchain image) ──

    // Starts at eColorOut: chained to the acquire semaphore wait in FrameRing::submit
    inline constexpr Transition target_to_copy_dst{
        .from       = Layout::eUndef,
        .to         = Layout::eCopyDst,
        .src_stage  = Stage::eColorOut,
        .src_access = Access::eNone,
        .dst_stage  = Stage::eClear | Stage::eBlit,
        .dst_access = Access::eCopyWrite,
    };

    // Clear and blit both write the target: the blit must wait (write-after-write)
    inline constexpr Transition clear_to_blit{
        .from       = Layout::eCopyDst,
        .to         = Layout::eCopyDst,
        .src_stage  = Stage::eClear,
        .src_access = Access::eCopyWrite,
        .dst_stage  = Stage::eBlit,
        .dst_access = Access::eCopyWrite,
    };

    // Blit result becomes the background of a render pass that LOADS it
    // (loadOp eLoad reads the attachment, so both read and write are made visible)
    inline constexpr Transition blit_to_color{
        .from       = Layout::eCopyDst,
        .to         = Layout::eColor,
        .src_stage  = Stage::eBlit,
        .src_access = Access::eCopyWrite,
        .dst_stage  = Stage::eColorOut,
        .dst_access = Access::eColorRead | Access::eColorWrite,
    };

    // Same rule as swap_to_present: dst_stage inside the present semaphore's
    // signal scope, so the layout transition is chained into it
    inline constexpr Transition target_to_present{
        .from       = Layout::eCopyDst,
        .to         = Layout::ePresent,
        .src_stage  = Stage::eBlit,
        .src_access = Access::eCopyWrite,
        .dst_stage  = Stage::eBlit,
        .dst_access = Access::eNone,
    };

    /**
     * Draws 'tex' scaled to fit 'target', with black bars: no shader, no pipeline,
     * only the GPU's copy hardware (linear filtering on the way).
     * tex: in eShaderRead, created with eTransferSrc usage; it returns to eShaderRead.
     * target: any contents; ends in 'finish' (ePresent for a swapchain image).
     */
    inline void blit_fit(vk::CommandBuffer cmd, vk::Image tex, vk::Extent2D tex_size, vk::Image target,
                         vk::Extent2D target_size, const Transition& finish = target_to_present)
    {
        const Rect r = fit(tex_size, target_size);

        transition(cmd, tex, tex_to_blit_src);
        transition(cmd, target, target_to_copy_dst);

        constexpr vk::ClearColorValue black{ 0.0F, 0.0F, 0.0F, 1.0F };
        cmd.clearColorImage(target, Layout::eCopyDst, black, color_range);   // the bars
        transition(cmd, target, clear_to_blit);

        // Blit regions are corner pairs (start, end), not offset + size
        const auto corner = [](std::uint32_t x, std::uint32_t y) {
            return vk::Offset3D{ static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 1 };
        };
        const vk::ImageBlit2 region{
            color_layer, { vk::Offset3D{ 0, 0, 0 }, corner(tex_size.width, tex_size.height) },
            color_layer, { vk::Offset3D{ r.x, r.y, 0 }, vk::Offset3D{ r.x + static_cast<std::int32_t>(r.w),
                                                                     r.y + static_cast<std::int32_t>(r.h), 1 } },
        };
        cmd.blitImage2(vk::BlitImageInfo2{}
                           .setSrcImage(tex)
                           .setSrcImageLayout(Layout::eCopySrc)
                           .setDstImage(target)
                           .setDstImageLayout(Layout::eCopyDst)
                           .setRegions(region)
                           .setFilter(vk::Filter::eLinear));   // smooth when scaling

        transition(cmd, tex, tex_back_to_read);
        transition(cmd, target, finish);
    }
}
