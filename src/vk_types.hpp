#pragma once
#include "vk_config.hpp"
#include <cstdint>
#include <string_view>

namespace vke
{
    /** Vulkan API version as a scoped enum: no raw uint32_t floating around. */
    enum class Api : std::uint32_t
    {
        v1_2 = VK_API_VERSION_1_2,
        v1_3 = VK_API_VERSION_1_3,
        v1_4 = VK_API_VERSION_1_4,
    };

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
    struct BufferDesc
    {
        vk::DeviceSize       size{};
        vk::BufferUsageFlags usage{};
        vke::Memory          memory{ vke::Memory::GpuOnly };
        std::string_view     name{};   ///< Debug name (validation messages, RenderDoc); ignored in Release
    };

    struct ImageDesc
    {
        vk::Extent2D        extent{};
        vk::Format          format{ vk::Format::eR8G8B8A8Srgb };
        vk::ImageUsageFlags usage{};
        std::string_view    name{};
    };
}
