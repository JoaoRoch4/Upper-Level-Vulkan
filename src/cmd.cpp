#include <vkl/cmd.hpp>
#include <vkl/diagnosis.hpp>
#include <vkl/blit.hpp>
#include <vkl/build.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <algorithm>
#include <cstring>
#include <string>

namespace vkl
{
    // ───────────── scopes ─────────────

    /** Opens a debug label only where it can show up: debug builds with debug_utils loaded. */
    LabelScope::LabelScope(vk::CommandBuffer cmd, std::string_view name)
        : cmd_{ cmd }
        , open_{ false }
    {
        if constexpr (build::debug)
        {
            if (dispatcher().vkCmdBeginDebugUtilsLabelEXT == nullptr) return;
            const std::string label{ name };   // the API wants a NUL-terminated string
            cmd_.beginDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{}.setPLabelName(label.c_str()));
            open_ = true;
        }
    }

    LabelScope::~LabelScope()
    {
        if (open_) cmd_.endDebugUtilsLabelEXT();
    }

    // ───────────── Cmd ─────────────

    void Cmd::blit_fit(ImageState& src, ImageState& dst) const { vkl::blit_fit(*this, src, dst); }

    /**
     * eAllTransfer covers fill (Clear) and copy alike; the destination side is
     * everything, because the helper can't know what comes next.
     */
    void Cmd::written(vk::Buffer buffer) const
    {
        const vk::BufferMemoryBarrier2 barrier{ Stage::type::eAllTransfer, Access::eCopyWrite,
                                                Stage::eAll, Access::type::eMemoryRead | Access::type::eMemoryWrite,
                                                vk::QueueFamilyIgnored, vk::QueueFamilyIgnored, buffer, 0, vk::WholeSize };
        pipelineBarrier2(vk::DependencyInfo{}.setBufferMemoryBarriers(barrier));
    }

    void Cmd::fill(const GpuBuffer& dst, std::uint32_t value) const
    {
        fillBuffer(dst.buffer(), 0, vk::WholeSize, value);
        written(dst.buffer());
    }

    void Cmd::copy(const GpuBuffer& src, const GpuBuffer& dst) const
    {
        copyBuffer(src.buffer(), dst.buffer(), vk::BufferCopy{ 0, 0, std::min(src.size(), dst.size()) });
        written(dst.buffer());
    }

    /**
     * Host reads need their own dependency: a fence or timeline wait makes
     * GPU writes available, but only a barrier to the Host stage makes them
     * visible to the CPU. All writes so far, any stage: one memory barrier.
     */
    void Cmd::to_host() const
    {
        const vk::MemoryBarrier2 barrier{ Stage::eAll, Access::type::eMemoryWrite, Stage::type::eHost,
                                          Access::type::eHostRead };
        pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(barrier));
    }

    auto Cmd::render(const RenderTarget& target) const -> RenderScope
    {
        // Resolving happens as a color write, so 'resolve' rests in Use::ColorTarget like 'view'.
        // The samples are of no use afterwards: a tile-based GPU never writes them to memory
        auto color = vk::RenderingAttachmentInfo{}
                               .setImageView(target.view)
                               .setImageLayout(Layout::eColor)
                               .setLoadOp(target.load)
                               .setStoreOp(target.resolve ? vk::AttachmentStoreOp::eDontCare : vk::AttachmentStoreOp::eStore)
                               .setClearValue(target.clear);
        if (target.resolve)
            color.setResolveMode(vk::ResolveModeFlagBits::eAverage)
                .setResolveImageView(target.resolve)
                .setResolveImageLayout(Layout::eColor);
        beginRendering(vk::RenderingInfo{}
                           .setRenderArea({ { 0, 0 }, target.extent })
                           .setLayerCount(1)
                           .setColorAttachments(color));
        return RenderScope{ *this };
    }

    /**
     * Staging comes from the destination's own allocator, is filled now on
     * the CPU, and is kept by this command buffer: the caller never sees it.
     */
    auto Cmd::upload_bytes(std::span<const std::byte> bytes, const ref_ptr<GpuBuffer>& dst) const
        -> std::expected<void, vk::Result>
    {
        // Without a keep list nobody could hold the staging buffer until the GPU is done
        if (keep_ == nullptr || !dst) return std::unexpected{ vk::Result::eErrorInitializationFailed };
        if (bytes.empty()) return {};

        auto staging = dst->owner()->create_buffer({
            .size   = bytes.size(),
            .usage  = BufferUsage::eTransferSrc,
            .memory = vke::Memory::Upload,
            .name   = "upload staging",
        });
        if (!staging) return std::unexpected{ staging.error() };

        std::memcpy((*staging)->mapped().data(), bytes.data(), bytes.size());
        copyBuffer((*staging)->buffer(), dst->buffer(),
                   vk::BufferCopy{ 0, 0, std::min<vk::DeviceSize>(bytes.size(), dst->size()) });
        written(dst->buffer());
        keep(std::move(*staging));
        return {};
    }

    void finish_writes(vk::CommandBuffer cmd)
    {
        const vk::MemoryBarrier2 all{ Stage::eAll, Access::type::eMemoryWrite, Stage::eAll,
                                      Access::type::eMemoryRead | Access::type::eMemoryWrite };
        cmd.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(all));
    }

    // ───────────── CmdCache ─────────────

    CmdCache::CmdCache() noexcept : mutex_{ "the command buffers" }, free_{} {}
    CmdCache::~CmdCache() = default;   // here, where CmdSlot is complete

    /** A recycled slot if there is one, a new pool + buffer + fence otherwise. */
    auto CmdCache::take(vk::Device device, std::uint32_t family) -> std::expected<std::unique_ptr<CmdSlot>, vk::Result>
    {
        {
            const owl::async::lock lock{ mutex_ };
            if (!free_.empty())
            {
                auto slot = std::move(free_.back());
                free_.pop_back();
                return slot;
            }
        }

        // Transient: the buffer lives for one submission. Reset per pool (cheapest) on reuse
        auto [pool_result, pool] = device.createCommandPoolUnique({ PoolFlag::eTransient, family });
        if (failed(pool_result)) return detail::fail(pool_result, "vkCreateCommandPool");
        auto [cmd_result, cmds] = device.allocateCommandBuffersUnique({ *pool, vk::CommandBufferLevel::ePrimary, 1 });
        if (failed(cmd_result)) return detail::fail(cmd_result, "vkAllocateCommandBuffers");
        auto [fence_result, fence] = device.createFenceUnique({});
        if (failed(fence_result)) return detail::fail(fence_result, "vkCreateFence");

        debug::name(device, *pool, "CmdBuffer pool");
        debug::name(device, *cmds.front(), "CmdBuffer");
        return std::make_unique<CmdSlot>(CmdSlot{ std::move(pool), std::move(cmds.front()), std::move(fence), {} });
    }

    void CmdCache::give(std::unique_ptr<CmdSlot> slot) noexcept
    {
        if (!slot) return;
        const owl::async::lock lock{ mutex_ };
        free_.push_back(std::move(slot));
    }

    // ───────────── CmdBuffer ─────────────

    CmdBuffer::CmdBuffer() : CmdBuffer{ global::gpu } {}

    /** Takes a slot, resets its pool and begins recording; failures land in status(). */
    CmdBuffer::CmdBuffer(ref_ptr<GpuContext> ctx)
        : Cmd{}
        , ctx_{ std::move(ctx) }
        , slot_{}
        , status_{ vk::Result::eErrorInitializationFailed }
    {
        if (!ctx_) return;   // global::gpu not initialized
        auto slot = ctx_->cmd_cache().take(ctx_->device(), ctx_->queue_family());
        if (!slot)
        {
            status_ = slot.error();
            return;
        }
        slot_ = std::move(*slot);

        status_ = ctx_->device().resetCommandPool(*slot_->pool);
        if (status_ == vk::Result::eSuccess) status_ = slot_->cmd->begin(one_time);
        if (status_ != vk::Result::eSuccess) return;

        static_cast<Cmd&>(*this) = Cmd{ *slot_->cmd, &slot_->keep };   // base now points at the live buffer
    }

    /** Never submitted: the recording is thrown away and the slot goes back unused. */
    CmdBuffer::~CmdBuffer()
    {
        if (!slot_) return;
        APP_LOG("[cmd] CmdBuffer destroyed without submit(): recording discarded");
        slot_->keep.clear();
        ctx_->cmd_cache().give(std::move(slot_));
    }

    CmdBuffer::CmdBuffer(CmdBuffer&& other) noexcept
        : Cmd{ other }
        , ctx_{ std::move(other.ctx_) }
        , slot_{ std::move(other.slot_) }   // the slot is on the heap: the keep list pointer stays valid
        , status_{ other.status_ }
    {
        static_cast<Cmd&>(other) = Cmd{};
    }

    auto CmdBuffer::submit() && -> Pending
    {
        if (status_ != vk::Result::eSuccess || !slot_) return Pending{ ctx_, nullptr, status_ };

        finish_writes(*slot_->cmd);   // see finish_writes: memory may be reused by any later submission
        vk::Result r = slot_->cmd->end();
        if (r == vk::Result::eSuccess)
        {
            const vk::CommandBufferSubmitInfo cmd_info{ *slot_->cmd };
            r = ctx_->queue().submit(vk::SubmitInfo2{}.setCommandBufferInfos(cmd_info), *slot_->done);
        }
        static_cast<Cmd&>(*this) = Cmd{};   // used up: no recording through a stale handle
        if (r != vk::Result::eSuccess)
        {
            slot_->keep.clear();
            ctx_->cmd_cache().give(std::move(slot_));
            return Pending{ ctx_, nullptr, r };
        }
        return Pending{ ctx_, std::move(slot_), r };
    }

    auto CmdBuffer::run() && -> std::expected<void, vk::Result>
    {
        Pending pending = std::move(*this).submit();
        return pending.wait();
    }

    // ───────────── Pending ─────────────

    Pending::Pending(ref_ptr<GpuContext> ctx, std::unique_ptr<CmdSlot> slot, vk::Result status) noexcept
        : ctx_{ std::move(ctx) }
        , slot_{ std::move(slot) }
        , status_{ status }
    {
    }

    /** Like std::future from std::async: leaving the scope waits for the GPU. */
    Pending::~Pending()
    {
        if (slot_) static_cast<void>(wait());
    }

    auto Pending::wait(std::uint64_t timeout_ns) -> std::expected<void, vk::Result>
    {
        if (!slot_)   // already waited, or never submitted
        {
            if (status_ != vk::Result::eSuccess) return std::unexpected{ status_ };
            return {};
        }
        const vk::Result r = ctx_->device().waitForFences(*slot_->done, vk::True, timeout_ns);
        if (r == vk::Result::eTimeout) return detail::fail(r, "vkWaitForFences");   // still running: keep the slot
        if (r != vk::Result::eSuccess) status_ = r;
        recycle();
        if (status_ != vk::Result::eSuccess) return std::unexpected{ status_ };
        return {};
    }

    auto Pending::finished() const -> bool
    {
        return !slot_ || ctx_->device().getFenceStatus(*slot_->done) == vk::Result::eSuccess;
    }

    /** GPU done: release what was kept, rearm the fence, hand the slot back. */
    void Pending::recycle() noexcept
    {
        slot_->keep.clear();
        if (failed(ctx_->device().resetFences(*slot_->done))) APP_LOG("[cmd] resetFences failed");
        ctx_->cmd_cache().give(std::move(slot_));
    }
}
