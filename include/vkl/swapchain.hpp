#pragma once
#include "annotations.hpp"
#include "gpu_factory.hpp"
#include "image_state.hpp"
#include "ref_ptr.hpp"
#include <vector>

namespace vke
{
    enum class PresentMode : std::uint8_t
    {
        Fifo,        ///< VSync, always supported, never tears
        Mailbox,     ///< VSync without blocking: newest frame replaces the queued one
        Immediate,   ///< No VSync, may tear, lowest latency
    };

    enum class SwapStatus : std::uint8_t
    {
        Ok,
        Suboptimal,   ///< Presented, but recreate soon (window changed)
        OutOfDate,    ///< Must recreate before the next acquire
        Lost,         ///< Surface or device gone
    };
}

namespace vkl
{
    struct VKL_REFLECT SwapchainDesc
    {
        vk::SurfaceKHR   surface{};                       ///< Not owned (Qt/SDL); must outlive the swapchain
        vk::Extent2D     extent{};                        ///< Window size in physical pixels
        vke::PresentMode mode{ vke::PresentMode::Fifo };   ///< Falls back to Fifo when the surface lacks it
        bool             encoded{ false };                ///< The shaders write sRGB bytes themselves: an UNORM swapchain
    };

    class Swapchain final : public RefCounted<Swapchain>
    {
    public:
        class Key { Key() = default; friend class Swapchain; };

        Swapchain(Key, ref_ptr<GpuContext> ctx, const SwapchainDesc& desc) noexcept;
        ~Swapchain();

        [[nodiscard]] static auto create(ref_ptr<GpuContext> ctx, const SwapchainDesc& desc)
            -> std::expected<ref_ptr<Swapchain>, vk::Result>;

        [[nodiscard]] auto recreate(vk::Extent2D extent) -> std::expected<void, vk::Result>;
        [[nodiscard]] auto recreate(vk::Extent2D extent, vke::PresentMode mode) -> std::expected<void, vk::Result>;
        [[nodiscard]] auto acquire(vk::Semaphore image_ready) -> std::expected<std::uint32_t, vke::SwapStatus>;
        [[nodiscard]] auto present(GpuQueue& queue, std::uint32_t index) -> vke::SwapStatus;

        [[nodiscard]] auto format() const noexcept -> vk::Format { return format_; }
        [[nodiscard]] auto requested_mode() const noexcept -> vke::PresentMode { return mode_; }
        /** What the driver actually runs: FIFO when the requested mode isn't supported. */
        [[nodiscard]] auto present_mode() const noexcept -> vk::PresentModeKHR { return present_mode_; }
        [[nodiscard]] auto extent() const noexcept -> vk::Extent2D { return extent_; }
        [[nodiscard]] auto image_count() const noexcept -> std::uint32_t { return static_cast<std::uint32_t>(states_.size()); }
        [[nodiscard]] auto image(std::uint32_t i) const -> vk::Image { return states_.at(i).image(); }
        /** Tracked state of one image; acquire() resets it to Use::Acquired. */
        [[nodiscard]] auto state(std::uint32_t i) OWL_LIFETIMEBOUND -> ImageState& { return states_.at(i); }
        [[nodiscard]] auto view(std::uint32_t i) const -> vk::ImageView { return views_.at(i).get(); }
        [[nodiscard]] auto present_semaphore(std::uint32_t i) const -> vk::Semaphore { return present_ready_.at(i).get(); }

    private:
        [[nodiscard]] auto build(vk::Extent2D requested) -> std::expected<void, vk::Result>;

        ref_ptr<GpuContext>              ctx_;             // first: device outlives every handle below
        vk::SurfaceKHR                   surface_;
        vke::PresentMode                 mode_;
        bool                             encoded_;         ///< Asked for UNORM: what the shaders write is shown as is
        vk::UniqueSwapchainKHR           swapchain_;
        vk::Format                       format_;
        vk::PresentModeKHR               present_mode_;
        vk::Extent2D                     extent_;
        std::vector<ImageState>          states_;          ///< Images owned by the swapchain itself, never destroyed by us
        std::vector<vk::UniqueImageView> views_;           ///< Declared after swapchain_: destroyed before it
        std::vector<vk::UniqueSemaphore> present_ready_;   ///< One per image: render signals, present waits
    };
}
