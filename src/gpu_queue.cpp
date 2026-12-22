#include <vkl/gpu_queue.hpp>

namespace vkl
{
    GpuQueue::GpuQueue(vk::Queue queue, std::uint32_t family) noexcept
        : mutex_{ "the GPU queue" }
        , queue_{ queue }
        , family_{ family }
    {
    }

    /** One submission; the lock is held only for the call itself. */
    auto GpuQueue::submit(const vk::SubmitInfo2& info, vk::Fence fence) -> vk::Result
    {
        const owl::async::lock lock{ mutex_ };
        return queue_.submit2(info, fence);
    }

    /** Present also touches the queue: same lock as submit. */
    auto GpuQueue::present(const vk::PresentInfoKHR& info) -> vk::Result
    {
        const owl::async::lock lock{ mutex_ };
        return queue_.presentKHR(info);
    }

    /** Blocks submitters too while the queue drains. */
    auto GpuQueue::wait_idle() -> vk::Result
    {
        const owl::async::lock lock{ mutex_ };
        return queue_.waitIdle();
    }
}
