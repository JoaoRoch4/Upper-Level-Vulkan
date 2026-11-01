#include "command_pool.hpp"
#include "debug.hpp"
#include "log.hpp"
#include <limits>

namespace
{
    constexpr auto failed(vk::Result r) noexcept -> bool { return r != vk::Result::eSuccess; }
    constexpr auto no_timeout = std::numeric_limits<std::uint64_t>::max();

    /** Transient hints short lifetimes; ResetCommandBuffer allows resetting buffers one by one. */
    constexpr auto to_flags(vke::PoolUsage usage) noexcept -> vk::CommandPoolCreateFlags
    {
        switch (usage)
        {
            case vke::PoolUsage::OneShot:
                return vk::CommandPoolCreateFlagBits::eTransient | vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
            case vke::PoolUsage::PerFrame:
                return vk::CommandPoolCreateFlags{ vk::CommandPoolCreateFlagBits::eResetCommandBuffer };
        }
        std::unreachable();
    }

    static_assert(static_cast<bool>(to_flags(vke::PoolUsage::OneShot) & vk::CommandPoolCreateFlagBits::eTransient));
    static_assert(static_cast<bool>(to_flags(vke::PoolUsage::PerFrame) & vk::CommandPoolCreateFlagBits::eResetCommandBuffer),
                  "FrameRing resets buffers one by one: the pool must allow it");
}

namespace vkl
{
    // ───────────── CommandPool ─────────────

    CommandPool::CommandPool(Key, ref_ptr<GpuContext> ctx, vk::Queue queue, vk::UniqueCommandPool pool,
                             vk::UniqueCommandBuffer immediate, vk::UniqueFence immediate_done) noexcept
        : ctx_{ std::move(ctx) }
        , queue_{ queue }
        , pool_{ std::move(pool) }
        , immediate_{ std::move(immediate) }
        , immediate_done_{ std::move(immediate_done) }
    {
    }

    /**
     * Creates the pool on the context's queue family, plus one internal
     * buffer and fence reserved for submit_now().
     */
    auto CommandPool::create(ref_ptr<GpuContext> ctx, vke::PoolUsage usage)
        -> std::expected<ref_ptr<CommandPool>, vk::Result>
    {
        const vk::Device    device = ctx->device();
        const std::uint32_t family = ctx->queue_family();

        auto [pool_result, pool] = device.createCommandPoolUnique({ to_flags(usage), family });
        if (failed(pool_result)) return std::unexpected{ pool_result };

        auto [cmd_result, cmds] = device.allocateCommandBuffersUnique({ *pool, vk::CommandBufferLevel::ePrimary, 1 });
        if (failed(cmd_result)) return std::unexpected{ cmd_result };

        auto [fence_result, fence] = device.createFenceUnique({});
        if (failed(fence_result)) return std::unexpected{ fence_result };

        const vk::Queue queue = device.getQueue(family, 0);
        debug::name(device, *pool, "{} pool", vke::to_string(usage));
        debug::name(device, *cmds.front(), "{} immediate cmd", vke::to_string(usage));
        debug::name(device, *fence, "{} immediate fence", vke::to_string(usage));
        debug::name(device, queue, "graphics queue (family {})", family);

        return make_ref<CommandPool>(Key{}, std::move(ctx), queue,
                                     std::move(pool), std::move(cmds.front()), std::move(fence));
    }

    auto CommandPool::allocate(std::uint32_t count) -> std::expected<std::vector<vk::UniqueCommandBuffer>, vk::Result>
    {
        auto [result, buffers] = ctx_->device().allocateCommandBuffersUnique(
            { *pool_, vk::CommandBufferLevel::ePrimary, count });
        if (failed(result)) return std::unexpected{ result };
        return std::move(buffers);   // structured bindings are never implicitly moved on return
    }

    /** Recycles the internal buffer and opens it for a single submission. */
    auto CommandPool::begin_immediate() -> std::expected<void, vk::Result>
    {
        if (const vk::Result r = immediate_->reset(); failed(r)) return std::unexpected{ r };
        if (const vk::Result r = immediate_->begin({ vk::CommandBufferUsageFlagBits::eOneTimeSubmit }); failed(r))
            return std::unexpected{ r };
        return {};
    }

    /** Closes, submits and waits on the fence, leaving it reset for the next call. */
    auto CommandPool::finish_immediate() -> std::expected<void, vk::Result>
    {
        const vk::Device device = ctx_->device();

        if (const vk::Result r = immediate_->end(); failed(r)) return std::unexpected{ r };

        const vk::CommandBufferSubmitInfo cmd_info{ *immediate_ };
        if (const vk::Result r = queue_.submit2(vk::SubmitInfo2{}.setCommandBufferInfos(cmd_info), *immediate_done_);
            failed(r))
            return std::unexpected{ r };

        if (const vk::Result r = device.waitForFences(*immediate_done_, vk::True, no_timeout); failed(r))
            return std::unexpected{ r };
        if (const vk::Result r = device.resetFences(*immediate_done_); failed(r)) return std::unexpected{ r };
        return {};
    }

