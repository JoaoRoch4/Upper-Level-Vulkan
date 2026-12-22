#pragma once
#include "annotations.hpp"
#include "command_pool.hpp"
#include "swapchain.hpp"

namespace vkl
{
    /**
     * One frame rendered into a swapchain image.
     *
     * The order that used to be a rule to remember is now the shape of the API:
     *   Frame::begin   = wait slot fence -> acquire -> reset fence + begin recording
     *   (record into cmd(), using target() for barriers)
     *   present() &&   = barrier to Present -> submit -> present, once
     * A failed acquire returns before the fence is reset, so the next
     * begin() can't block forever.
     */
    class Frame
    {
    public:
        [[nodiscard]] static auto begin(FrameRing& ring, Swapchain& swap) -> std::expected<Frame, vke::SwapStatus>;

        Frame(Frame&& other) noexcept;
        auto operator=(Frame&&) -> Frame& = delete;   // reference members: rebinding makes no sense
        Frame(const Frame&) = delete;
        auto operator=(const Frame&) -> Frame& = delete;
        ~Frame();

        [[nodiscard]] auto cmd() const noexcept OWL_LIFETIMEBOUND -> const Cmd& { return cmd_; }
        [[nodiscard]] auto target() OWL_LIFETIMEBOUND -> ImageState& { return swap_.state(index_); }
        [[nodiscard]] auto view() const -> vk::ImageView { return swap_.view(index_); }
        [[nodiscard]] auto extent() const noexcept -> vk::Extent2D { return swap_.extent(); }
        /** The swapchain image as a render target: cmd().render(f.render_target()) draws into it. */
        [[nodiscard]] auto render_target(vk::AttachmentLoadOp load = vk::AttachmentLoadOp::eClear,
                                         vk::ClearColorValue clear = vk::ClearColorValue{ 0.0F, 0.0F, 0.0F, 1.0F }) const
            -> RenderTarget
        {
            return RenderTarget{ view(), extent(), load, clear };
        }

        [[nodiscard]] auto present() && -> vke::SwapStatus;

    private:
        Frame(FrameRing& ring, Swapchain& swap, std::uint32_t index, Cmd cmd) noexcept;

        FrameRing&        ring_;    // not owned: both outlive every frame
        Swapchain&        swap_;
        std::uint32_t     index_;
        Cmd               cmd_;
        bool              done_;    // presented, or moved from
    };
}
