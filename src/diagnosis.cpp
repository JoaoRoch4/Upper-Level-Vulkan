#include <vkl/diagnosis.hpp>
#include <vkl/crash.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/vk_results_generated.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>
#include <vkl/os_console.hpp>
#include <vkl/os_thread.hpp>
#if defined(__cpp_lib_stacktrace) && !defined(VKL_NO_STACKTRACE)   // VKL_NO_STACKTRACE: see CMakeLists.txt
    #include <stacktrace>
#endif

namespace
{
    using vke::Severity;
    using R = vk::Result;

    /**
     * What vk.xml can't say: how bad each code is for a caller, a plain
     * explanation where the registry has no comment, and what to do.
     * Codes not listed here still get vk.xml's name and comment.
     */
    struct Advice
    {
        R                code;
        Severity         severity;
        std::string_view explanation;
        std::string_view action;
    };

    constexpr std::array advice{
        Advice{ R::eSuccess, Severity::Success, "", "" },
        Advice{ R::eNotReady, Severity::Status, "", "Poll again later, or wait with a timeout." },
        Advice{ R::eTimeout, Severity::Status, "", "The work may still finish: wait again or raise the timeout. A GpuThread reports long waits as Hung." },
        Advice{ R::eIncomplete, Severity::Status, "", "Call again with a bigger array (query the count first)." },
        Advice{ R::eSuboptimalKHR, Severity::Status, "The swapchain no longer matches the surface exactly; presentation still works.",
                "Recreate the swapchain soon. Presenter does it on the next begin()." },
        Advice{ R::eErrorOutOfHostMemory, Severity::Recoverable, "", "System RAM ran out: free CPU-side caches, or look for a leak." },
        Advice{ R::eErrorOutOfDeviceMemory, Severity::Recoverable, "",
                "VRAM is full: release textures/buffers or lower the cache budget. A count that only grows (Allocator::allocation_count()) is a leak." },
        Advice{ R::eErrorInitializationFailed, Severity::Fatal, "",
                "The driver refused to initialize. Inside vkl it also means an invalid request rejected before Vulkan (VMA: a buffer of size 0). For the driver: VK_LOADER_DEBUG=all." },
        Advice{ R::eErrorDeviceLost, Severity::Fatal, "",
                "The GPU reset or hung. Everything made from this device is unusable: recreate the context. Look at the validation messages above and at hangs in gpu_threads()." },
        Advice{ R::eErrorMemoryMapFailed, Severity::Recoverable, "", "Map only host-visible memory (vke::Memory::Upload or Readback)." },
        Advice{ R::eErrorLayerNotPresent, Severity::Fatal, "", "Install the layer (vulkan-validation-layers) or stop requesting it." },
        Advice{ R::eErrorExtensionNotPresent, Severity::Fatal, "", "The driver lacks a requested extension: check vulkaninfo, or make the feature optional." },
        Advice{ R::eErrorFeatureNotPresent, Severity::Fatal, "", "The GPU lacks a requested feature: check vulkaninfo, or make the feature optional." },
        Advice{ R::eErrorIncompatibleDriver, Severity::Fatal, "",
                "The driver is older than the Vulkan version asked for (vkl asks for 1.3). Update the driver, or the GPU can't run vkl." },
        Advice{ R::eErrorTooManyObjects, Severity::Recoverable, "", "Fewer live objects of that type: pool or reuse them." },
        Advice{ R::eErrorFormatNotSupported, Severity::Recoverable, "", "Pick another format: check getFormatProperties first." },
        Advice{ R::eErrorFragmentedPool, Severity::Recoverable, "", "Reset the pool or allocate a new one." },
        Advice{ R::eErrorOutOfPoolMemory, Severity::Recoverable, "A descriptor pool ran out of space.", "Allocate from a new pool, or size the pool bigger." },
        Advice{ R::eErrorSurfaceLostKHR, Severity::Recoverable, "The window's surface is gone (window closed, compositor restarted).",
                "Recreate the surface and the swapchain (a new Presenter)." },
        Advice{ R::eErrorOutOfDateKHR, Severity::Recoverable, "The surface changed (resize, rotation) and the swapchain no longer matches it.",
                "Recreate the swapchain at the new size. Presenter does it on the next begin()." },
        Advice{ R::eErrorNativeWindowInUseKHR, Severity::Fatal, "Another swapchain or API already owns this window.", "Destroy the other swapchain first." },
        Advice{ R::eErrorIncompatibleDisplayKHR, Severity::Fatal, "This queue family can't present to this surface.",
                "Pick a queue family that supports presentation (getSurfaceSupportKHR)." },
        Advice{ R::eErrorUnknown, Severity::Fatal, "", "The driver gave no reason: run with the validation layer, it usually names the cause." },
    };

