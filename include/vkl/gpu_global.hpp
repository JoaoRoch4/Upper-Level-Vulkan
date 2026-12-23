#pragma once
#include "alloc.hpp"
#include "gpu_factory.hpp"
#include "gpu_thread.hpp"
#include "ref_slot.hpp"

namespace vkl::global
{
    inline ref_ptr<GpuContext> gpu;     // empty until init()
    inline ref_ptr<Allocator>  alloc;

    /**
     * The process-wide GPU worker. Empty until start_worker(); replaceable at
     * any time from any thread (RefSlot), and jobs already handed to the old
     * worker still finish: it drains before it dies.
     */
    inline RefSlot<GpuThread> worker;

    [[nodiscard]] auto init(const GpuFactory& factory) -> std::expected<void, vke::GpuError>;

    /** The same for a context that already exists, e.g. one that adopted a toolkit's device. */
    [[nodiscard]] auto init(ref_ptr<GpuContext> context) -> std::expected<void, vke::GpuError>;

    /**
     * Creates a worker on global::gpu and installs it. Returns the previous one
     * (ownership passes to the caller: keep it, hand it on, or let it go).
     */
    [[nodiscard]] auto start_worker(GpuThreadDesc desc = {}) -> std::expected<ref_ptr<GpuThread>, vk::Result>;

    /** start_worker with the thread's name as its own argument ("-owl" is added). */
    [[nodiscard]] inline auto start_worker(std::string_view name, GpuThreadDesc desc = {})
        -> std::expected<ref_ptr<GpuThread>, vk::Result>
    {
        desc.name = name;
        return start_worker(desc);
    }

    /** Queues a job on the global worker, whichever one is installed right now. */
    [[nodiscard]] auto submit(GpuThread::Record record, GpuThread::Done done = {})
        -> std::expected<JobHandle, vke::JobError>;

    /** Worker first (it drains), then allocator and device references. */
    void shutdown() noexcept;
}
