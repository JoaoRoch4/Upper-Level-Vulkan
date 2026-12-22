#include <vkl/crash.hpp>
#include <vkl/build.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/gpu_thread.hpp>
#include <vkl/meta_generated.hpp>
#include <owl/async/mutex.h>
#include <vkl/os_process.hpp>
#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace vkl::crash
{
    namespace
    {
        constexpr std::string_view file_prefix = "vkl-crash-";

        // Two threads failing at once would delete each other's files
        owl::async::mutex<std::jthread> g_write_mutex{ "the crash files" };

        auto env(const char* name) -> std::optional<std::string_view>
        {
            const char* value = std::getenv(name);   // NOLINT: read on the failure path only
            if (value == nullptr) return std::nullopt;
            return std::string_view{ value };
        }

        // ───────────── one field's value, whatever its type ─────────────

        template <typename T>
        concept VulkanNamed = !meta::DescribedEnum<T> && requires(const T& value) { vk::to_string(value); };
        template <typename T>
        concept Text = std::convertible_to<const T&, std::string_view>;
        template <typename T>
        concept Named = meta::DescribedEnum<T> || VulkanNamed<T> || Text<T>;

        auto value_text(const meta::DescribedEnum auto& value) -> std::string { return std::string{ meta::name(value) }; }   // the name from the AST
        auto value_text(const VulkanNamed auto& value) -> std::string { return vk::to_string(value); }                       // vk::Result & co.
        auto value_text(const Text auto& value) -> std::string { return std::format("\"{}\"", std::string_view{ value }); }
        template <typename T>
            requires(!Named<T> && std::formattable<T, char>)   // numbers, bool, durations
        auto value_text(const T& value) -> std::string { return std::format("{}", value); }
        template <typename T>
            requires(!Named<T> && !std::formattable<T, char>)
        auto value_text(const T&) -> std::string { return "(no text form)"; }
        template <typename T>
        auto value_text(const std::optional<T>& value) -> std::string { return value ? value_text(*value) : std::string{ "(none)" }; }

        /**
         * One VKL_REFLECT struct, field by field: name, type as written, value,
         * and the ///< comment. All of it but the value comes from clang's AST
         * through tools/vkl_meta.py (meta_generated.hpp).
         */
        template <meta::DescribedStruct S>
        void describe(std::string& out, const S& object, std::string_view indent = "  ")
        {
            constexpr const auto& info = meta::struct_info<S>;
            out += std::format("{}{}  // {}\n", indent, info.name, info.doc);
            meta::for_each_field(object, [&](const auto& field, const auto& value) {
                out += std::format("{}  {:<14} {:<26} = {}", indent, field.name, field.type, value_text(value));
                if (!field.doc.empty()) out += std::format("   // {}", field.doc);
                out += '\n';
            });
        }

        void section(std::string& out, std::string_view title)
        {
            out += std::format("\n== {} {}\n", title, std::string(std::max<std::size_t>(4, 70 - title.size()), '='));
        }

        auto text_report(const exception& error, std::chrono::system_clock::time_point now) -> std::string
        {
            std::string out = "vkl crash report\n";
            out += std::format("  time       {:%Y-%m-%d %H:%M:%S} UTC\n", std::chrono::floor<std::chrono::seconds>(now));
            out += std::format("  program    {}  (pid {})\n", os::executable_path().string(), os::process_id());
            out += std::format("  build      {}\n", build::debug ? "debug (validation, logs)" : "release");

            section(out, "error");
            out += error.report(false);

            section(out, "log: last APP_LOG lines, every thread (seconds since start)");
            const auto log = debug::recent_log();
            if (log.empty()) out += "  (none: Release, or nothing logged)\n";
            for (const auto& line : log) out += "  " + line + '\n';

            section(out, "memory");
            for (const auto& line : os::memory_lines()) out += "  process  " + line + '\n';
            for (const auto& line : detail::heap_lines()) out += "  gpu      " + line + '\n';
            if (global::alloc) out += std::format("  vma      {} allocations (each one in the .vram.json)\n", global::alloc->allocation_count());

            section(out, "gpu threads (registry)");
            const auto threads = gpu_threads();
            if (threads.empty()) out += "  (none)\n";
            for (const GpuThreadInfo& info : threads) describe(out, info);

            section(out, "structs, described from clang's AST (tools/vkl_meta.py)");
            describe(out, error.diagnosis());
            describe(out, error.thread());
            describe(out, debug::stats());
            return out;
        }

        /** Every vkl-crash-* file in 'folder': the previous set. Nothing else there is touched. */
        void delete_previous(const std::filesystem::path& folder)
        {
            std::error_code error;
            for (const auto& entry : std::filesystem::directory_iterator{ folder, error })
                if (entry.path().filename().string().starts_with(file_prefix))
                    std::filesystem::remove(entry.path(), error);   // best effort: one locked file doesn't stop the rest
        }
    }

    auto enabled() -> bool
    {
        if (env("VKL_CRASH") == "0") return false;
        return build::debug || env("VKL_CRASH_DIR").has_value();
    }

    auto directory() -> std::filesystem::path
    {
        if (const auto dir = env("VKL_CRASH_DIR")) return std::filesystem::path{ *dir };
        const std::filesystem::path exe = os::executable_path();
        std::error_code             error;
        return (exe.empty() ? std::filesystem::current_path(error) : exe.parent_path()) / "vkl-crash";
    }

    auto write(const exception& error) noexcept -> CrashFiles
    {
        CrashFiles files{};
        try
        {
            const owl::async::lock lock{ g_write_mutex };
            const std::filesystem::path folder = directory();
            std::error_code             fs_error;
            std::filesystem::create_directories(folder, fs_error);
            if (fs_error) return files;
            delete_previous(folder);

            const auto now  = std::chrono::system_clock::now();
            const auto stem = folder / std::format("{}{:%Y%m%d-%H%M%S}-{}", file_prefix,
                                                   std::chrono::floor<std::chrono::seconds>(now), os::process_id());

            // Text first: if the dump below hangs or is killed, the readable part is already on disk
            const std::filesystem::path text = std::filesystem::path{ stem } += ".txt";
            if (std::ofstream file{ text }; file && (file << text_report(error, now)).flush()) files.text = text;

            if (global::alloc)
            {
                const std::filesystem::path vram = std::filesystem::path{ stem } += ".vram.json";
                if (std::ofstream file{ vram }; file && (file << global::alloc->stats_json(true)).flush()) files.vram = vram;
            }

            if (env("VKL_CRASH_DUMP") == "0") files.process_error = "off (VKL_CRASH_DUMP=0)";
            else if (auto dump = os::write_process_dump(stem)) files.process = std::move(*dump);
            else files.process_error = std::move(dump.error());
        }
        catch (...)   // a crash report must never become the crash
        {
        }
        return files;
    }
}
