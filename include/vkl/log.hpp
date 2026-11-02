#pragma once
#include <cstdio>
#include <format>
#include <print>
#include <utility>

namespace vkl::detail
{
    /*
     * std::println, minus the exceptions. It can throw (formatting, a closed
     * stream), and APP_LOG runs inside noexcept functions (destructors, the
     * validation callback, the deletion queue): an exception there would call
     * std::terminate over a log line. clang-tidy's bugprone-exception-escape
     * flagged five such places.
     *
     * Arguments are evaluated at the call site, not in a lambda: the thread
     * safety analysis checks each lambda on its own and can't see the caller's
     * lock, so logging a guarded member from a lambda was a false error.
     */
    template <typename... Args>
    void log_quietly(std::format_string<Args...> fmt, Args&&... args) noexcept
    {
        try
        {
            std::println(fmt, std::forward<Args>(args)...);
        }
        catch (...)   // a lost log line is better than a dead process
        {
        }
    }

    template <typename... Args>
    void log_quietly(std::FILE* stream, std::format_string<Args...> fmt, Args&&... args) noexcept
    {
        try
        {
            std::println(stream, fmt, std::forward<Args>(args)...);
        }
        catch (...)
        {
        }
    }
}

// APP_LOGGING comes from CMake, only in Debug and RelWithDebInfo
#ifdef APP_LOGGING
    #define APP_LOG(...) ::vkl::detail::log_quietly(__VA_ARGS__)
#else
    #define APP_LOG(...) static_cast<void>(0)   // arguments are never evaluated in Release
#endif