    /** VMA wraps several Vulkan calls: a VMA function's error is "listed" if any of them lists it. */
    struct Wraps
    {
        std::string_view                vma;
        std::array<std::string_view, 2> vulkan;
    };
    constexpr std::array vma_wraps{
        Wraps{ "vmaCreateBuffer", { "vkCreateBuffer", "vkAllocateMemory" } },
        Wraps{ "vmaCreateImage", { "vkCreateImage", "vkAllocateMemory" } },
        Wraps{ "vmaCreateAllocator", { "vkGetPhysicalDeviceProperties", "vkGetPhysicalDeviceProperties" } },
    };

    /** Is 'name' one of the comma-separated codes in 'list'? Whole names only. */
    constexpr auto in_list(std::string_view list, std::string_view name) noexcept -> bool
    {
        while (!list.empty())
        {
            const auto comma = list.find(',');
            if (list.substr(0, comma) == name) return true;
            if (comma == std::string_view::npos) break;
            list.remove_prefix(comma + 1);
        }
        return false;
    }
    static_assert(in_list("VK_SUCCESS,VK_TIMEOUT", "VK_TIMEOUT"));
    static_assert(!in_list("VK_ERROR_OUT_OF_DATE_KHR", "VK_ERROR_OUT_OF_DATE"), "no prefix matches");

    /** vk.xml's entry for a command (binary search: the table is sorted by name). */
    constexpr auto command_entry(std::string_view name) noexcept -> const vkl::registry::CommandEntry*
    {
        const auto& table = vkl::registry::commands;
        const auto  it    = std::ranges::lower_bound(table, name, {}, &vkl::registry::CommandEntry::name);
        return it != table.end() && it->name == name ? &*it : nullptr;
    }
    static_assert(command_entry("vkQueuePresentKHR") != nullptr);
    static_assert(in_list(command_entry("vkQueuePresentKHR")->errors, "VK_ERROR_OUT_OF_DATE_KHR"));

    thread_local std::optional<vkl::Failure> t_failure;   // NOLINT: per-thread by design, like errno

    // ───────────── report styling ─────────────

    struct Style
    {
        bool on;
        [[nodiscard]] auto wrap(std::string_view sgr, std::string_view text) const -> std::string
        {
            return on ? std::format("\x1b[{}m{}\x1b[0m", sgr, text) : std::string{ text };
        }
    };

    /**
     * True for a path the editor can open: POSIX "/..." or Windows "C:\\..." /
     * "C:/...". Relative ones (and the "??" of frames without debug info) aren't.
     */
    constexpr auto absolute_path(std::string_view file) noexcept -> bool
    {
        if (file.starts_with('/')) return true;
        const auto letter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
        return file.size() > 2 && letter(file[0]) && file[1] == ':' && (file[2] == '\\' || file[2] == '/');
    }
    static_assert(absolute_path("/home/a.cpp") && absolute_path("C:\\src\\a.cpp") && absolute_path("d:/a.cpp"));
    static_assert(!absolute_path("a.cpp") && !absolute_path("??") && !absolute_path(""));

