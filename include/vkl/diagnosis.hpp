#pragma once
#include "annotations.hpp"
#include "vk_config.hpp"
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace vke
{
    /** How bad a VkResult is, from the caller's point of view. */
    enum class Severity : std::uint8_t
    {
        Success,       ///< VK_SUCCESS
        Status,        ///< Not an error: timeout, not ready, suboptimal, incomplete
        Recoverable,   ///< An error the program can handle (out of memory, out of date)
        Fatal,         ///< Nothing to retry: device lost, missing driver or extension
    };

    constexpr auto to_string(Severity s) noexcept -> std::string_view
    {
        switch (s)
        {
            case Severity::Success:     return "success";
            case Severity::Status:      return "status";
            case Severity::Recoverable: return "recoverable";
            case Severity::Fatal:       return "fatal";
        }
        std::unreachable();
    }
}

namespace vkl
{
    /**
     * Everything known about one VkResult: what Vulkan's registry says it means,
     * whether the command is documented to return it, and what to do about it.
     * Fields that aren't known stay empty; reports skip them.
     */
    struct VKL_REFLECT Diagnosis
    {
        vk::Result          code;          ///< The result itself
        std::string_view    name;          ///< C name, "VK_ERROR_OUT_OF_DATE_KHR"
        std::string_view    meaning;       ///< vk.xml's own comment for the code (some codes have none)
        std::string_view    explanation;   ///< vkl's plain-language explanation, when vk.xml says nothing
        std::string_view    command;       ///< The Vulkan (or VMA) call that returned it, when known
        std::optional<bool> listed;        ///< Is the code in that command's successcodes/errorcodes in vk.xml?
        vke::Severity       severity;      ///< Success, status, recoverable or fatal
        std::string_view    action;        ///< What to do about it (hand-written; can't come from the registry)
    };

    /** Looks the code up in the generated registry tables; 'command' enables the listed check. */
    [[nodiscard]] auto diagnose(vk::Result code, std::string_view command = {}) noexcept -> Diagnosis;

    /** Where inside vkl a call failed, recorded at the failure site. */
    struct Failure
    {
        vk::Result           code;
        std::string_view     command;   ///< "vkCreateSwapchainKHR"; empty when the site didn't name it
        std::source_location where;     ///< The line in vkl's source that saw the error
    };

    /** The thread an exception was thrown on: vkl's are "vkl-<name>" (see os_thread.hpp). */
    struct VKL_REFLECT ThreadInfo
    {
        std::string   name;   ///< Empty when the OS can't tell
        std::uint64_t id;     ///< Kernel id, as debuggers show it
    };

    /** Files a failure left on disk (crash.hpp); an empty path was not written. */
    struct CrashFiles
    {
        std::filesystem::path text;            ///< Report + log + memory + described structs
        std::filesystem::path vram;            ///< VMA's JSON dump (GpuMemDumpVis)
        std::filesystem::path process;         ///< .core (Linux) / .dmp (Windows)
        std::string           process_error;   ///< Why there is no process dump, when there isn't
    };

    class exception;

    namespace detail
    {
        /**
         * Gathers everything into an exception, and drops the crash files
         * (crash.hpp); out of line so or_throw stays small.
         */
        [[nodiscard]] auto make_exception(vk::Result code, std::source_location call) -> exception;

        /** One line per GPU heap: used / budget, allocations. Empty before global::alloc exists. */
        [[nodiscard]] auto heap_lines() -> std::vector<std::string>;

        /**
         * The editor link for a source position: $VKL_EDITOR_URL with {file}
         * {line} {column}, vscode://file{file}:{line}:{column} by default.
         * {file} becomes URL-safe: '\\' -> '/', a leading '/' before a drive
         * letter (C:/...), spaces and other unsafe bytes as %XX.
         */
        [[nodiscard]] auto editor_url(std::string_view file, std::uint32_t line, std::uint32_t column) -> std::string;

        /**
         * Records a failure for this thread and returns it as std::unexpected:
         *     if (failed(r)) return detail::fail(r, "vkCreateFence");
         * The location is filled in by the compiler at that line.
         */
        [[nodiscard]] auto fail(vk::Result code, std::string_view command,
                                std::source_location where = std::source_location::current()) -> std::unexpected<vk::Result>;

