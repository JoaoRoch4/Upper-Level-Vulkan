#include "debug.hpp"
#include "log.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <span>
#include <string_view>

namespace
{
    std::atomic<std::uint32_t> g_errors{ 0 };
    std::atomic<std::uint32_t> g_warnings{ 0 };

    /**
     * Message IDs muted at compile time (VkDebugUtilsMessengerCallbackDataEXT::messageIdNumber).
     * Add an ID here when a message is known noise; the lookup is a constexpr array scan.
     */
    constexpr std::array<std::int32_t, 0> muted_ids{};

    constexpr auto tag(vk::DebugUtilsMessageSeverityFlagBitsEXT severity) noexcept -> std::string_view
    {
        switch (severity)
        {
            case vk::DebugUtilsMessageSeverityFlagBitsEXT::eError:   return "ERROR";
            case vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning: return "WARN";
            case vk::DebugUtilsMessageSeverityFlagBitsEXT::eInfo:    return "info";
            case vk::DebugUtilsMessageSeverityFlagBitsEXT::eVerbose: return "verbose";
        }
        return "?";   // flag-bit enums can carry values newer than this code: no std::unreachable here
    }

    static_assert(tag(vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) == "ERROR");

    /**
     * Called by the validation layer on its own thread or the calling one.
     * Prints the message plus every object involved, by name when we set one.
     * Returns False: the Vulkan call that triggered the message must not be aborted.
     */
    VKAPI_ATTR auto VKAPI_CALL on_message(vk::DebugUtilsMessageSeverityFlagBitsEXT    severity,
                                          vk::DebugUtilsMessageTypeFlagsEXT           /*types*/,
                                          const vk::DebugUtilsMessengerCallbackDataEXT* data,
                                          void* /*user_data*/) noexcept -> vk::Bool32
    {
        if (std::ranges::contains(muted_ids, data->messageIdNumber)) return vk::False;

        if (severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) g_errors.fetch_add(1, std::memory_order_relaxed);
        if (severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) g_warnings.fetch_add(1, std::memory_order_relaxed);

        // Outside a template, 'if constexpr' still compiles the discarded branch (it only emits no code),
        // so a variable used only by APP_LOG needs [[maybe_unused]] for Release
        if constexpr (vkl::build::debug)
        {
            APP_LOG(stderr, "[vk {}] {}", tag(severity), data->pMessage);
            for ([[maybe_unused]] const vk::DebugUtilsObjectNameInfoEXT& obj : std::span{ data->pObjects, data->objectCount })
            {
                APP_LOG(stderr, "    -> {} 0x{:x} '{}'", vk::to_string(obj.objectType), obj.objectHandle,
                        obj.pObjectName != nullptr ? obj.pObjectName : "unnamed");
            }
        }
        return vk::False;
    }
}

namespace vkl::debug
{
    auto stats() noexcept -> Stats
    {
        return { g_errors.load(std::memory_order_relaxed), g_warnings.load(std::memory_order_relaxed) };
    }

    auto messenger_info() noexcept -> vk::DebugUtilsMessengerCreateInfoEXT
    {
        return vk::DebugUtilsMessengerCreateInfoEXT{}
            .setMessageSeverity(severities)
            .setMessageType(types)
            .setPfnUserCallback(&on_message);
    }
}
