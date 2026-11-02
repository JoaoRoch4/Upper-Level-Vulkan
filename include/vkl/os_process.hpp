#pragma once
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string_view>
#include <string>
#include <vector>

namespace vkl::os
{
    /** The running executable (/proc/self/exe, GetModuleFileNameW); empty when the OS can't tell. */
    [[nodiscard]] auto executable_path() -> std::filesystem::path;

    [[nodiscard]] auto process_id() noexcept -> std::uint64_t;

    /** What a finished program left behind. */
    struct ProcessResult
    {
        int         exit_code;   ///< 0 = success; 128 + signal when a signal killed it (POSIX)
        std::string output;      ///< stdout and stderr together, in the order written
    };

    /**
     * Runs a program and waits for it, capturing its output; stdin is empty.
     * argv[0] is searched in PATH. No shell: arguments reach the program as
     * given, spaces and quotes included. The error is "couldn't start it".
     */
    [[nodiscard]] auto run_program(std::span<const std::string> argv) -> std::expected<ProcessResult, std::string>;

    /** The first PATH entry holding an executable 'name' (name.exe on Windows); empty when none. */
    [[nodiscard]] auto find_program(std::string_view name) -> std::filesystem::path;

    /** The process' memory as the OS counts it (VmRSS/VmHWM..., or the working set on Windows). */
    [[nodiscard]] auto memory_lines() -> std::vector<std::string>;

    /**
     * Writes a dump of the whole process that a debugger opens:
     * - Linux: '<stem>.core' through gdb's gcore (gdb must be installed);
     * - Windows: '<stem>.dmp' through dbghelp's MiniDumpWriteDump.
     * The process stops while it's written (a second or more for a big one).
     * Returns the file, or why there is none.
     */
    [[nodiscard]] auto write_process_dump(const std::filesystem::path& stem) -> std::expected<std::filesystem::path, std::string>;
}
