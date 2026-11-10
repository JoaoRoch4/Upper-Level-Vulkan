#pragma once
#include "vk_config.hpp"
#include <vulkan/vulkan_format_traits.hpp>
#include <array>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

/**
 * Compile-time replacements for the C macros of Vulkan and Vulkan-Hpp.
 * Everything here is a template, a concept, an enum or a constexpr value:
 * typed, scoped to a namespace, and visible to the debugger, unlike a macro.
 */
namespace vke
{
    /** Extensions this engine knows. The enum is the API; the spec string is a detail. */
    enum class Ext : std::uint8_t
    {
        Swapchain,
        DebugUtils,
        LayerSettings,
        ValidationFeatures,
        ShaderObject,   ///< VK_EXT_shader_object: draw and dispatch with shaders bound as state, no pipeline
        VideoQueue,         ///< VK_KHR_video_queue: video sessions (GpuFactory::video)
        VideoDecodeQueue,   ///< VK_KHR_video_decode_queue: decode commands on a decode queue family
        VideoDecodeH264,    ///< VK_KHR_video_decode_h264
        VideoDecodeH265,    ///< VK_KHR_video_decode_h265
        VideoDecodeAv1,     ///< VK_KHR_video_decode_av1
        VideoMaintenance1,  ///< VK_KHR_video_maintenance1: FFmpeg uses it when present
    };

    enum class Layer : std::uint8_t
    {
        Validation,
    };
}

namespace vkl
{
    // ── concepts: what kind of Vulkan-Hpp type is this? ──

    /**
     * Any Vulkan-Hpp handle (Buffer, Image, Device...): the header marks every one.
     * The second half accepts classes derived from a handle (vkl::Cmd is a
     * vk::CommandBuffer): the trait only knows the exact types, so without it
     * c(cmd) fell to the struct overload and returned a reference to a temporary.
     */
    template <typename T>
    concept Handle = vk::isVulkanHandleType<T>::value || requires {
        T::objectType;
        typename T::CType;
    };

    /** Any Vulkan-Hpp struct wrapper: they all name their C struct as NativeType. */
    template <typename T>
    concept NativeStruct = !Handle<T> && requires { typename T::NativeType; };

    // ── c(): Vulkan-Hpp -> C, one name for every conversion ──

    /** Handle -> C handle (vk::Device -> VkDevice), deduced from H::CType. */
    template <Handle H>
    [[nodiscard]] constexpr auto c(H handle) noexcept -> typename H::CType
    {
        return static_cast<typename H::CType>(handle);
    }

    /** Struct -> const reference to its C layout (no copy), deduced from S::NativeType. */
    template <NativeStruct S>
    [[nodiscard]] constexpr auto c(const S& s) noexcept -> const typename S::NativeType&
    {
        return static_cast<const typename S::NativeType&>(s);
    }

    /**
     * Enum -> C enum. Vulkan-Hpp has no enum-to-C trait, so the C type is
     * named explicitly: c<VkImageLayout>(Layout::eShaderRead).
     */
    template <typename C, typename E>
        requires std::is_enum_v<C> && std::is_enum_v<E>
    [[nodiscard]] constexpr auto c(E e) noexcept -> C
    {
        static_assert(sizeof(C) == sizeof(E), "not the C twin of this enum");
        return static_cast<C>(e);
    }

    /**
     * One shared spelling of "this call failed". It used to be a private helper
     * in two .cpp files: identical, but a redefinition once a unity build puts
     * both files in one translation unit.
     */
    [[nodiscard]] constexpr auto failed(vk::Result r) noexcept -> bool { return r != vk::Result::eSuccess; }

    /** C result (from VMA, ImGui...) -> typed vk::Result, so it compares with vk::Result::eSuccess. */
    [[nodiscard]] constexpr auto result(VkResult r) noexcept -> vk::Result
    {
        return static_cast<vk::Result>(r);
    }

    /** The global Vulkan-Hpp dispatch table: the macro is spelled here and nowhere else. */
    [[nodiscard]] inline auto dispatcher() noexcept -> auto&
    {
        return VULKAN_HPP_DEFAULT_DISPATCHER;
    }

    // ── extension and layer names ──

    /** Extension enum -> spec string, using Vulkan-Hpp's constexpr names (not the C macros). */
    [[nodiscard]] constexpr auto name(vke::Ext e) noexcept -> const char*
    {
        switch (e)
        {
            case vke::Ext::Swapchain:          return vk::KHRSwapchainExtensionName;
            case vke::Ext::DebugUtils:         return vk::EXTDebugUtilsExtensionName;
            case vke::Ext::LayerSettings:      return vk::EXTLayerSettingsExtensionName;
            // Vulkan-Hpp marks this name [[deprecated]] (replaced by layer_settings).
            // We keep it on purpose, only as the fallback for older validation layers,
            // so the literal is spelled here instead of silencing the warning everywhere
            case vke::Ext::ValidationFeatures: return "VK_EXT_validation_features";
            case vke::Ext::ShaderObject:       return vk::EXTShaderObjectExtensionName;
            case vke::Ext::VideoQueue:         return vk::KHRVideoQueueExtensionName;
            case vke::Ext::VideoDecodeQueue:   return vk::KHRVideoDecodeQueueExtensionName;
            case vke::Ext::VideoDecodeH264:    return vk::KHRVideoDecodeH264ExtensionName;
            case vke::Ext::VideoDecodeH265:    return vk::KHRVideoDecodeH265ExtensionName;
            case vke::Ext::VideoDecodeAv1:     return vk::KHRVideoDecodeAv1ExtensionName;
            case vke::Ext::VideoMaintenance1:  return vk::KHRVideoMaintenance1ExtensionName;
        }
        std::unreachable();
    }

    [[nodiscard]] constexpr auto name(vke::Layer l) noexcept -> const char*
    {
        switch (l)
        {
            case vke::Layer::Validation: return "VK_LAYER_KHRONOS_validation";
        }
        std::unreachable();
    }

    /**
     * Fixed list of extension names, built at compile time from the enum:
     * ext_names<vke::Ext::Swapchain> is a std::array<const char*, 1> in read-only data,
     * ready for setPEnabledExtensionNames.
     */
    template <vke::Ext... Es>
    inline constexpr std::array<const char*, sizeof...(Es)> ext_names{ name(Es)... };

    /** True for *_SRGB formats: the GPU decodes on read and encodes on write. */
    [[nodiscard]] constexpr auto is_srgb(vk::Format format) -> bool
    {
        // Vulkan-Hpp's format traits are constexpr: component 0 tells the numeric format
        return std::string_view{ vk::componentNumericFormat(format, 0) } == "SRGB";
    }

    static_assert(is_srgb(vk::Format::eB8G8R8A8Srgb));
    static_assert(!is_srgb(vk::Format::eB8G8R8A8Unorm));
    static_assert(std::string_view{ name(vke::Ext::Swapchain) } == "VK_KHR_swapchain");
    static_assert(std::string_view{ name(vke::Ext::VideoDecodeAv1) } == "VK_KHR_video_decode_av1");
    static_assert(ext_names<vke::Ext::Swapchain, vke::Ext::DebugUtils>.size() == 2);
}
