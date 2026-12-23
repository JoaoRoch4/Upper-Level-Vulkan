#include <vkl/gpu_global.hpp>

namespace vkl::global
{
    /** Builds context and allocator; globals are only touched if both succeed. */
    auto init(const GpuFactory& factory) -> std::expected<void, vke::GpuError>
    {
        auto ctx = factory.build();
        if (!ctx) return std::unexpected{ ctx.error() };
        return init(std::move(*ctx));
    }

    auto init(ref_ptr<GpuContext> context) -> std::expected<void, vke::GpuError>
    {
        auto allocator = Allocator::create(context);
        if (!allocator) return std::unexpected{ vke::GpuError::AllocatorFailed };

        gpu   = std::move(context);
        alloc = std::move(*allocator);
        return {};
    }

    auto start_worker(GpuThreadDesc desc) -> std::expected<ref_ptr<GpuThread>, vk::Result>
    {
        if (!gpu) return std::unexpected{ vk::Result::eErrorInitializationFailed };
        auto created = GpuThread::create(gpu, std::move(desc));
        if (!created) return std::unexpected{ created.error() };
        return worker.exchange(std::move(*created));
    }

    auto submit(GpuThread::Record record, GpuThread::Done done) -> std::expected<JobHandle, vke::JobError>
    {
        ref_ptr<GpuThread> w = worker.get();   // strong copy: a concurrent replace can't kill it mid-call
        if (!w) return std::unexpected{ vke::JobError::Stopped };
        auto ticket = w->submit(std::move(record), std::move(done));
        if (!ticket) return std::unexpected{ ticket.error() };
        return JobHandle{ std::move(w), *ticket };
    }

    /** Drops the global references; live objects still keep the chain alive until they go. */
    void shutdown() noexcept
    {
        worker.reset();   // joins (and drains) here, while the device is surely alive
        alloc = nullptr;
        gpu   = nullptr;
    }
}