    /** A file path as a URL path: forward slashes, "/C:/..." for drives, unsafe bytes as %XX. */
    auto url_path(std::string_view file) -> std::string
    {
        std::string out;
        out.reserve(file.size() + 8);
        if (!file.starts_with('/') && !file.starts_with('\\')) out += '/';   // vscode://file + /C:/x
        for (const char c : file)
        {
            const auto byte = static_cast<unsigned char>(c);
            // RFC 3986 unreserved + path separators stay; ':' too (drive letter). UTF-8 bytes get escaped.
            const bool keep = std::isalnum(byte) != 0 || std::string_view{ "-._~/:" }.find(c) != std::string_view::npos;
            if (c == '\\') out += '/';
            else if (keep) out += c;
            else out += std::format("%{:02X}", byte);
        }
        return out;
    }

    /** OSC 8 hyperlink: terminals that support it (VS Code's, Konsole, kitty, WezTerm) make it clickable. */
    auto link(const Style& style, std::string_view url, std::string_view text) -> std::string
    {
        if (!style.on) return std::string{ text };
        return std::format("\x1b]8;;{}\x1b\\{}\x1b]8;;\x1b\\", url, text);
    }

    using vkl::detail::editor_url;

    /** A tiny C++ highlighter for one line: comments, strings, numbers, keywords, calls, namespaces. */
    auto highlight(const Style& style, std::string_view line) -> std::string
    {
        if (!style.on) return std::string{ line };
        using namespace std::string_view_literals;
        static constexpr std::array keywords{
            "auto"sv, "const"sv, "constexpr"sv, "return"sv, "if"sv, "else"sv, "for"sv, "while"sv, "do"sv, "switch"sv,
            "case"sv, "break"sv, "continue"sv, "throw"sv, "try"sv, "catch"sv, "new"sv, "delete"sv, "using"sv, "namespace"sv, "struct"sv,
            "class"sv, "template"sv, "typename"sv, "static"sv, "inline"sv, "true"sv, "false"sv, "nullptr"sv, "this"sv, "void"sv, "bool"sv,
            "int"sv, "float"sv, "double"sv, "char"sv, "unsigned"sv, "noexcept"sv, "co_await"sv, "co_return"sv, "requires"sv,
        };
        std::string out;
        std::size_t i = 0;
        while (i < line.size())
        {
            const char ch = line[i];
            if (line.substr(i, 2) == "//")
            {
                out += style.wrap("90", line.substr(i));   // rest of the line
                break;
            }
            if (ch == '"' || ch == '\'')
            {
                std::size_t j = i + 1;
                while (j < line.size() && line[j] != ch) j += (line[j] == '\\') ? std::size_t{ 2 } : std::size_t{ 1 };
                j = std::min(j + 1, line.size());
                out += style.wrap("32", line.substr(i, j - i));
                i = j;
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(ch)) != 0)
            {
                std::size_t j = i;
                while (j < line.size() && (std::isalnum(static_cast<unsigned char>(line[j])) != 0 || line[j] == '.' || line[j] == '\'')) ++j;
                out += style.wrap("33", line.substr(i, j - i));
                i = j;
                continue;
            }
            if (std::isalpha(static_cast<unsigned char>(ch)) != 0 || ch == '_')
            {
                std::size_t j = i;
                while (j < line.size() && (std::isalnum(static_cast<unsigned char>(line[j])) != 0 || line[j] == '_')) ++j;
                const std::string_view word = line.substr(i, j - i);
                if (std::ranges::contains(keywords, word)) out += style.wrap("35", word);
                else if (line.substr(j, 2) == "::") out += style.wrap("36", word);   // namespace or class qualifier
                else if (j < line.size() && line[j] == '(') out += style.wrap("34", word);   // a call
                else out += word;
                i = j;
                continue;
            }
            out += ch;
            ++i;
        }
        return out;
    }

    /**
     * The code at file:line exactly as it is in the file, highlighted, one line
     * of context on each side, a caret under the column. Nothing if the file
     * can't be read (a binary moved to another machine, say).
     */
    auto source_excerpt(const Style& style, std::string_view file, std::uint32_t line, std::uint32_t column) -> std::string
    {
        std::ifstream in{ std::string{ file } };
        if (!in || line == 0) return {};
        std::vector<std::string> lines;
        std::uint32_t            n = 0;
        for (std::string text; std::getline(in, text);)
        {
            if (++n + 1 < line) continue;
            lines.push_back(std::move(text));
            if (n > line) break;
        }
        if (lines.empty()) return {};

        std::string       out;
        const std::uint32_t first = line > 1 ? line - 1 : line;
        for (std::uint32_t k = 0; k < lines.size(); ++k)
        {
            const std::uint32_t number  = first + k;
            const bool          current = number == line;
            const std::string   gutter  = std::format("{:>6} │ ", number);
            out += current ? style.wrap("1", gutter) + highlight(style, lines[k])
                           : style.wrap("90", gutter + lines[k]);
            out += '\n';
            if (current && column > 0)
            {
                // Tabs keep their width under the caret
                std::string pad;
                for (std::uint32_t c = 1; c < column && c - 1 < lines[k].size(); ++c) pad += lines[k][c - 1] == '\t' ? '\t' : ' ';
                out += std::string(6, ' ') + " │ " + pad + style.wrap("1;31", "^") + '\n';
            }
        }
        return out;
    }


    constexpr auto is_memory_error(R code) noexcept -> bool
    {
        return code == R::eErrorOutOfDeviceMemory || code == R::eErrorOutOfHostMemory || code == R::eErrorFragmentedPool
            || code == R::eErrorFragmentation || code == R::eErrorOutOfPoolMemory;
    }
}

