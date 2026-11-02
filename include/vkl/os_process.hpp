#pragma once
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace vkl::os
{
    /** The running executable (/proc/self/exe, GetModuleFileNameW); empty when the OS can't tell. */
    [[nodiscard]] auto executable_path() -> std::filesystem::path;

    [[nodiscard]] auto process_id() noexcept -> std::uint64_t;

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
