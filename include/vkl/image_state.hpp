#pragma once
#include "barrier.hpp"

namespace vkl
{
    /**
     * An image plus the Use it was last recorded in.
     * use(cmd, next) derives and records the barrier itself, so nobody
     * writes an old layout by hand again.
     *
     * The state is "as recorded": correct as long as command buffers that
     * touch the image are submitted in the order they were recorded, on one
     * queue (true for FrameRing and CommandPool::submit_now).
     *
     * All mips share one Use: a texture is uploaded whole and sampled whole,
     * so its barriers cover every level (per-mip states would only matter for
     * generating mips on the GPU, which vkl doesn't do).
     */
    class ImageState
    {
    public:
        ImageState(vk::Image image, vk::Extent2D extent, vk::Format format, vke::Use initial, std::uint32_t mips = 1) noexcept;

        auto use(vk::CommandBuffer cmd, vke::Use next) -> bool;
        void reset(vke::Use current) noexcept;

        [[nodiscard]] auto image() const noexcept -> vk::Image { return image_; }
        [[nodiscard]] auto extent() const noexcept -> vk::Extent2D { return extent_; }
        [[nodiscard]] auto format() const noexcept -> vk::Format { return format_; }
        [[nodiscard]] auto current() const noexcept -> vke::Use { return current_; }
        [[nodiscard]] auto mips() const noexcept -> std::uint32_t { return mips_; }

    private:
        vk::Image     image_;
        vk::Extent2D  extent_;   ///< Mip 0
        vk::Format    format_;
        vke::Use      current_;
        std::uint32_t mips_;
    };
}