namespace vkl
{
    auto diagnose(vk::Result code, std::string_view command) noexcept -> Diagnosis
    {
        Diagnosis d{ .code = code, .name = {}, .meaning = {}, .explanation = {}, .command = command,
                     .listed = std::nullopt, .severity = code == R::eSuccess ? vke::Severity::Success
                                                       : static_cast<int>(code) > 0 ? vke::Severity::Status
                                                                                    : vke::Severity::Fatal,
                     .action = {} };

        if (const auto* r = std::ranges::find(registry::results, code, &registry::ResultEntry::code); r != registry::results.end())
        {
            d.name    = r->name;
            d.meaning = r->comment;
        }
        if (const auto* a = std::ranges::find(advice, code, &Advice::code); a != advice.end())
        {
            d.severity    = a->severity;
            d.explanation = a->explanation;
            d.action      = a->action;
        }

        if (!command.empty() && !d.name.empty())
        {
            const auto listed_in = [&d](std::string_view cmd) -> std::optional<bool> {
                const auto* entry = command_entry(cmd);
                if (entry == nullptr) return std::nullopt;
                return in_list(entry->success, d.name) || in_list(entry->errors, d.name);
            };
            if (const auto* w = std::ranges::find(vma_wraps, command, &Wraps::vma); w != vma_wraps.end())
            {
                for (std::string_view inner : w->vulkan)
                    if (const auto l = listed_in(inner)) d.listed = d.listed.value_or(false) || *l;
            }
            else
            {
                d.listed = listed_in(command);
            }
        }
        return d;
    }

    namespace detail
    {
        auto heap_lines() -> std::vector<std::string>
        {
            std::vector<std::string> out;
            if (!global::alloc) return out;
            std::array<VmaBudget, vk::MaxMemoryHeaps> budgets{};
            vmaGetHeapBudgets(global::alloc->handle(), budgets.data());
            constexpr double mib = 1024.0 * 1024.0;
            for (std::size_t h = 0; h < budgets.size(); ++h)
            {
                const VmaBudget& b = budgets[h];
                if (b.budget == 0) continue;   // heap doesn't exist on this GPU
                out.push_back(std::format("heap {}: {:.0f} / {:.0f} MiB used, {} allocations", h,
                                          static_cast<double>(b.usage) / mib, static_cast<double>(b.budget) / mib,
                                          b.statistics.allocationCount));
            }
            return out;
        }

