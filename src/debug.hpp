#pragma once
#include "build.hpp"
#include "vk_config.hpp"
#include <bit>
#include <cstdint>
#include <format>
#include <string>

namespace vkl::debug
{
    /** Any Vulkan-Hpp handle type (the header specializes this trait for every handle). */
    template <typename H>
    concept Handle = vk::isVulkanHandleType<H>::value;

    /** What the messenger reports, fixed at compile time: verbose/info are mostly loader noise. */
    inline constexpr vk::DebugUtilsMessageSeverityFlagsEXT severities =
        vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning | vk::DebugUtilsMessageSeverityFlagBitsEXT::eError;

    inline constexpr vk::DebugUtilsMessageTypeFlagsEXT types =
        vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral | vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation
        | vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance;

    /** Messages seen so far; lets tests and the UI assert "zero validation errors". */
    struct Stats
    {
        std::uint32_t errors;
        std::uint32_t warnings;
    };

    [[nodiscard]] auto stats() noexcept -> Stats;

    /** Create info pointing at our callback; also chained into vkCreateInstance's pNext. */
    [[nodiscard]] auto messenger_info() noexcept -> vk::DebugUtilsMessengerCreateInfoEXT;

    /**
     * Gives a Vulkan object a readable name, shown in validation messages and RenderDoc.
     * The label is a std::format string checked at compile time, and it is only
     * formatted in debug builds: in Release the whole body, including the
     * string building, is discarded by 'if constexpr'.
     */
    template <Handle H, typename... Args>
    void name(vk::Device device, H handle, std::format_string<Args...> fmt, Args&&... args)
    {
        if constexpr (build::debug)
        {
            static_assert(sizeof(typename H::CType) == sizeof(std::uint64_t), "object naming assumes a 64-bit build");

            // Null when VK_EXT_debug_utils wasn't enabled (e.g. no loader support): naming is optional
            if (!device || !handle || VULKAN_HPP_DEFAULT_DISPATCHER.vkSetDebugUtilsObjectNameEXT == nullptr) return;

            const std::string label = std::format(fmt, std::forward<Args>(args)...);
            if (label.empty()) return;

            const auto info = vk::DebugUtilsObjectNameInfoEXT{}
                                  .setObjectType(H::objectType)   // compile-time constant: no traits table to maintain
                                  .setObjectHandle(std::bit_cast<std::uint64_t>(static_cast<typename H::CType>(handle)))
                                  .setPObjectName(label.c_str());
            static_cast<void>(device.setDebugUtilsObjectNameEXT(info));   // a failed name is never worth failing over
        }
    }
}
