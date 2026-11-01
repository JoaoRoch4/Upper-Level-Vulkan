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
    // From eUndefined: old contents discarded, it's empty anyway
    inline constexpr Transition to_transfer_dst{
        .from       = Layout::eUndefined,
        .to         = Layout::eTransferDstOptimal,
        .src_stage  = Stage::eNone,
        .src_access = Access::eNone,
        .dst_stage  = Stage::eCopy,
        .dst_access = Access::eTransferWrite,
    };

    // Copy must finish before any fragment shader samples it
    inline constexpr Transition to_shader_read{
        .from       = Layout::eTransferDstOptimal,
        .to         = Layout::eShaderReadOnlyOptimal,
        .src_stage  = Stage::eCopy,
        .src_access = Access::eTransferWrite,
        .dst_stage  = Stage::eFragmentShader,
        .dst_access = Access::eShaderSampledRead,
    };

    // ── swapchain ──

    // Acquire semaphore is waited at ColorAttachmentOutput,
    // so the barrier starts there
    inline constexpr Transition swap_to_color{
        .from       = Layout::eUndefined,
        .to         = Layout::eColorAttachmentOptimal,
        .src_stage  = Stage::eColorAttachmentOutput,
        .src_access = Access::eNone,
        .dst_stage  = Stage::eColorAttachmentOutput,
        .dst_access = Access::eColorAttachmentWrite,
    };

    // Present waits on a semaphore, not on a pipeline stage:
    // nothing after it in the pipeline
    inline constexpr Transition swap_to_present{
        .from       = Layout::eColorAttachmentOptimal,
        .to         = Layout::ePresentSrcKHR,
        .src_stage  = Stage::eColorAttachmentOutput,
        .src_access = Access::eColorAttachmentWrite,
        .dst_stage  = Stage::eNone,
        .dst_access = Access::eNone,
    };
}
