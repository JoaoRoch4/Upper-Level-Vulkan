#include <vkl/profile.hpp>
#include <vkl/diagnosis.hpp>
#include <vkl/gpu_factory.hpp>
#include <vkl/log.hpp>
#include <vkl/make.hpp>
#include <vkl/vk_names.hpp>

namespace vkl::profile
{
#if defined(VKL_PROFILE)
    GpuTimeline::GpuTimeline(Key, tracy::VkCtx* ctx) noexcept
        : ctx_{ ctx }
    {
    }

    /**
     * Tracy resets the query pool and reads one timestamp to line the GPU clock
     * up with the CPU's: three submissions and waits on the raw queue, so the
     * queue's lock is held for the whole call. The command buffer is only for
     * that, and is freed right after.
     */
    auto GpuTimeline::create(GpuContext& ctx, std::string_view name) -> std::unique_ptr<GpuTimeline>
    {
        const vk::Device device = ctx.device();
        // Tracy begins the same buffer three times: the pool must allow resetting one buffer
        auto pool = make(device, vk::CommandPoolCreateInfo{ PoolFlag::eResetCommandBuffer, ctx.queue_family() },
                         "{} tracy pool", name);
        if (!pool) return nullptr;
        auto [result, cmds] = device.allocateCommandBuffersUnique({ **pool, vk::CommandBufferLevel::ePrimary, 1 });
        if (failed(result)) return nullptr;

        tracy::VkCtx* raw = nullptr;
        {
            const auto lock = ctx.queue().lock();   // Tracy submits and waits on the raw handle
            // Uncalibrated (no VK_EXT_calibrated_timestamps): Tracy lines the clocks up once, here
            raw = tracy::CreateVkContext(c(ctx.gpu()), c(device), c(ctx.queue().handle()), c(*cmds.front()), nullptr, nullptr);
        }
        raw->Name(name.data(), static_cast<std::uint16_t>(name.size()));
        APP_LOG("[profile] GPU timeline '{}'", name);
        return std::make_unique<GpuTimeline>(Key{}, raw);
    }

    GpuTimeline::~GpuTimeline()
    {
        tracy::DestroyVkContext(ctx_);   // the owner already waited for the GPU (see the header)
    }

    void GpuTimeline::collect(vk::CommandBuffer cmd) noexcept
    {
        ctx_->Collect(c(cmd));
    }
#else
    auto GpuTimeline::create(GpuContext&, std::string_view) -> std::unique_ptr<GpuTimeline>
    {
        return nullptr;   // no Tracy in this build: recorders keep a null timeline and record nothing
    }

    GpuTimeline::~GpuTimeline() = default;

    void GpuTimeline::collect(vk::CommandBuffer) noexcept {}
#endif
}
