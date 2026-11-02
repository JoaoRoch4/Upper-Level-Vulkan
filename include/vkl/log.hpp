#pragma once
#include <print>

namespace vkl::detail
{
    /**
     * Runs a log statement and swallows anything it throws. std::println can
     * throw (formatting, a closed stream), and APP_LOG is used inside noexcept
     * functions (destructors, the validation callback, the deletion queue):
     * an exception there would call std::terminate over a log line.
     * clang-tidy's bugprone-exception-escape flagged five such places.
     */
    template <typename F>
    void log_quietly(F&& write) noexcept
    {
        try
        {
            write();
        }
        catch (...)   // a lost log line is better than a dead process
        {
        }
    }
}

// APP_LOGGING comes from CMake, only in Debug and RelWithDebInfo
#ifdef APP_LOGGING
    #define APP_LOG(...) ::vkl::detail::log_quietly([&] { std::println(__VA_ARGS__); })
#else
    #define APP_LOG(...) static_cast<void>(0)   // arguments are never evaluated in Release
#endif
