#pragma once
#include "vk_names.hpp"

namespace vkl
{
    /** One layout change: who wrote before (src) and who reads after (dst). */
    struct Transition
    {
        vk::ImageLayout         from;
        vk::ImageLayout         to;
        vk::PipelineStageFlags2 src_stage;
        vk::AccessFlags2        src_access;
        vk::PipelineStageFlags2 dst_stage;
        vk::AccessFlags2        dst_access;
    };

    /** Records a synchronization2 barrier for the whole single-mip color image. */
    inline void transition(vk::CommandBuffer cmd, vk::Image image, const Transition& t)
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
                                 .setSubresourceRange(color_range);
        cmd.pipelineBarrier2(vk::DependencyInfo{}.setImageMemoryBarriers(barrier));
    }

    // ── texture upload ──

    // Nothing to wait on; the copy will write.
    // From eUndef: old contents discarded, it's empty anyway
    inline constexpr Transition to_transfer_dst{
        .from       = Layout::eUndef,
        .to         = Layout::eCopyDst,
        .src_stage  = Stage::eNone,
        .src_access = Access::eNone,
        .dst_stage  = Stage::eCopy,
        .dst_access = Access::eCopyWrite,
    };

    // Copy must finish before any fragment shader samples it
    inline constexpr Transition to_shader_read{
        .from       = Layout::eCopyDst,
        .to         = Layout::eShaderRead,
        .src_stage  = Stage::eCopy,
        .src_access = Access::eCopyWrite,
        .dst_stage  = Stage::eFrag,
        .dst_access = Access::eSampled,
    };

    // ── swapchain ──

    // Acquire semaphore is waited at ColorAttachmentOutput,
    // so the barrier starts there
    inline constexpr Transition swap_to_color{
        .from       = Layout::eUndef,
        .to         = Layout::eColor,
        .src_stage  = Stage::eColorOut,
        .src_access = Access::eNone,
        .dst_stage  = Stage::eColorOut,
        .dst_access = Access::eColorWrite,
    };

    // Present waits on the semaphore FrameRing::submit signals at eAll.
    // dst_stage must be a stage that signal covers: with eNone the layout
    // transition is not chained into the signal, and the present engine may
    // read the image before the transition lands (SYNC-HAZARD-PRESENT-AFTER-WRITE).
    // No access: the present engine's read is made visible by the semaphore.
    inline constexpr Transition swap_to_present{
        .from       = Layout::eColor,
        .to         = Layout::ePresent,
        .src_stage  = Stage::eColorOut,
        .src_access = Access::eColorWrite,
        .dst_stage  = Stage::eColorOut,
        .dst_access = Access::eNone,
    };
}
