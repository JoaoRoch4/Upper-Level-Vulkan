#pragma once
#include "vk_meta.hpp"

/**
 * Two naming layers over Vulkan-Hpp, both resolved at compile time.
 *
 * Layer 1, type aliases: Severity::eError IS vk::DebugUtilsMessageSeverityFlagBitsEXT::eError.
 * Layer 2, short values: an enum class can't gain new enumerators, so Stage,
 * Access and Layout are structs whose static constexpr members ARE the real
 * enum values under shorter names. Stage::eFrag has the exact type and value of
 * vk::PipelineStageFlagBits2::eFragmentShader; nothing exists at runtime.
 * A value without a short name is still reachable through ::type
 * (e.g. Layout::type::eDepthAttachmentOptimal).
 */
namespace vkl
{
    // ── layer 2: short values ──

    struct Stage
    {
        using type = vk::PipelineStageFlagBits2;
        static constexpr type eNone     = type::eNone;
        static constexpr type eCopy     = type::eCopy;
        static constexpr type eBlit     = type::eBlit;
        static constexpr type eClear    = type::eClear;
        static constexpr type eVertex   = type::eVertexShader;
        static constexpr type eFrag     = type::eFragmentShader;
        static constexpr type eCompute  = type::eComputeShader;
        static constexpr type eColorOut = type::eColorAttachmentOutput;
        static constexpr type eAll      = type::eAllCommands;
    };

    struct Access
    {
        using type = vk::AccessFlagBits2;
        static constexpr type eNone       = type::eNone;
        static constexpr type eCopyRead   = type::eTransferRead;
        static constexpr type eCopyWrite  = type::eTransferWrite;
        static constexpr type eSampled    = type::eShaderSampledRead;
        static constexpr type eColorRead  = type::eColorAttachmentRead;
        static constexpr type eColorWrite = type::eColorAttachmentWrite;
    };

    struct Layout
    {
        using type = vk::ImageLayout;
        static constexpr type eUndef      = type::eUndefined;
        static constexpr type eGeneral    = type::eGeneral;
        static constexpr type eCopySrc    = type::eTransferSrcOptimal;
        static constexpr type eCopyDst    = type::eTransferDstOptimal;
        static constexpr type eShaderRead = type::eShaderReadOnlyOptimal;
        static constexpr type eColor      = type::eColorAttachmentOptimal;
        static constexpr type ePresent    = type::ePresentSrcKHR;
    };

    // Same type and value as the long name: proof that layer 2 costs nothing
    static_assert(Stage::eFrag == vk::PipelineStageFlagBits2::eFragmentShader);
    static_assert(Layout::eShaderRead == vk::ImageLayout::eShaderReadOnlyOptimal);

    // ── layer 1: type aliases (used as types in signatures, so they stay plain) ──

    using Aspect      = vk::ImageAspectFlagBits;
    using BufferUsage = vk::BufferUsageFlagBits;
    using ImageUsage  = vk::ImageUsageFlagBits;
    using CmdUsage    = vk::CommandBufferUsageFlagBits;
    using PoolFlag    = vk::CommandPoolCreateFlagBits;
    using Severity    = vk::DebugUtilsMessageSeverityFlagBitsEXT;
    using MsgType     = vk::DebugUtilsMessageTypeFlagBitsEXT;
    using Alpha       = vk::CompositeAlphaFlagBitsKHR;
    using DeviceType  = vk::PhysicalDeviceType;

    // Every command buffer in vkl is recorded, submitted once, then reset.
    // Shared here: a copy per .cpp collides in the unity build.
    inline constexpr vk::CommandBufferBeginInfo one_time{ CmdUsage::eOneTimeSubmit };

    // Whole color image, mip 0, layer 0: what most images in this engine are
    inline constexpr vk::ImageSubresourceRange  color_range{ Aspect::eColor, 0, 1, 0, 1 };
    inline constexpr vk::ImageSubresourceLayers color_layer{ Aspect::eColor, 0, 0, 1 };

    /** Every mip of a one-layer color image (a KTX2 texture): barriers and views cover them all. */
    [[nodiscard]] constexpr auto color_mips(std::uint32_t levels) noexcept -> vk::ImageSubresourceRange
    {
        return { Aspect::eColor, 0, levels, 0, 1 };
    }

    /** One mip of a one-layer color image: the target of one copy region. */
    [[nodiscard]] constexpr auto color_level(std::uint32_t level) noexcept -> vk::ImageSubresourceLayers
    {
        return { Aspect::eColor, level, 0, 1 };
    }

    static_assert(color_mips(1) == color_range);
    static_assert(color_level(0) == color_layer);
    static_assert(color_mips(7).levelCount == 7U);
}
