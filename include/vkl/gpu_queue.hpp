#pragma once
#include "mutex.hpp"
#include "vk_config.hpp"
#include <cstdint>
#include <mutex>

namespace vkl
{
    /**
     * The device's queue, behind a mutex.
     *
     * vkQueueSubmit2, vkQueuePresentKHR and vkQueueWaitIdle require the queue
     * to be externally synchronized: two threads calling them at once is
     * undefined behavior (the validation layer reports it as a threading error).
     * Every submission in vkl goes through here, so a GpuThread and the frame
     * loop can share the queue safely.
     */
    class GpuQueue
    {
    public:
        GpuQueue(vk::Queue queue, std::uint32_t family) noexcept;

        GpuQueue(const GpuQueue&) = delete;                       // the mutex makes it pinned in place
        auto operator=(const GpuQueue&) -> GpuQueue& = delete;

        [[nodiscard]] auto submit(const vk::SubmitInfo2& info, vk::Fence fence = {}) -> vk::Result;
        [[nodiscard]] auto present(const vk::PresentInfoKHR& info) -> vk::Result;
        [[nodiscard]] auto wait_idle() -> vk::Result;

        /**
         * For third-party code that submits with the raw handle
         * (e.g. ImGui's backend uploading its textures): hold this
         * lock around the call.
         */
        [[nodiscard]] VKL_NO_TSA auto lock() -> std::unique_lock<Mutex>   // held by the caller, out of the analysis' sight
        {
            return std::unique_lock{ mutex_ };
        }

        /**
         * The same lock in two calls, for C callbacks that lock and unlock
         * separately (FFmpeg's lock_queue/unlock_queue). Prefer lock().
         */
        VKL_NO_TSA void acquire() { mutex_.lock(); }
        VKL_NO_TSA void release() { mutex_.unlock(); }

        /** The raw handle, unlocked on purpose: for code that locks with lock() itself (ImGui). */
        [[nodiscard]] VKL_NO_TSA auto handle() const noexcept -> vk::Queue { return queue_; }
        [[nodiscard]] auto family() const noexcept -> std::uint32_t { return family_; }

    private:
        Mutex         mutex_;
        vk::Queue     queue_ VKL_GUARDED_BY(mutex_);   // every call on it must hold the lock
        std::uint32_t family_;
    };
}
