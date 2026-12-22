#include <vkl/debug.hpp>
#include <vkl/log.hpp>
#include <owl/async/mutex.h>
#include <vkl/os_thread.hpp>
#include "text_ring.hpp"
#include <chrono>
#include <format>
#include <algorithm>
#include <array>
#include <atomic>
#include <string>
#include <type_traits>
#include <vector>
#include <span>
#include <string_view>

namespace
{
    using vkl::Severity;   // this namespace is global, not vkl: bring the alias in
    using CallbackData = vk::DebugUtilsMessengerCallbackDataEXT;
    using ObjectInfo   = vk::DebugUtilsObjectNameInfoEXT;

    std::atomic<std::uint32_t> g_errors{ 0 };
    std::atomic<std::uint32_t> g_warnings{ 0 };

    // Every APP_LOG line of every thread, for the crash report: what happened just before
    owl::async::mutex<std::jthread> g_log_mutex{ "the debug log" };
    constinit vkl::detail::TextRing<64, 240>         g_log OWL_GUARDED_BY(g_log_mutex);
    const std::chrono::steady_clock::time_point      g_start = std::chrono::steady_clock::now();


    // Per thread: a failure is explained by the messages of that thread. TextRing: see why there
    constinit thread_local vkl::detail::TextRing<4, 400> t_recent;   // "VUID-...: " + 300 chars of message   // NOLINT: deliberately per-thread state

    /**
     * Message IDs muted at compile time (VkDebugUtilsMessengerCallbackDataEXT::messageIdNumber).
     * Add an ID here when a message is known noise; the lookup is a constexpr array scan.
     */
    constexpr std::array<std::int32_t, 0> muted_ids{};

    constexpr auto tag(Severity severity) noexcept -> std::string_view
    {
        switch (severity)
        {
            case Severity::eError:   return "ERROR";
            case Severity::eWarning: return "WARN";
            case Severity::eInfo:    return "info";
            case Severity::eVerbose: return "verbose";
        }
        // flag-bit enums can carry values newer than this code: no std::unreachable here
        return "?";
    }

    static_assert(tag(Severity::eError) == "ERROR");

    /**
     * Called by the validation layer on its own thread or the calling one.
     * Prints the message plus every object involved, by name when we set one.
     * Returns False: the Vulkan call that triggered the message must not be aborted.
     */
    VKAPI_ATTR auto VKAPI_CALL on_message(Severity                          severity,
                                          vk::DebugUtilsMessageTypeFlagsEXT types,
                                          const CallbackData*               data,
                                          void* /*user_data*/) noexcept -> vk::Bool32
    {
        if (std::ranges::contains(muted_ids, data->messageIdNumber)) return vk::False;

        // Only the validation layer's findings count. "General" is the loader and the drivers talking:
        // on Fedora/Nobara, mesa-vulkan-drivers installs ICDs (PowerVR...) that report an ERROR when
        // their hardware isn't there. Found in a Fedora 42 container: it failed every "zero errors" check.
        using Type             = vk::DebugUtilsMessageTypeFlagBitsEXT;
        const bool from_layer  = static_cast<bool>(types & (Type::eValidation | Type::ePerformance));
        if (!from_layer)
        {
            APP_LOG(stderr, "[vk loader {}] {}", tag(severity), data->pMessage != nullptr ? data->pMessage : "");
            return vk::False;
        }

        if (severity == Severity::eError) g_errors.fetch_add(1, std::memory_order_relaxed);
        try
        {
            // "VUID-...: first line of the message": enough to search the spec, short enough to read
            const std::string_view id   = data->pMessageIdName != nullptr ? data->pMessageIdName : "";
            std::string_view       text = data->pMessage != nullptr ? data->pMessage : "";
            // The layer's text is "header | MessageID = 0x... | the actual message": keep the last part
            if (const auto bar = text.rfind(" | "); bar != std::string_view::npos) text = text.substr(bar + 3);
            t_recent.push({ id, ": ", text.substr(0, 300) });
        }
        catch (...)   // noexcept callback: losing a diagnostic line beats terminating
        {
        }
        if (severity == Severity::eWarning) g_warnings.fetch_add(1, std::memory_order_relaxed);

        // Outside a template, 'if constexpr' still compiles the discarded branch
        // (it only emits no code), so a variable used only by APP_LOG
        // needs [[maybe_unused]] for Release
        if constexpr (vkl::build::debug)
        {
            APP_LOG(stderr, "[vk {}] {}", tag(severity), data->pMessage);
            const std::span objects{ data->pObjects, data->objectCount };
            for ([[maybe_unused]] const ObjectInfo& obj : objects)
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

    auto take_recent() -> std::vector<std::string>
    {
        auto lines = t_recent.copy();
        t_recent.clear();
        return lines;
    }

    auto recent_log() -> std::vector<std::string>
    {
        const owl::async::lock lock{ g_log_mutex };
        return g_log.copy();
    }

    auto messenger_info() noexcept -> vk::DebugUtilsMessengerCreateInfoEXT
    {
        return vk::DebugUtilsMessengerCreateInfoEXT{}
            .setMessageSeverity(severities)
            .setMessageType(types)
            .setPfnUserCallback(&on_message);
    }
}

namespace vkl::detail
{
    /** "  12.345s tid 4321 | [gpu] ...": seconds since start, so the lines line up with the report's time. */
    void remember_log(std::string_view line) noexcept
    {
        try
        {
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
            const std::string head = std::format("{:9.3f}s tid {:<6} | ", seconds, os::current_thread_id());
            const owl::async::lock lock{ g_log_mutex };
            g_log.push({ head, line });
        }
        catch (...)   // std::format can throw; a lost history line is better than terminate()
        {
        }
    }
}
