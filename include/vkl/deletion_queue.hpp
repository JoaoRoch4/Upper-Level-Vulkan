#pragma once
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
    using Retired = std::variant<RetiredBuffer, RetiredImage, vk::ImageView>;

    /**
     * Destroys GPU objects only after the GPU is done with them.
     *
     * Without a FrameRing every submission is synchronous (submit_now waits),
     * so objects are destroyed immediately. While a ring exists, each object is
     * tagged with the frame being recorded and destroyed once that frame's
     * fence has signaled.
     */
    class DeletionQueue
    {
    public:
        /**
         * Deferred work for objects the queue doesn't know (e.g. an ImGui descriptor set).
         * libc++ (Termux, macOS) has no std::move_only_function yet: the standard
         * feature-test macro picks std::function there, which only needs the
         * captures to be copyable (ref_ptr is). A preprocessor check is the only
         * option here: an alias to a name that doesn't exist can't be compiled at all.
         */
#if defined(__cpp_lib_move_only_function)
        using Action = std::move_only_function<void()>;
#else
        using Action = std::function<void()>;
#endif

        explicit DeletionQueue(vk::Device device) noexcept;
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
        [[nodiscard]] auto take_all_locked() noexcept -> std::vector<Action>;
        static void run(std::vector<Action>& ready);

        vk::Device         device_;
        mutable std::mutex mutex_;       // destructors may run on any thread
        std::deque<Entry>   entries_;     // tags only grow, so the front is always the oldest
        std::deque<Pending> actions_;     // same frame tags, run outside the lock
        std::uint64_t      recording_;   // number of the frame currently being recorded
        std::uint64_t      completed_;   // every frame below this number has finished on the GPU
        bool               deferred_;    // true while a FrameRing exists
    };
}
