#pragma once
#include "annotations.hpp"
#include "vk_config.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <format>
#include <string_view>
#include <utility>

namespace vke
{
    /** Vulkan API version as a scoped enum: values are Vulkan-Hpp's constexpr versions. */
    enum class Api : std::uint32_t
    {
        v1_2 = vk::ApiVersion12,
        v1_3 = vk::ApiVersion13,
        v1_4 = vk::ApiVersion14,
    };
}

namespace vkl
{
    /** Human-readable major.minor of an Api value. */
    struct Version
    {
        std::uint32_t major_version;   // not 'major'/'minor': glibc may define them as macros
        std::uint32_t minor_version;
    };

    /** Decodes with Vulkan-Hpp's constexpr functions instead of VK_API_VERSION_* macros. */
    [[nodiscard]] constexpr auto version(vke::Api api) noexcept -> Version
    {
        const std::uint32_t v = std::to_underlying(api);
        return { vk::apiVersionMajor(v), vk::apiVersionMinor(v) };
    }

    static_assert(version(vke::Api::v1_3).minor_version == 3U);
}

/** Lets std::format / std::println print a Version as "1.3". */
template <>
struct std::formatter<vkl::Version> : std::formatter<std::string_view>
{
    auto format(const vkl::Version& v, std::format_context& ctx) const
    {
        return std::format_to(ctx.out(), "{}.{}", v.major_version, v.minor_version);
    }
};

namespace vke
{

    /** What the CPU does with the memory; the allocator turns this into VMA flags. */
    enum class Memory : std::uint8_t
    {
        GpuOnly,    ///< Device-local, CPU never touches it (textures, vertex buffers)
        Upload,     ///< CPU writes sequentially, GPU reads (staging, uniforms, video frames)
        Readback,   ///< GPU writes, CPU reads (screenshots, compute results)
    };
}

namespace vkl
{
    /** Buffer request; designated initializers make every call self-documenting. */
    struct VKL_REFLECT BufferDesc
    {
        vk::DeviceSize       size{};                            ///< Bytes requested (VMA may round the allocation up)
        vk::BufferUsageFlags usage{};                           ///< Every way the buffer will be used (copy, storage...)
        vke::Memory          memory{ vke::Memory::GpuOnly };   ///< Who touches the memory: picks heap and mapping
        std::string_view     name{};   ///< Debug name (validation messages, RenderDoc); ignored in Release
    };

    /** Levels of a full mip pyramid: halved until 1x1. */
    [[nodiscard]] constexpr auto mip_count(vk::Extent2D extent) noexcept -> std::uint32_t
    {
        return static_cast<std::uint32_t>(std::bit_width(std::max(extent.width, extent.height)));
    }
    static_assert(mip_count({ 1024, 1024 }) == 11U);
    static_assert(mip_count({ 5, 1 }) == 3U);   // 5x1, 2x1, 1x1

    /** Size of one level: each side halves, rounded down, and stops at 1. */
    [[nodiscard]] constexpr auto mip_extent(vk::Extent2D extent, std::uint32_t level) noexcept -> vk::Extent2D
    {
        return { std::max(extent.width >> level, 1U), std::max(extent.height >> level, 1U) };
    }
    static_assert(mip_extent({ 5, 1 }, 1) == vk::Extent2D{ 2, 1 });

    /** Image request: 2D, one layer, device-local. */
    struct VKL_REFLECT ImageDesc
    {
        vk::Extent2D        extent{};                              ///< Width x height in texels of the largest level
        vk::Format          format{ vk::Format::eR8G8B8A8Srgb };  ///< sRGB by default: textures are color
        vk::ImageUsageFlags usage{};                              ///< Every way the image will be used
        std::uint32_t       mips{ 1 };                            ///< Levels, up to mip_count(extent)
        /// More than one: a color target for antialiasing, resolved into a plain image by RenderTarget::resolve
        vk::SampleCountFlagBits samples{ vk::SampleCountFlagBits::e1 };
        std::string_view    name{};                               ///< Debug name; ignored in Release
    };
}
