#pragma once
#include "annotations.hpp"
#include "command_pool.hpp"
#include "frame.hpp"
#include "swapchain.hpp"
#include <optional>

namespace vkl
{
    /** What a window's Presenter needs: its surface and first size. */
    struct VKL_REFLECT PresenterDesc
    {
        vk::SurfaceKHR   surface{};                        ///< Adopted: the presenter destroys it
        vk::Extent2D     extent{};                         ///< Window size in physical pixels
        vke::PresentMode mode{ vke::PresentMode::Mailbox };
        std::uint32_t    frames_in_flight = 2;
        bool             encoded{ false };                 ///< The shaders write sRGB bytes themselves: an UNORM swapchain
    };

    /**
     * Everything one window needs to show frames: surface, swapchain, its own
     * command pool and frame ring, in the right destruction order.
     *
     * It absorbs what every window loop used to repeat by hand:
     *  - size changes, out-of-date and suboptimal swapchains (recreate on the next begin);
     *  - a 0x0 window (minimized): begin() says "skip this frame";
     *  - a present-mode change requested mid-frame (applied at the next begin).
     *
     *     if (auto f = presenter->begin(window_pixels)) { ...record into f->cmd()...; presenter->present(std::move(*f)); }
     *
     * Several presenters on one device are fine (one per window): their rings
     * share the deletion queue's clock. Draw them one after another on one thread.
     */
    class Presenter final : public RefCounted<Presenter>
    {
    public:
        class Key { Key() = default; friend class Presenter; };

        Presenter(Key, ref_ptr<GpuContext> ctx, vk::SurfaceKHR surface) noexcept;
        ~Presenter();

        [[nodiscard]] static auto create(ref_ptr<GpuContext> ctx, const PresenterDesc& desc)
            -> std::expected<ref_ptr<Presenter>, vk::Result>;

        /** A frame to record, or nothing: minimized, or the swapchain couldn't be rebuilt yet. */
        [[nodiscard]] auto begin(vk::Extent2D window) -> std::optional<Frame>;

        /** Ends the frame; a suboptimal or out-of-date result rebuilds on the next begin. */
        void present(Frame&& frame);

        void set_mode(vke::PresentMode mode) noexcept { pending_mode_ = mode; }
        [[nodiscard]] auto swapchain() const noexcept -> const Swapchain& { return *swap_; }
        [[nodiscard]] auto format() const noexcept -> vk::Format { return swap_->format(); }

    private:
        /** Owns the surface; declared before the swapchain so it is destroyed after it. */
        struct OwnedSurface
        {
            vk::Instance   instance;
            vk::SurfaceKHR surface;
            OwnedSurface(vk::Instance i, vk::SurfaceKHR s) noexcept : instance{ i }, surface{ s } {}
            ~OwnedSurface() { if (surface) instance.destroySurfaceKHR(surface); }
            OwnedSurface(const OwnedSurface&) = delete;
            auto operator=(const OwnedSurface&) -> OwnedSurface& = delete;
        };

        ref_ptr<GpuContext>             ctx_;      // first: the device outlives everything below
        OwnedSurface                    surface_;
        ref_ptr<Swapchain>              swap_;
        ref_ptr<CommandPool>            pool_;
        std::optional<FrameRing>        ring_;     // last: waits for its frames before anything else goes
        std::optional<vke::PresentMode> pending_mode_;
        vk::Extent2D                    requested_;   // last window size asked for (the driver may clamp it)
        bool                            stale_;       // rebuild before the next acquire
    };
}
