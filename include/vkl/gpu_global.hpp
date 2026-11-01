#pragma once
#include "alloc.hpp"
#include "gpu_factory.hpp"

namespace vkl::global
{
    inline ref_ptr<GpuContext> gpu;     // empty until init()
    inline ref_ptr<Allocator>  alloc;

    [[nodiscard]] auto init(const GpuFactory& factory) -> std::expected<void, vke::GpuError>;
    void shutdown() noexcept;
}
