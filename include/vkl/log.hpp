#pragma once
#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#if __has_include(<print>)
    #include <print>
#endif

namespace vkl
{
    namespace detail
    {
        /*
         * std::println where the standard library has it; std::format + fputs
         * otherwise. MinGW-w64's GCC 13 (the Windows cross compiler on Ubuntu
         * 24.04) ships no <print>.
         *
         * Its own name, not a println overload: println(stdout, fmt, ...) from
         * the stream-less println was ambiguous between the two (clang 20, GCC 14).
         */
        template <typename... Args>
        void print_line(std::FILE* stream, std::format_string<Args...> fmt, Args&&... args)
        {
#if defined(__cpp_lib_print)
            std::println(stream, fmt, std::forward<Args>(args)...);
#else
            std::string line = std::format(fmt, std::forward<Args>(args)...);
            line += '\n';
            std::fputs(line.c_str(), stream);
#endif
        }
    }

    /** std::println that also builds where <print> is missing. Tests and examples use it too. */
    template <typename... Args>
    void println(std::FILE* stream, std::format_string<Args...> fmt, Args&&... args)
    {
        detail::print_line(stream, fmt, std::forward<Args>(args)...);
    }

    template <typename... Args>
    void println(std::format_string<Args...> fmt, Args&&... args)
    {
        detail::print_line(stdout, fmt, std::forward<Args>(args)...);
    }
}

namespace vkl::detail
{
    /** Keeps a log line for debug::recent_log() (debug.cpp). */
    void remember_log(std::string_view line) noexcept;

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
            // Formatted once: printed, and remembered for the crash report
            const std::string line = std::format(fmt, std::forward<Args>(args)...);
            vkl::println(stdout, "{}", line);
            remember_log(line);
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
            const std::string line = std::format(fmt, std::forward<Args>(args)...);
            vkl::println(stream, "{}", line);
            remember_log(line);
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
