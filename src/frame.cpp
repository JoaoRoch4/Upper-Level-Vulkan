#include <vkl/frame.hpp>
#include <vkl/log.hpp>
#include <vkl/profile.hpp>
#include <utility>

namespace vkl
{
    Frame::Frame(FrameRing& ring, Swapchain& swap, std::uint32_t index, Cmd cmd) noexcept
        : ring_{ ring }
        , swap_{ swap }
        , index_{ index }
        , cmd_{ cmd }
        , done_{ false }
    {
    }

    /** Takes over the frame; the source no longer owes a present. */
    Frame::Frame(Frame&& other) noexcept
        : ring_{ other.ring_ }
        , swap_{ other.swap_ }
        , index_{ other.index_ }
        , cmd_{ other.cmd_ }
        , done_{ std::exchange(other.done_, true) }
    {
    }

    /**
     * An acquired image that is never presented stalls the swapchain.
     * Not fatal (recreate recovers), but always a bug in the caller's loop.
     */
    Frame::~Frame()
    {
        if (!done_) APP_LOG("[frame] image {} acquired but never presented", index_);
    }

    /**
     * Wait for this slot, acquire an image, then reset the fence and start
     * recording, in that order. On OutOfDate the caller recreates and retries;
     * the slot's fence is still signaled, so nothing deadlocks.
     */
    auto Frame::begin(FrameRing& ring, Swapchain& swap) -> std::expected<Frame, vke::SwapStatus>
    {
        if (!ring.wait()) return std::unexpected{ vke::SwapStatus::Lost };

        const auto index = [&] {
            const profile::Zone zone{ "acquire" };
            return swap.acquire(ring.image_ready());   // also resets the image state to Acquired
        }();
        if (!index) return std::unexpected{ index.error() };

        const auto cmd = ring.begin();
        if (!cmd) return std::unexpected{ vke::SwapStatus::Lost };

        return Frame{ ring, swap, *index, *cmd };
    }

    /**
     * Ends the frame. Rvalue-qualified: written std::move(frame).present(),
     * so the call site itself says the frame is used up.
     * The Present barrier comes from the table: whatever the last use was
     * (ColorTarget, BlitDst...), the transition is chained into the semaphore.
     */
    auto Frame::present() && -> vke::SwapStatus
    {
        const profile::Zone zone{ "present" };
        done_ = true;
        target().use(cmd_, vke::Use::Present);
        if (!ring_.submit(swap_.present_semaphore(index_))) return vke::SwapStatus::Lost;
        const vke::SwapStatus status = swap_.present(ring_.queue(), index_);
        profile::frame_mark();   // one per presented image: Tracy's frame graph
        return status;
    }
}