        /** The last failure recorded on this thread, if any. */
        [[nodiscard]] auto last_failure() -> std::optional<Failure>;
    }

    /**
     * A failed vkl call, with everything that could be learned about it:
     * the diagnosis, the line in YOUR code (or_throw's call site), the line
     * inside vkl that saw the error, the validation messages that came just
     * before, the GPU heap for memory errors, and the call stack where the
     * standard library has std::stacktrace.
     *
     * vkl never throws on its own (its functions return std::expected); the
     * exception exists for the code that calls it, through or_throw().
     */
    class exception : public std::runtime_error
    {
    public:
        struct Frame
        {
            std::string    function;
            std::string    file;
            std::uint32_t  line;
        };

        exception(Diagnosis diagnosis, std::source_location call, std::optional<Failure> inside, ThreadInfo thread,
                  std::vector<std::string> validation, std::vector<std::string> heap, std::vector<Frame> stack);

        [[nodiscard]] auto diagnosis() const noexcept -> const Diagnosis& { return diagnosis_; }
        [[nodiscard]] auto call() const noexcept -> const std::source_location& { return call_; }
        [[nodiscard]] auto inside() const noexcept -> const std::optional<Failure>& { return inside_; }
        [[nodiscard]] auto thread() const noexcept -> const ThreadInfo& { return thread_; }
        [[nodiscard]] auto files() const noexcept -> const CrashFiles& { return files_; }
        [[nodiscard]] auto validation() const noexcept -> const std::vector<std::string>& { return validation_; }

        /**
         * The full report. 'styled' adds colors and clickable editor links
         * (OSC 8; the URL pattern comes from $VKL_EDITOR_URL, default
         * vscode://file{file}:{line}:{column}).
         */
        [[nodiscard]] auto report(bool styled) const -> std::string;

        /**
         * Prints report(); styled when 'stream' is a terminal and NO_COLOR is
         * unset (VKL_COLOR=always forces it). On a Windows console it turns on
         * ANSI escapes and writes UTF-16, so colors and box characters show.
         */
        void print(std::FILE* stream = stderr) const;

    private:
        friend auto detail::make_exception(vk::Result code, std::source_location call) -> exception;   // sets files_

        Diagnosis                diagnosis_;
        std::source_location     call_;
        std::optional<Failure>   inside_;
        ThreadInfo               thread_;
        std::vector<std::string> validation_;
        std::vector<std::string> heap_;
        std::vector<Frame>       stack_;
        CrashFiles               files_;
    };


    /**
     * Unwraps a vkl result or throws vkl::exception. The default argument
     * records the line of the call, in the caller's file:
     *     auto buffer = vkl::or_throw(alloc->create_buffer(desc));
     */
    template <typename T>
    auto or_throw(std::expected<T, vk::Result> result, std::source_location call = std::source_location::current()) -> T
    {
        if (!result) throw detail::make_exception(result.error(), call);
        if constexpr (!std::is_void_v<T>) return std::move(*result);
    }
}

// ── VKL_TRY: return the error to the caller, keep the value ──
// Propagating needs a 'return' in the caller's own body, which no function or
// template can write, so this is a macro (same reason as APP_LOG):
//     VKL_TRY(auto pool, make(device, info, "pool"));   // 'pool' is the value
// On error it returns std::unexpected(error()): the caller's error type must be
// constructible from the expression's (vk::Result in vkl). __VA_ARGS__ lets
// the expression hold commas outside parentheses (template arguments).
// __LINE__ names the temporary, so two VKL_TRY in one function never collide;
// VKL_CAT has two levels so __LINE__ becomes a number before it is pasted.
#define VKL_CAT_(a, b) a##b
#define VKL_CAT(a, b)  VKL_CAT_(a, b)
#define VKL_TRY(decl, ...)                                                                                     \
    auto&& VKL_CAT(vkl_try_, __LINE__) = (__VA_ARGS__);                                                        \
    if (!VKL_CAT(vkl_try_, __LINE__)) return std::unexpected(std::move(VKL_CAT(vkl_try_, __LINE__)).error()); \
    decl = *std::move(VKL_CAT(vkl_try_, __LINE__))
