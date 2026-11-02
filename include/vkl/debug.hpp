#pragma once
#include "annotations.hpp"
#include "build.hpp"
#include "vk_names.hpp"
#include <bit>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace vkl::debug
{
    /** What the messenger reports, fixed at compile time: verbose/info are mostly loader noise. */
    inline constexpr vk::DebugUtilsMessageSeverityFlagsEXT severities = Severity::eWarning | Severity::eError;

    inline constexpr vk::DebugUtilsMessageTypeFlagsEXT types =
        MsgType::eGeneral | MsgType::eValidation | MsgType::ePerformance;

    /** Messages seen so far; lets tests and the UI assert "zero validation errors". */
    struct VKL_REFLECT Stats
    {
        std::uint32_t errors;     ///< Validation errors since start (the bench exits with 2 if any)
        std::uint32_t warnings;   ///< Validation and performance warnings
    };

    [[nodiscard]] auto stats() noexcept -> Stats;

    /**
     * The last validation errors and warnings seen on this thread (oldest
     * first), and forgets them. The layer reports on the thread that made the
     * call, so these are the messages that came right before a failure there.
     */
    [[nodiscard]] auto take_recent() -> std::vector<std::string>;

    /**
     * The last 64 APP_LOG lines of every thread (oldest first), with seconds
     * since start and the thread id. Kept even when nothing is printed; empty
     * in Release, where APP_LOG compiles to nothing. Feeds the crash report.
     */
    [[nodiscard]] auto recent_log() -> std::vector<std::string>;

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
            if (!device || !handle || dispatcher().vkSetDebugUtilsObjectNameEXT == nullptr) return;

            const std::string label = std::format(fmt, std::forward<Args>(args)...);
            if (label.empty()) return;

            const auto info = vk::DebugUtilsObjectNameInfoEXT{}
                                  .setObjectType(H::objectType)   // compile-time constant: no traits table to maintain
                                  .setObjectHandle(std::bit_cast<std::uint64_t>(c(handle)))
                                  .setPObjectName(label.c_str());
            static_cast<void>(device.setDebugUtilsObjectNameEXT(info));   // a failed name is never worth failing over
        }
    }
}
