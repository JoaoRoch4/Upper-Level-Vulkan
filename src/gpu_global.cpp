#include <vkl/gpu_global.hpp>

namespace vkl::global
{
    /** Builds context and allocator; globals are only touched if both succeed. */
    auto init(const GpuFactory& factory) -> std::expected<void, vke::GpuError>
    {
        auto ctx = factory.build();
        if (!ctx) return std::unexpected{ ctx.error() };

        auto allocator = Allocator::create(*ctx);
        if (!allocator) return std::unexpected{ vke::GpuError::AllocatorFailed };

        gpu   = std::move(*ctx);
        alloc = std::move(*allocator);
        return {};
    }

    /** Drops the global references; live objects still keep the chain alive until they go. */
    void shutdown() noexcept
    {
        alloc = nullptr;
        gpu   = nullptr;
    }
}
