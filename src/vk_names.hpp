#pragma once
#include "vk_config.hpp"

/**
 * Short names for the long Vulkan-Hpp enum types.
 * Pure compile-time aliases: Stage::eCopy IS vk::PipelineStageFlagBits2::eCopy.
 * Kept as type aliases (not 'using enum') because several enums share
 * value names, e.g. eNone exists in both Stage and Access.
 */
namespace vkl
{
    using Stage       = vk::PipelineStageFlagBits2;
    using Access      = vk::AccessFlagBits2;
    using Layout      = vk::ImageLayout;
    using Aspect      = vk::ImageAspectFlagBits;
    using BufferUsage = vk::BufferUsageFlagBits;
    using ImageUsage  = vk::ImageUsageFlagBits;
    using CmdUsage    = vk::CommandBufferUsageFlagBits;
    using PoolFlag    = vk::CommandPoolCreateFlagBits;
    using Severity    = vk::DebugUtilsMessageSeverityFlagBitsEXT;
    using MsgType     = vk::DebugUtilsMessageTypeFlagBitsEXT;
    using Alpha       = vk::CompositeAlphaFlagBitsKHR;
    using DeviceType  = vk::PhysicalDeviceType;

    // Whole color image, mip 0, layer 0: the only subresource this engine uses so far
    inline constexpr vk::ImageSubresourceRange color_range{ Aspect::eColor, 0, 1, 0, 1 };
    inline constexpr vk::ImageSubresourceLayers color_layer{ Aspect::eColor, 0, 0, 1 };
}
