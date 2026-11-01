#pragma once
#include "vk_config.hpp"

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
                                 .setSrcQueueFamilyIndex(vk::QueueFamilyIgnored)   // no queue ownership transfer
                                 .setDstQueueFamilyIndex(vk::QueueFamilyIgnored)
                                 .setImage(image)
                                 .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });  // mip 0, layer 0
        cmd.pipelineBarrier2(vk::DependencyInfo{}.setImageMemoryBarriers(barrier));
    }

    // ── texture upload ──

    // Nothing to wait on; the copy will write
    inline constexpr Transition to_transfer_dst{
        .from       = vk::ImageLayout::eUndefined,              // old contents discarded, it's empty anyway
        .to         = vk::ImageLayout::eTransferDstOptimal,
        .src_stage  = vk::PipelineStageFlagBits2::eNone,
        .src_access = vk::AccessFlagBits2::eNone,
        .dst_stage  = vk::PipelineStageFlagBits2::eCopy,
        .dst_access = vk::AccessFlagBits2::eTransferWrite,
    };

    // Copy must finish before any fragment shader samples it
    inline constexpr Transition to_shader_read{
        .from       = vk::ImageLayout::eTransferDstOptimal,
        .to         = vk::ImageLayout::eShaderReadOnlyOptimal,
        .src_stage  = vk::PipelineStageFlagBits2::eCopy,
        .src_access = vk::AccessFlagBits2::eTransferWrite,
        .dst_stage  = vk::PipelineStageFlagBits2::eFragmentShader,
        .dst_access = vk::AccessFlagBits2::eShaderSampledRead,
    };

    // ── swapchain ──

    // Acquire semaphore is waited at ColorAttachmentOutput, so the barrier starts there
    inline constexpr Transition swap_to_color{
        .from       = vk::ImageLayout::eUndefined,
        .to         = vk::ImageLayout::eColorAttachmentOptimal,
        .src_stage  = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .src_access = vk::AccessFlagBits2::eNone,
        .dst_stage  = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dst_access = vk::AccessFlagBits2::eColorAttachmentWrite,
    };

    // Present waits on a semaphore, not on a pipeline stage: nothing after it in the pipeline
    inline constexpr Transition swap_to_present{
        .from       = vk::ImageLayout::eColorAttachmentOptimal,
        .to         = vk::ImageLayout::ePresentSrcKHR,
        .src_stage  = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dst_stage  = vk::PipelineStageFlagBits2::eNone,
        .dst_access = vk::AccessFlagBits2::eNone,
    };
}
