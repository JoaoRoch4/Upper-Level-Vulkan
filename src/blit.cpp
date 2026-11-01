#include <vkl/blit.hpp>
#include <vkl/build.hpp>
#include <vkl/log.hpp>
#include <mutex>

namespace
{
    /**
     * End corner of a blit region: regions are (start, end) points, not
     * offset + size, and a 2D end corner has z = 1 (one layer deep).
     */
    constexpr auto corner(std::int32_t x, std::int32_t y) noexcept -> vk::Offset3D { return { x, y, 1 }; }

    constexpr auto end_of(const vkl::Rect& r) noexcept -> vk::Offset3D
    {
        return corner(r.x + static_cast<std::int32_t>(r.w), r.y + static_cast<std::int32_t>(r.h));
    }

    /**
     * A blit between sRGB and UNORM converts the encoding: an sRGB source
     * written into a UNORM target comes out dark. Legal Vulkan, but almost
     * never what a viewer wants, so debug builds say it once.
     */
    void warn_on_encoding_mismatch([[maybe_unused]] const vkl::ImageState& src,
                                   [[maybe_unused]] const vkl::ImageState& dst)
    {
        if constexpr (vkl::build::debug)
        {
            static std::once_flag once;
            if (vkl::is_srgb(src.format()) != vkl::is_srgb(dst.format()))
            {
                std::call_once(once, [&] {
                    APP_LOG("[blit] {} -> {}: sRGB/UNORM mismatch, colors will shift",
                            vk::to_string(src.format()), vk::to_string(dst.format()));
                });
            }
        }
    }
}

namespace vkl
{
    /**
     * Draws 'src' scaled to fit 'dst', with black bars: no shader, no
     * pipeline, only the GPU's copy hardware (linear filtering on the way).
     * Barriers come from the image states. 'src' is left in the use it was
     * found in (a texture ImGui samples must stay in ShaderRead); 'dst' ends
     * in BlitDst, and its next use() records whatever comes after.
     */
    void blit_fit(vk::CommandBuffer cmd, ImageState& src, ImageState& dst)
    {
        warn_on_encoding_mismatch(src, dst);
        const vke::Use src_before = src.current();
        const Rect     r          = fit(src.extent(), dst.extent());

        src.use(cmd, vke::Use::BlitSrc);
        dst.use(cmd, vke::Use::ClearDst);

        constexpr vk::ClearColorValue black{ 0.0F, 0.0F, 0.0F, 1.0F };
        cmd.clearColorImage(dst.image(), Layout::eCopyDst, black, color_range);   // the bars

        dst.use(cmd, vke::Use::BlitDst);   // clear and blit both write: the table adds the barrier

        const vk::Extent2D   s = src.extent();
        const vk::ImageBlit2 region{
            color_layer, { vk::Offset3D{ 0, 0, 0 }, corner(static_cast<std::int32_t>(s.width), static_cast<std::int32_t>(s.height)) },
            color_layer, { vk::Offset3D{ r.x, r.y, 0 }, end_of(r) },
        };
        cmd.blitImage2(vk::BlitImageInfo2{}
                           .setSrcImage(src.image())
                           .setSrcImageLayout(Layout::eCopySrc)
                           .setDstImage(dst.image())
                           .setDstImageLayout(Layout::eCopyDst)
                           .setRegions(region)
                           .setFilter(vk::Filter::eLinear));   // smooth when scaling

        src.use(cmd, src_before);
    }
}
