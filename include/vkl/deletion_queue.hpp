#pragma once
#include "function.hpp"
#include "gpu_queue.hpp"
#include "vk_config.hpp"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <variant>
#include <vector>
#include <vk_mem_alloc.h>

namespace vkl
{
    /** A VMA buffer and its memory, freed together. */
    struct RetiredBuffer
    {
        VmaAllocator  allocator;
        vk::Buffer    buffer;
        VmaAllocation allocation;
    };

    /** A VMA image and its memory, freed together. */
    struct RetiredImage
    {
        VmaAllocator  allocator;
        vk::Image     image;
        VmaAllocation allocation;
    };

    /**
     * Everything that may have to wait for the GPU before dying.
     * A new plain Vulkan handle (sampler, pipeline...) only needs a new entry here:
     * the generic visitor in the .cpp already destroys any of them.
     */
    using Retired = std::variant<RetiredBuffer, RetiredImage, vk::ImageView, vk::Pipeline, vk::PipelineLayout,
                                 vk::DescriptorSetLayout, vk::DescriptorPool, vk::PipelineCache, vk::ShaderEXT>;

    /**
     * Destroys GPU objects only after the GPU is done with them.
     *
     * Without a FrameRing every submission is synchronous (submit_now waits),
     * so objects are destroyed immediately. While a ring exists, each object is
     * tagged with the frame being recorded and destroyed once that frame's
     * fence has signaled.
     *
     * Several rings (one per window) share the clock: frame numbers are
     * global, and a fence covers every earlier submission on the queue, so
     * "frame N done" holds whichever ring submitted it. Rings must record one
     * frame at a time on one thread (begin -> present, then the next window).
     */
    class DeletionQueue
    {
    public:
        /** Deferred work for objects the queue doesn't know (e.g. an ImGui descriptor set). */
        using Action = unique_function<void()>;

        DeletionQueue(vk::Device device, GpuQueue& queue) noexcept;
        ~DeletionQueue();

        DeletionQueue(const DeletionQueue&) = delete;
        auto operator=(const DeletionQueue&) -> DeletionQueue& = delete;

        void retire(Retired object) noexcept;
        void defer(Action action);

        void attach_ring() noexcept;
        void detach_ring() noexcept;

        [[nodiscard]] auto close_frame() noexcept -> std::uint64_t;
        void frame_completed(std::uint64_t frame) noexcept;

        void flush_all() noexcept;
        [[nodiscard]] auto pending() const noexcept -> std::size_t;

    private:
        struct Entry
        {
            std::uint64_t frame;    // destroy once every frame up to this one has finished
            Retired       object;
        };

        struct Pending
        {
            std::uint64_t frame;
            Action        action;
        };

        void destroy(const Retired& object) const noexcept;
        [[nodiscard]] OWL_REQUIRES(mutex_) auto take_all_locked() noexcept -> std::vector<Action>;
        static void run(std::vector<Action>& ready);

        vk::Device         device_;
        GpuQueue&          queue_;       // flush waits for the device: takes the queue lock first
        mutable owl::async::mutex<std::jthread> mutex_;   // destructors may run on any thread
        std::deque<Entry>   entries_   OWL_GUARDED_BY(mutex_);   // tags only grow: the front is the oldest
        std::deque<Pending> actions_   OWL_GUARDED_BY(mutex_);   // same frame tags, run outside the lock
        std::uint64_t       recording_ OWL_GUARDED_BY(mutex_);   // number of the frame being recorded
        std::uint64_t       completed_ OWL_GUARDED_BY(mutex_);   // every frame below this one has finished
        std::uint32_t       rings_     OWL_GUARDED_BY(mutex_);   // live FrameRings; deferred while > 0
    };
}