        auto editor_url(std::string_view file, std::uint32_t line, std::uint32_t column) -> std::string
        {
            const char* custom  = std::getenv("VKL_EDITOR_URL");   // NOLINT: read once per report, not shared state
            std::string pattern = custom != nullptr ? custom : "vscode://file{file}:{line}:{column}";
            const auto  put     = [&pattern](std::string_view key, const std::string& value) {
                for (auto at = pattern.find(key); at != std::string::npos; at = pattern.find(key, at + value.size()))
                    pattern.replace(at, key.size(), value);
            };
            put("{file}", url_path(file));
            put("{line}", std::to_string(line));
            put("{column}", std::to_string(std::max<std::uint32_t>(column, 1)));
            return pattern;
        }

        auto fail(vk::Result code, std::string_view command, std::source_location where) -> std::unexpected<vk::Result>
        {
            t_failure = Failure{ code, command, where };
            return std::unexpected{ code };
        }

        auto last_failure() -> std::optional<Failure> { return t_failure; }

        /**
         * Collects everything known at the throw: the inner failure (only if
         * it is this same code: an older, unrelated one must not be blamed),
         * this thread's recent validation messages, the heaps for memory
         * errors, and the stack where the library supports it.
         */
        auto make_exception(vk::Result code, std::source_location call) -> exception
        {
            std::optional<Failure> inside = std::exchange(t_failure, std::nullopt);
            if (inside && inside->code != code) inside.reset();

            std::vector<exception::Frame> stack;
#if defined(__cpp_lib_stacktrace) && !defined(VKL_NO_STACKTRACE)   // VKL_NO_STACKTRACE: see CMakeLists.txt
            for (const std::stacktrace_entry& e : std::stacktrace::current(2))   // skip make_exception + or_throw
            {
                // Only frames with real source: libc's start-up frames say nothing about the error
                if (!absolute_path(e.source_file())) continue;
                stack.push_back({ e.description(), e.source_file(), static_cast<std::uint32_t>(e.source_line()) });
                if (stack.size() == 16) break;
            }
#endif
            // Read now, on the throwing thread: by the time someone prints the report it may be another
            ThreadInfo thread{ os::current_thread_name(), os::current_thread_id() };
            exception  error{ diagnose(code, inside ? inside->command : std::string_view{}), call, inside, std::move(thread),
                              debug::take_recent(), is_memory_error(code) ? detail::heap_lines() : std::vector<std::string>{},
                              std::move(stack) };
            // Written here, on the failing thread, before unwinding: the process dump shows this exact state
            if (crash::enabled()) error.files_ = crash::write(error);
            return error;
        }
    }

    exception::exception(Diagnosis diagnosis, std::source_location call, std::optional<Failure> inside, ThreadInfo thread,
                         std::vector<std::string> validation, std::vector<std::string> heap, std::vector<Frame> stack)
        : std::runtime_error{ std::format("{} ({}) at {}:{}", diagnosis.name.empty() ? vk::to_string(diagnosis.code) : std::string{ diagnosis.name },
                                          vke::to_string(diagnosis.severity), call.file_name(), call.line()) }
        , diagnosis_{ diagnosis }
        , call_{ call }
        , inside_{ std::move(inside) }
        , thread_{ std::move(thread) }
        , validation_{ std::move(validation) }
        , heap_{ std::move(heap) }
        , stack_{ std::move(stack) }
    {
    }

