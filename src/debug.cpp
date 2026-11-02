#include <vkl/debug.hpp>
#include <vkl/log.hpp>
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

    /**
     * The last few validation messages of one thread, in fixed storage.
     *
     * Trivially destructible on purpose: a thread_local with a destructor
     * crashes at thread exit with MinGW's static libstdc++ (GCC 13: the
     * destructor runs after emutls freed the block; reproduced with a bare
     * thread_local std::deque<std::string> under wine). No destructor, nothing
     * to run late. It also keeps the validation callback allocation-free.
     */
    class RecentRing
    {
    public:
        static constexpr std::size_t lines = 4;
        static constexpr std::size_t width = 400;   // "VUID-...: " + up to 300 chars of message

        void push(std::string_view id, std::string_view text) noexcept
        {
            Line& line = lines_[next_];
            line.size  = 0;
            for (const std::string_view part : { id, std::string_view{ ": " }, text })
            {
                const std::size_t room = std::min(part.size(), width - line.size);
                std::ranges::copy(part.substr(0, room), line.text.begin() + static_cast<std::ptrdiff_t>(line.size));
                line.size += room;
            }
            next_  = (next_ + 1) % lines;
            count_ = std::min(count_ + 1, lines);
        }

        /** Oldest first, then empty. */
        auto take() -> std::vector<std::string>
        {
            std::vector<std::string> out;
            out.reserve(count_);
            for (std::size_t i = 0; i < count_; ++i)
            {
                const Line& line = lines_[(next_ + lines - count_ + i) % lines];
                out.emplace_back(line.text.data(), line.size);
            }
            count_ = 0;
            return out;
        }

    private:
        struct Line
        {
            std::array<char, width> text{};
            std::size_t             size{ 0 };
        };
        std::array<Line, lines> lines_{};
        std::size_t             next_{ 0 };
        std::size_t             count_{ 0 };
    };
    static_assert(std::is_trivially_destructible_v<RecentRing>, "see RecentRing: no thread_local destructors");

    // Per thread: a failure is explained by the messages of the thread that failed.
    // constinit: constant-initialized, so no constructor runs at thread start either
    constinit thread_local RecentRing t_recent;   // NOLINT: deliberately per-thread state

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
                                          vk::DebugUtilsMessageTypeFlagsEXT /*types*/,
                                          const CallbackData*               data,
                                          void* /*user_data*/) noexcept -> vk::Bool32
    {
        if (std::ranges::contains(muted_ids, data->messageIdNumber)) return vk::False;

        if (severity == Severity::eError) g_errors.fetch_add(1, std::memory_order_relaxed);
        try
        {
            // "VUID-...: first line of the message": enough to search the spec, short enough to read
            const std::string_view id   = data->pMessageIdName != nullptr ? data->pMessageIdName : "";
            std::string_view       text = data->pMessage != nullptr ? data->pMessage : "";
            // The layer's text is "header | MessageID = 0x... | the actual message": keep the last part
            if (const auto bar = text.rfind(" | "); bar != std::string_view::npos) text = text.substr(bar + 3);
            t_recent.push(id, text.substr(0, 300));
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
        return t_recent.take();
    }

    auto messenger_info() noexcept -> vk::DebugUtilsMessengerCreateInfoEXT
    {
        return vk::DebugUtilsMessengerCreateInfoEXT{}
            .setMessageSeverity(severities)
            .setMessageType(types)
            .setPfnUserCallback(&on_message);
    }
}
