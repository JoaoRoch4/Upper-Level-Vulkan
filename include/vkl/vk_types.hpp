#pragma once
#include "annotations.hpp"
#include "vk_config.hpp"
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

    /** Image request: 2D, one mip, one layer, device-local. */
    struct VKL_REFLECT ImageDesc
    {
        vk::Extent2D        extent{};                              ///< Width x height in texels of mip 0, one layer
        vk::Format          format{ vk::Format::eR8G8B8A8Srgb };  ///< sRGB by default: textures are color
        vk::ImageUsageFlags usage{};                              ///< Every way the image will be used
        std::string_view    name{};                               ///< Debug name; ignored in Release
        std::uint32_t       mips{ 1 };                            ///< Mip levels; they share one tracked Use
    };
}