    /**
     * One section per known fact, in the order a reader needs them: what,
     * where in your code, where inside vkl, then the evidence. A section with
     * nothing known is not printed at all.
     */
    auto exception::report(bool styled) const -> std::string
    {
        const Style  s{ styled };
        const auto&  d    = diagnosis_;
        const auto   name = d.name.empty() ? vk::to_string(d.code) : std::string{ d.name };
        const auto   sev  = vke::to_string(d.severity);
        const auto   sevc = d.severity == vke::Severity::Fatal ? "1;31" : d.severity == vke::Severity::Recoverable ? "1;33" : "1;36";
        std::string  out;

        const auto row = [&](std::string_view label, std::string_view value) {
            if (!value.empty()) out += std::format("  {} {}\n", s.wrap("1", std::format("{:<11}", label)), value);
        };
        const auto place = [&](std::string_view label, std::string_view file, std::uint32_t line, std::uint32_t column,
                               std::string_view function) {
            const std::string where = std::format("{}:{}:{}", file, line, column);
            out += std::format("\n  {} {}", s.wrap("1", std::format("{:<11}", label)),
                               link(s, editor_url(file, line, column), s.wrap("4", where)));
            if (!function.empty()) out += s.wrap("90", std::format("  in {}", function));
            out += '\n' + source_excerpt(s, file, line, column);
        };

        out += std::format("{} {}  {}\n", s.wrap("1;31", "vkl::exception"), s.wrap("1", name), s.wrap(sevc, sev));
        row("command", d.command);
        row("means", d.meaning);
        row("explained", d.explanation);
        if (d.listed)
        {
            const bool vma = d.command.starts_with("vma");
            row("spec", *d.listed ? std::format("{} lists this code (vk.xml): expected, handle it", vma ? "the Vulkan call under " + std::string{ d.command } : std::string{ d.command })
                        : vma     ? std::format("not a code of the Vulkan calls under {}: VMA rejected the request itself", d.command)
                                  : std::format("{} does NOT list this code (vk.xml): a bug or a driver problem", d.command));
        }
        row("do", d.action);
        // vkl's own threads stand out (cyan): a failure on a worker is a different bug than one on main
        const bool ours = thread_.name.starts_with(os::thread_prefix);
        row("thread", thread_.name.empty() ? std::format("id {}", thread_.id)
                                           : std::format("{}  {}", ours ? s.wrap("36", thread_.name) : thread_.name,
                                                         s.wrap("90", std::format("id {}", thread_.id))));

        place("your code", call_.file_name(), call_.line(), call_.column(), call_.function_name());
        if (inside_) place("inside vkl", inside_->where.file_name(), inside_->where.line(), inside_->where.column(),
                           inside_->where.function_name());

        if (!heap_.empty())
        {
            out += std::format("\n  {}\n", s.wrap("1", "gpu heaps"));
            for (const auto& h : heap_) out += "    " + h + '\n';
        }
        if (!validation_.empty())
        {
            out += std::format("\n  {}\n", s.wrap("1", "validation, just before"));
            for (const auto& v : validation_) out += "    " + s.wrap("33", v) + '\n';
        }
        if (!files_.text.empty() || !files_.process_error.empty())
        {
            out += std::format("\n  {}\n", s.wrap("1", "crash files (the previous ones were deleted)"));
            for (const auto& path : { files_.text, files_.vram, files_.process })
                if (!path.empty()) out += "    " + link(s, "file://" + url_path(path.generic_string()), path.string()) + '\n';
            if (!files_.process_error.empty()) out += "    " + s.wrap("90", "no process dump: " + files_.process_error) + '\n';
        }
        if (!stack_.empty())
        {
            out += std::format("\n  {}\n", s.wrap("1", "stack"));
            for (const Frame& f : stack_)
            {
                out += "    " + f.function;
                if (!f.file.empty())
                    out += "  " + link(s, editor_url(f.file, f.line, 1), s.wrap("90", std::format("{}:{}", f.file, f.line)));
                out += '\n';
            }
        }
        return out;
    }

    void exception::print(std::FILE* stream) const
    {
        const char* force   = std::getenv("VKL_COLOR");    // NOLINT: read once per print
        const bool  no_color = std::getenv("NO_COLOR") != nullptr;   // NOLINT: https://no-color.org
        const bool  wanted   = (force != nullptr && std::string_view{ force } == "always")
                           || (!no_color && os::is_terminal(stream));
        // enable_ansi only when styling: it switches a Windows console into VT mode
        os::write_text(stream, report(wanted && os::enable_ansi(stream)));
    }
}
