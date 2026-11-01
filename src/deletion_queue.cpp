#include "deletion_queue.hpp"
#include "debug.hpp"
#include "log.hpp"
#include <algorithm>
#include <type_traits>

namespace
{
    /** Merges several lambdas into one callable holding all their operator() overloads. */
    template <typename... Fs>
    struct overloaded : Fs...
    {
        using Fs::operator()...;
    };

    // Entries are copied under a lock: they must stay plain data (no heap, no destructor)
    static_assert(std::is_trivially_copyable_v<vkl::Retired>);
}

namespace vkl
{
    DeletionQueue::DeletionQueue(vk::Device device) noexcept
        : device_{ device }
        , mutex_{}
        , entries_{}
        , recording_{ 0 }
        , completed_{ 0 }
        , deferred_{ false }
    {
    }

    /** Last chance: waits for the GPU and destroys whatever is still queued. */
    DeletionQueue::~DeletionQueue() { flush_all(); }

    /**
     * Destroys now if no frames can be in flight, otherwise queues the object
     * under the frame being recorded: that frame may still reference it.
     */
    void DeletionQueue::retire(Retired object) noexcept
    {
        const std::scoped_lock lock{ mutex_ };
        if (!deferred_)
        {
            destroy(object);
            return;
        }
        entries_.push_back(Entry{ recording_, object });
    }

    /** A FrameRing now exists: from here on, GPU work may still be running when objects die. */
    void DeletionQueue::attach_ring() noexcept
    {
        const std::scoped_lock lock{ mutex_ };
        if (deferred_) APP_LOG("[deletion] second FrameRing on the same device: they share one frame clock");
        deferred_ = true;
    }

    /** The ring is gone: empty the queue and go back to immediate destruction, atomically. */
    void DeletionQueue::detach_ring() noexcept
    {
        const std::scoped_lock lock{ mutex_ };
        destroy_all_locked();
        deferred_ = false;
    }

    /**
     * Called right after a frame is submitted. Returns that frame's number
     * (what its fence will confirm) and starts counting the next one.
     */
    auto DeletionQueue::close_frame() noexcept -> std::uint64_t
    {
        const std::scoped_lock lock{ mutex_ };
        return recording_++;
    }

    /**
     * The fence of 'frame' signaled. A queue executes in submission order,
     * so every earlier frame is done too: free everything tagged below.
     */
    void DeletionQueue::frame_completed(std::uint64_t frame) noexcept
    {
        const std::scoped_lock lock{ mutex_ };
        completed_ = std::max(completed_, frame + 1U);
        while (!entries_.empty() && entries_.front().frame < completed_)
        {
            destroy(entries_.front().object);
            entries_.pop_front();
        }
    }

    void DeletionQueue::flush_all() noexcept
    {
        const std::scoped_lock lock{ mutex_ };
        destroy_all_locked();
    }

    auto DeletionQueue::pending() const noexcept -> std::size_t
    {
        const std::scoped_lock lock{ mutex_ };
        return entries_.size();
    }

    /** Waits for the GPU only when there is something to free. Caller holds the lock. */
    void DeletionQueue::destroy_all_locked() noexcept
    {
        if (entries_.empty()) return;
        if (device_.waitIdle() != vk::Result::eSuccess) APP_LOG("[deletion] waitIdle failed, destroying anyway");
        for (const Entry& entry : entries_) destroy(entry.object);
        APP_LOG("[deletion] flushed {} object(s)", entries_.size());
        entries_.clear();
    }

    /**
     * One handler per kind of object, picked at compile time.
     * If an alternative is added to Retired without a matching handler,
     * std::visit fails to compile instead of leaking at runtime.
     */
    void DeletionQueue::destroy(const Retired& object) const noexcept
    {
        std::visit(overloaded{
                       [](const RetiredBuffer& b) {
                           vmaDestroyBuffer(b.allocator, static_cast<VkBuffer>(b.buffer), b.allocation);
                       },
                       [](const RetiredImage& i) {
                           vmaDestroyImage(i.allocator, static_cast<VkImage>(i.image), i.allocation);
                       },
                       // Any device-owned Vulkan-Hpp handle: Device::destroy is overloaded for all of them
                       [this]<debug::Handle H>(H handle) { device_.destroy(handle); },
                   },
                   object);
    }
}
