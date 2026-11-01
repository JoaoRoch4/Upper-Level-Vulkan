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
     */
    class ImageState
    {
    public:
        ImageState(vk::Image image, vk::Extent2D extent, vk::Format format, vke::Use initial) noexcept;

        auto use(vk::CommandBuffer cmd, vke::Use next) -> bool;
        void reset(vke::Use current) noexcept;

        [[nodiscard]] auto image() const noexcept -> vk::Image { return image_; }
        [[nodiscard]] auto extent() const noexcept -> vk::Extent2D { return extent_; }
        [[nodiscard]] auto format() const noexcept -> vk::Format { return format_; }
        [[nodiscard]] auto current() const noexcept -> vke::Use { return current_; }

    private:
        vk::Image    image_;
        vk::Extent2D extent_;
        vk::Format   format_;
        vke::Use     current_;
    };
}
