// Per-OS code for the process as a whole (threads: os_thread.cpp, console: os_console.cpp).
// Out of the unity build, like the others: <windows.h> macros stay here.
#include <vkl/os_process.hpp>
#include <array>
#include <bit>
#include <format>
#include <fstream>
#include <memory>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #ifndef NOMINMAX   // MinGW's libstdc++ already defines it
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <dbghelp.h>   // MINIDUMP_TYPE; the function itself is looked up at run time
    #include <psapi.h>     // PROCESS_MEMORY_COUNTERS
#else
    #include <cerrno>
    #include <fcntl.h>   // O_RDONLY, O_WRONLY
    #include <spawn.h>
    #include <sys/wait.h>
    #include <unistd.h>
    #if defined(__linux__)
        #include <sys/prctl.h>   // PR_SET_PTRACER
    #endif
extern char** environ;   // POSIX: the environment posix_spawn hands to the child
#endif

namespace vkl::os
{
#if defined(_WIN32)
    namespace
    {
        constexpr double mib = 1024.0 * 1024.0;
    }

    auto executable_path() -> std::filesystem::path
    {
        std::wstring path(32768, L'\0');   // the longest path Windows allows
        const DWORD  size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        path.resize(size);
        return path;
    }

    auto process_id() noexcept -> std::uint64_t { return GetCurrentProcessId(); }

    auto memory_lines() -> std::vector<std::string>
    {
        PROCESS_MEMORY_COUNTERS counters{};
        counters.cb = sizeof(counters);
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) == 0) return {};
        return {
            std::format("working set {:.1f} MiB (peak {:.1f} MiB)", static_cast<double>(counters.WorkingSetSize) / mib,
                        static_cast<double>(counters.PeakWorkingSetSize) / mib),
            std::format("committed   {:.1f} MiB (peak {:.1f} MiB)", static_cast<double>(counters.PagefileUsage) / mib,
                        static_cast<double>(counters.PeakPagefileUsage) / mib),
        };
    }

    auto write_process_dump(const std::filesystem::path& stem) -> std::expected<std::filesystem::path, std::string>
    {
        // dbghelp is loaded only here, on the failure path: no link dependency, no load at start-up
        struct Library
        {
            HMODULE handle;
            ~Library() { if (handle != nullptr) FreeLibrary(handle); }
        } const dbghelp{ LoadLibraryW(L"dbghelp.dll") };
        if (dbghelp.handle == nullptr) return std::unexpected{ std::string{ "dbghelp.dll not found" } };

        using WriteDump = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                        PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
        // GetProcAddress returns a generic FARPROC: bit_cast to the documented signature
        const auto write = std::bit_cast<WriteDump>(GetProcAddress(dbghelp.handle, "MiniDumpWriteDump"));
        if (write == nullptr) return std::unexpected{ std::string{ "MiniDumpWriteDump missing in dbghelp.dll" } };

        std::filesystem::path path = stem;
        path += ".dmp";
        struct File
        {
            HANDLE handle;
            ~File() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
        } const file{ CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr) };
        if (file.handle == INVALID_HANDLE_VALUE) return std::unexpected{ std::format("can't create {}", path.string()) };

        // Threads, their stacks and the memory those stacks point to: enough for a backtrace with locals,
        // far smaller than a full-memory dump (which would also copy every mapped GPU buffer)
        const auto kind = static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory
                                                     | MiniDumpWithDataSegs | MiniDumpWithUnloadedModules);
        if (write(GetCurrentProcess(), GetCurrentProcessId(), file.handle, kind, nullptr, nullptr, nullptr) == 0)
            return std::unexpected{ std::format("MiniDumpWriteDump failed (error {})", GetLastError()) };
        return path;
    }
#else
    auto executable_path() -> std::filesystem::path
    {
    #if defined(__linux__)
        std::error_code error;   // no throw: an empty path just means "unknown"
        return std::filesystem::read_symlink("/proc/self/exe", error);
    #else
        return {};
    #endif
    }

    auto process_id() noexcept -> std::uint64_t { return static_cast<std::uint64_t>(::getpid()); }

    auto memory_lines() -> std::vector<std::string>
    {
        std::vector<std::string> out;
    #if defined(__linux__)
        // The kernel's own accounting: resident now, its peak, the address space, the heap and threads
        std::ifstream status{ "/proc/self/status" };
        for (std::string line; std::getline(status, line);)
        {
            constexpr std::array keys{ "VmRSS:", "VmHWM:", "VmSize:", "VmData:", "Threads:" };
            for (const std::string_view key : keys)
                if (line.starts_with(key)) out.push_back(line);
        }
    #endif
        return out;
    }

    auto write_process_dump(const std::filesystem::path& stem) -> std::expected<std::filesystem::path, std::string>
    {
    #if defined(__linux__)
        std::filesystem::path path = stem;
        path += ".core";
        // gcore attaches with ptrace. Under Yama (ptrace_scope 1, the default on Fedora and Arch)
        // only an ancestor may attach, and gcore is our child: allow it explicitly, then take it back
        static_cast<void>(prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0));   // EINVAL without Yama: fine

        // gcore -o <prefix> <pid> writes <prefix>.<pid>
        std::string program = "gcore";
        std::string flag    = "-o";
        std::string prefix  = path.string();
        std::string pid     = std::to_string(::getpid());
        std::array<char*, 5> argv{ program.data(), flag.data(), prefix.data(), pid.data(), nullptr };

        // gcore talks a lot: its output goes nowhere, the report says what happened
        posix_spawn_file_actions_t actions{};
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        pid_t      child  = 0;
        const int  spawned = posix_spawnp(&child, "gcore", &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);

        int status = 0;
        if (spawned == 0)
            while (waitpid(child, &status, 0) == -1 && errno == EINTR) {}   // a signal mid-wait is not the end
        static_cast<void>(prctl(PR_SET_PTRACER, 0, 0, 0, 0));

        if (spawned != 0) return std::unexpected{ std::string{ "gcore not found (install gdb)" } };
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            return std::unexpected{ std::format("gcore failed (exit {}): ptrace not allowed?", WIFEXITED(status) ? WEXITSTATUS(status) : -1) };

        std::error_code error;
        std::filesystem::rename(prefix + "." + pid, path, error);
        if (error) return std::unexpected{ std::format("gcore wrote no {}.{}", prefix, pid) };
        return path;
    #else
        static_cast<void>(stem);
        return std::unexpected{ std::string{ "process dumps: Linux and Windows only" } };
    #endif
    }
#endif
}
