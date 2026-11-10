#pragma once
#include "annotations.hpp"
#include "vk_names.hpp"
#include <cstdint>
#include <optional>
#include <utility>

namespace vke
{
    /**
     * Every way the engine uses an image. Each value fixes layout, stage and
     * access once, in info(); barriers are derived from (previous use, next use)
     * instead of being written by hand.
     */
    enum class Use : std::uint8_t
    {
        Undefined,     ///< New image, or contents about to be discarded
        Acquired,      ///< Swapchain image right after acquire
        CopySrc,       ///< Read by a copy (image to buffer, image to image)
        CopyDst,       ///< Written by a copy (uploads)
        BlitSrc,       ///< Read by a scaled blit
        BlitDst,       ///< Written by a scaled blit
        ClearDst,      ///< Cleared by vkCmdClearColorImage
        ShaderRead,    ///< Sampled by fragment shaders (also by ImGui)
        ColorTarget,   ///< Rendered into; loadOp eLoad reads it too
        Present,       ///< Handed to the presentation engine
    };
}

namespace vkl
{
    /** One synchronization2 image barrier: who wrote before (src) and who reads after (dst). */
    struct VKL_REFLECT Transition
    {
        vk::ImageLayout         from;         ///< Layout the image is in now
        vk::ImageLayout         to;           ///< Layout the next use needs
        vk::PipelineStageFlags2 src_stage;    ///< Stages that must finish first
        vk::AccessFlags2        src_access;   ///< Writes made available (reads need none)
        vk::PipelineStageFlags2 dst_stage;    ///< Stages that wait
        vk::AccessFlags2        dst_access;   ///< Accesses the writes become visible to
        friend constexpr auto operator==(const Transition&, const Transition&) -> bool = default;
    };

    /**
     * Records a raw barrier for every mip of a one-layer color image.
     * Untracked: prefer ImageState::use, which derives the barrier itself.
     * Kept for tests that record a wrong barrier on purpose.
     */
    inline void transition(vk::CommandBuffer cmd, vk::Image image, const Transition& t, std::uint32_t mips = 1)
    {
        const auto barrier = vk::ImageMemoryBarrier2{}
                                 .setSrcStageMask(t.src_stage)
                                 .setSrcAccessMask(t.src_access)
                                 .setDstStageMask(t.dst_stage)
                                 .setDstAccessMask(t.dst_access)
                                 .setOldLayout(t.from)
                                 .setNewLayout(t.to)
                                 // no queue ownership transfer
                                 .setSrcQueueFamilyIndex(vk::QueueFamilyIgnored)
                                 .setDstQueueFamilyIndex(vk::QueueFamilyIgnored)
                                 .setImage(image)
                                 .setSubresourceRange(color_mips(mips));   // all mips move together
        cmd.pipelineBarrier2(vk::DependencyInfo{}.setImageMemoryBarriers(barrier));
    }

    /** Layout, stages and accesses of one Use. */
    struct UseInfo
    {
        vk::ImageLayout         layout;
        vk::PipelineStageFlags2 stage;
        vk::AccessFlags2        access;
    };

    /** The one table every barrier is derived from. */
    constexpr auto info(vke::Use use) noexcept -> UseInfo
    {
        switch (use)
        {
            case vke::Use::Undefined: return { Layout::eUndef, Stage::eNone, Access::eNone };
            // FrameRing waits on the acquire semaphore at eColorOut:
            // starting the first barrier there chains it to that wait
            case vke::Use::Acquired:  return { Layout::eUndef, Stage::eColorOut, Access::eNone };
            case vke::Use::CopySrc:   return { Layout::eCopySrc, Stage::eCopy, Access::eCopyRead };
            case vke::Use::CopyDst:   return { Layout::eCopyDst, Stage::eCopy, Access::eCopyWrite };
            case vke::Use::BlitSrc:   return { Layout::eCopySrc, Stage::eBlit, Access::eCopyRead };
            case vke::Use::BlitDst:   return { Layout::eCopyDst, Stage::eBlit, Access::eCopyWrite };
            case vke::Use::ClearDst:  return { Layout::eCopyDst, Stage::eClear, Access::eCopyWrite };
            case vke::Use::ShaderRead:
                return { Layout::eShaderRead, Stage::eFrag, Access::eSampled };
            case vke::Use::ColorTarget:
                return { Layout::eColor, Stage::eColorOut, Access::eColorRead | Access::eColorWrite };
            // The present semaphore is signaled at eAll. The barrier must end
            // in a stage that signal covers, or the layout transition is not
            // chained into it (the SYNC-HAZARD-PRESENT-AFTER-WRITE we hit)
            case vke::Use::Present:   return { Layout::ePresent, Stage::eAll, Access::eNone };
        }
        std::unreachable();
    }

    /** Accesses that write: only these must be made available by a barrier. */
    inline constexpr vk::AccessFlags2 write_accesses =
        Access::eCopyWrite | Access::eColorWrite | Access::type::eShaderWrite | Access::type::eShaderStorageWrite
        | Access::type::eDepthStencilAttachmentWrite | Access::type::eHostWrite | Access::type::eMemoryWrite;

    /**
     * Barrier needed between two uses of the same image, or none:
     * - layout change: always (the transition itself writes the image);
     * - previous use wrote: always (read-after-write, write-after-write);
     * - next use writes after a read: execution order only (write-after-read);
     * - read after read in the same layout: nothing.
     * Only writes need to be made available, so src_access keeps just the write bits.
     */
    constexpr auto barrier(vke::Use from, vke::Use to) noexcept -> std::optional<Transition>
    {
        const UseInfo a        = info(from);
        const UseInfo b        = info(to);
        const bool    a_writes = static_cast<bool>(a.access & write_accesses);
        const bool    b_writes = static_cast<bool>(b.access & write_accesses);
        if (a.layout == b.layout && !a_writes && !b_writes) return std::nullopt;

        return Transition{
            .from       = a.layout,
            .to         = b.layout,
            .src_stage  = a.stage,
            .src_access = a.access & write_accesses,
            .dst_stage  = b.stage,
            .dst_access = b.access,
        };
    }

    // ── the barriers validated earlier by hand, now proven by the compiler ──
    static_assert(!barrier(vke::Use::ShaderRead, vke::Use::ShaderRead), "read after read: nothing to record");
    static_assert(barrier(vke::Use::ClearDst, vke::Use::BlitDst).has_value(), "write after write needs a barrier, same layout or not");
    static_assert(!barrier(vke::Use::ShaderRead, vke::Use::BlitSrc)->src_access, "read before: execution order only");
    static_assert(barrier(vke::Use::ColorTarget, vke::Use::Present)->dst_stage == Stage::eAll, "present chains into the signal");
    static_assert(barrier(vke::Use::CopyDst, vke::Use::ShaderRead) == Transition{
                      .from       = Layout::eCopyDst,
                      .to         = Layout::eShaderRead,
                      .src_stage  = Stage::eCopy,
                      .src_access = Access::eCopyWrite,
                      .dst_stage  = Stage::eFrag,
                      .dst_access = Access::eSampled,
                  },
                  "same as the hand-written upload barrier validated with sync validation");
}
