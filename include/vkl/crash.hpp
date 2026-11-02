#pragma once
#include "diagnosis.hpp"
#include <filesystem>

/**
 * Crash files: every vkl::exception (from or_throw) leaves on disk
 *   vkl-crash-<UTC time>-<pid>.txt        the report, the last APP_LOG lines of
 *                                         every thread, process and GPU memory,
 *                                         GPU threads and the structs involved,
 *                                         field by field with the docs that
 *                                         vkl_meta.py read from clang's AST;
 *   vkl-crash-<...>.vram.json             VMA's full JSON dump (GpuMemDumpVis);
 *   vkl-crash-<...>.core / .dmp           the process, for gdb / WinDbg / VS.
 * Writing a new set deletes the previous one: the folder always holds the
 * latest failure, never a pile.
 *
 * Environment:
 *   VKL_CRASH_DIR    folder (default: vkl-crash next to the executable);
 *                    setting it also turns the files on in Release
 *   VKL_CRASH=0      no files at all (default: on in Debug/RelWithDebInfo)
 *   VKL_CRASH_DUMP=0 no process dump (it stops the process for a second or more)
 */
namespace vkl::crash
{
    [[nodiscard]] auto enabled() -> bool;
    [[nodiscard]] auto directory() -> std::filesystem::path;

    /** Deletes the previous set, writes the new one. Never throws: a failed write leaves the path empty. */
    [[nodiscard]] auto write(const exception& error) noexcept -> CrashFiles;
}
