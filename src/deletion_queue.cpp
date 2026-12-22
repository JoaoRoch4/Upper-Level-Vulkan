#include <vkl/deletion_queue.hpp>
#include <vkl/debug.hpp>
#include <vkl/log.hpp>
#include <algorithm>
#include <type_traits>
#include <utility>
#include <variant>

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
    DeletionQueue::DeletionQueue(vk::Device device, GpuQueue& queue) noexcept
        : device_{ device }
        , queue_{ queue }
        , mutex_{ "the deletion queue" }
        , entries_{}
        , actions_{}
        , recording_{ 0 }
        , completed_{ 0 }
        , rings_{ 0 }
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
        const owl::async::lock lock{ mutex_ };
        if (rings_ == 0)
        {
            destroy(object);
            return;
        }
        entries_.push_back(Entry{ recording_, object });
    }

    /**
     * Same timing as retire(), for work the queue can't name: freeing an
     * ImGui descriptor set, dropping the last reference to a texture...
     * Runs outside the lock, because an action that drops a GPU object
     * calls retire() and would deadlock on this same mutex.
     */
    void DeletionQueue::defer(Action action)
    {
        {
            const owl::async::lock lock{ mutex_ };
            if (rings_ > 0)
            {
                actions_.push_back(Pending{ recording_, std::move(action) });
                return;
            }
        }
        action();   // no frames in flight: now is safe, and the lock is already released
    }

    /** A FrameRing now exists: from here on, GPU work may still be running when objects die. */
    void DeletionQueue::attach_ring() noexcept
    {
        const owl::async::lock lock{ mutex_ };
        ++rings_;
        if (rings_ > 1) APP_LOG("[deletion] {} FrameRings: one shared frame clock", rings_);
    }

    /**
     * A ring is gone. While others remain, their frames keep the clock going;
     * after the last one: empty the queue and go back to immediate destruction.
     */
    void DeletionQueue::detach_ring() noexcept
    {
        std::vector<Action> ready;
        {
            const owl::async::lock lock{ mutex_ };
            if (rings_ > 0) --rings_;
            if (rings_ > 0) return;   // another window still in flight: nothing changes for it
            ready = take_all_locked();   // rings_ is 0 already: what the actions release is destroyed at once
        }
        run(ready);
    }

    /**
     * Called right after a frame is submitted. Returns that frame's number
     * (what its fence will confirm) and starts counting the next one.
     */
    auto DeletionQueue::close_frame() noexcept -> std::uint64_t
    {
        const owl::async::lock lock{ mutex_ };
        return recording_++;
    }

    /**
     * The fence of 'frame' signaled. A queue executes in submission order,
     * so every earlier frame is done too: free everything tagged below.
     * Objects are destroyed under the lock; actions are moved out and run after it.
     */
    void DeletionQueue::frame_completed(std::uint64_t frame) noexcept
    {
        std::vector<Action> ready;
        {
            const owl::async::lock lock{ mutex_ };
            completed_ = std::max(completed_, frame + 1U);
            while (!entries_.empty() && entries_.front().frame < completed_)
            {
                destroy(entries_.front().object);
                entries_.pop_front();
            }
            while (!actions_.empty() && actions_.front().frame < completed_)
            {
                ready.push_back(std::move(actions_.front().action));
                actions_.pop_front();
            }
        }
        run(ready);
    }

    /**
     * Waits for the GPU and frees everything now. Call it before shutting down
     * a library that queued actions (e.g. before ImGui_ImplVulkan_Shutdown).
     */
    void DeletionQueue::flush_all() noexcept
    {
        std::vector<Action> ready;
        {
            const owl::async::lock lock{ mutex_ };
            ready = take_all_locked();
        }
        run(ready);
    }

    auto DeletionQueue::pending() const noexcept -> std::size_t
    {
        const owl::async::lock lock{ mutex_ };
        return entries_.size() + actions_.size();
    }

    /**
     * Waits for the GPU only when there is something to free, destroys every
     * object and hands back every action. Caller holds the lock.
     */
    auto DeletionQueue::take_all_locked() noexcept -> std::vector<Action>
    {
        std::vector<Action> ready;
        if (entries_.empty() && actions_.empty()) return ready;

        // vkDeviceWaitIdle needs every queue externally synchronized: a GpuThread may be submitting
        const auto queue_lock = queue_.lock();
        if (device_.waitIdle() != vk::Result::eSuccess) APP_LOG("[deletion] waitIdle failed, destroying anyway");
        for (const Entry& entry : entries_) destroy(entry.object);
        APP_LOG("[deletion] flushed {} object(s), {} action(s)", entries_.size(), actions_.size());
        entries_.clear();

        ready.reserve(actions_.size());
        for (Pending& p : actions_) ready.push_back(std::move(p.action));
        actions_.clear();
        return ready;
    }

    /** Runs the actions, then drops them: captured references die here too, unlocked. */
    void DeletionQueue::run(std::vector<Action>& ready)
    {
        for (Action& action : ready) action();
        ready.clear();
    }

    /**
     * One handler per kind of object, picked at compile time.
     * If an alternative is added to Retired without a matching handler,
     * this fails to compile instead of leaking at runtime.
     *
     * Not std::visit: it throws bad_variant_access on a valueless variant,
     * and this function is noexcept (clang-tidy bugprone-exception-escape).
     * Retired can't be valueless (all alternatives are trivially copyable),
     * but the noexcept path is simply to never have a throwing call:
     * one get_if per alternative, expanded by a fold, stops at the active one.
     */
    void DeletionQueue::destroy(const Retired& object) const noexcept
    {
        const overloaded handlers{
            [](const RetiredBuffer& b) { vmaDestroyBuffer(b.allocator, vkl::c(b.buffer), b.allocation); },
            [](const RetiredImage& i) { vmaDestroyImage(i.allocator, vkl::c(i.image), i.allocation); },
            // Any device-owned Vulkan-Hpp handle: Device::destroy is overloaded for all of them
            [this]<Handle H>(H handle) { device_.destroy(handle); },
        };
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            static_cast<void>(((object.index() == I && (handlers(*std::get_if<I>(&object)), true)) || ...));
        }(std::make_index_sequence<std::variant_size_v<Retired>>{});
    }
}