    // ───────────── FrameRing ─────────────

    FrameRing::FrameRing(ref_ptr<CommandPool> pool, std::vector<Frame> frames) noexcept
        : pool_{ std::move(pool) }
        , frames_{ std::move(frames) }
        , index_{ 0 }
    {
    }

    /**
     * One semaphore, fence and command buffer per frame in flight.
     * Fences start signaled so the very first wait() passes immediately.
     */
    auto FrameRing::create(ref_ptr<CommandPool> pool, std::uint32_t frames_in_flight)
        -> std::expected<FrameRing, vk::Result>
    {
        const vk::Device device = pool->device();

        auto cmds = pool->allocate(frames_in_flight);
        if (!cmds) return std::unexpected{ cmds.error() };

        std::vector<Frame> frames;
        frames.reserve(frames_in_flight);
        for (std::uint32_t i = 0; auto& cmd : *cmds)
        {
            auto [sem_result, semaphore] = device.createSemaphoreUnique({});
            if (failed(sem_result)) return std::unexpected{ sem_result };

            auto [fence_result, fence] = device.createFenceUnique({ vk::FenceCreateFlagBits::eSignaled });
            if (failed(fence_result)) return std::unexpected{ fence_result };

            debug::name(device, *semaphore, "frame {} image_ready", i);
            debug::name(device, *fence, "frame {} done", i);
            debug::name(device, *cmd, "frame {} cmd", i);

            frames.push_back(Frame{ std::move(semaphore), std::move(fence), std::move(cmd) });
            ++i;
        }
        return FrameRing{ std::move(pool), std::move(frames) };
    }

    /** Semaphores and fences may still be used by the GPU: idle before destroying them. */
    FrameRing::~FrameRing()
    {
        if (!pool_) return;   // moved-from: owns nothing
        if (failed(pool_->device().waitIdle())) APP_LOG("[frames] waitIdle failed during destruction");
    }

    /** Blocks until the GPU finished the last use of this slot. Does NOT reset the fence. */
    auto FrameRing::wait() -> std::expected<void, vk::Result>
    {
        if (const vk::Result r = pool_->device().waitForFences(*frames_.at(index_).done, vk::True, no_timeout); failed(r))
            return std::unexpected{ r };
        return {};
    }

    auto FrameRing::image_ready() const noexcept -> vk::Semaphore { return frames_[index_].image_ready.get(); }

    /**
     * Resets fence and buffer, then opens the buffer for recording.
     * Call only after a successful acquire: resetting the fence before
     * a failed acquire would make the next wait() block forever.
     */
    auto FrameRing::begin() -> std::expected<vk::CommandBuffer, vk::Result>
    {
        Frame& f = frames_.at(index_);
        if (const vk::Result r = pool_->device().resetFences(*f.done); failed(r)) return std::unexpected{ r };
        if (const vk::Result r = f.cmd->reset(); failed(r)) return std::unexpected{ r };
        if (const vk::Result r = f.cmd->begin({ vk::CommandBufferUsageFlagBits::eOneTimeSubmit }); failed(r))
            return std::unexpected{ r };
        return f.cmd.get();
    }

    /**
     * Ends recording and submits: waits on image_ready, signals 'signal'
     * (the swapchain's present semaphore) and the slot's fence. Advances the ring.
     */
    auto FrameRing::submit(vk::Semaphore signal) -> std::expected<void, vk::Result>
    {
        Frame& f = frames_.at(index_);
        if (const vk::Result r = f.cmd->end(); failed(r)) return std::unexpected{ r };

        // Writes to the swapchain image may start only after acquire handed it over
        const vk::SemaphoreSubmitInfo     wait_info{ *f.image_ready, 0, vk::PipelineStageFlagBits2::eColorAttachmentOutput };
        const vk::SemaphoreSubmitInfo     signal_info{ signal, 0, vk::PipelineStageFlagBits2::eAllCommands };
        const vk::CommandBufferSubmitInfo cmd_info{ *f.cmd };

        const vk::Result r = pool_->queue().submit2(vk::SubmitInfo2{}
                                                        .setWaitSemaphoreInfos(wait_info)
                                                        .setCommandBufferInfos(cmd_info)
                                                        .setSignalSemaphoreInfos(signal_info),
                                                    *f.done);
        index_ = (index_ + 1U) % static_cast<std::uint32_t>(frames_.size());
        if (failed(r)) return std::unexpected{ r };
        return {};
    }
}
