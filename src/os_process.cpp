// Per-OS code for the process as a whole (threads: os_thread.cpp, console: os_console.cpp).
// Out of the unity build, like the others: <windows.h> macros stay here.
#include <vkl/os_process.hpp>
#include <array>
#include <bit>
#include <format>
#include <fstream>
#include <memory>
#include <string_view>
#include <cstdlib>
#include <system_error>
#include <vector>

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

    namespace
    {
        /** Closes a Win32 handle at end of scope. */
        struct Handle
        {
            HANDLE value = nullptr;
            Handle() noexcept = default;
            explicit Handle(HANDLE h) noexcept : value{ h } {}
            Handle(const Handle&)                    = delete;
            auto operator=(const Handle&) -> Handle& = delete;
            ~Handle()
            {
                if (value != nullptr && value != INVALID_HANDLE_VALUE) CloseHandle(value);
            }
        };

        auto widen(std::string_view text) -> std::wstring
        {
            if (text.empty()) return {};
            const int    size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            std::wstring wide(static_cast<std::size_t>(size), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
            return wide;
        }

        /**
         * One argument quoted the way CommandLineToArgvW (and the MSVC CRT)
         * splits it back: backslashes only count before a quote.
         */
        void quote_into(std::wstring& line, std::wstring_view arg)
        {
            if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring_view::npos)
            {
                line += arg;
                return;
            }
            line += L'"';
            std::size_t slashes = 0;
            for (const wchar_t c : arg)
            {
                if (c == L'\\') { ++slashes; continue; }
                // Backslashes before a quote are doubled, plus one to escape the quote itself
                line.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
                slashes = 0;
                line += c;
            }
            line.append(slashes * 2, L'\\');   // before the closing quote: doubled
            line += L'"';
        }
    }

    auto run_program(std::span<const std::string> argv) -> std::expected<ProcessResult, std::string>
    {
        if (argv.empty()) return std::unexpected{ std::string{ "no program to run" } };

        std::wstring line;
        for (const std::string& arg : argv)
        {
            if (!line.empty()) line += L' ';
            quote_into(line, widen(arg));
        }

        // One pipe for stdout and stderr; only the child's end is inheritable
        SECURITY_ATTRIBUTES inherit{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
        Handle              read_end;
        Handle              write_end;
        if (CreatePipe(&read_end.value, &write_end.value, &inherit, 0) == 0)
            return std::unexpected{ std::string{ "CreatePipe failed" } };
        SetHandleInformation(read_end.value, HANDLE_FLAG_INHERIT, 0);
        const Handle nul{ CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr) };

        STARTUPINFOW startup{};
        startup.cb         = sizeof(startup);
        startup.dwFlags    = STARTF_USESTDHANDLES;
        startup.hStdInput  = nul.value;
        startup.hStdOutput = write_end.value;
        startup.hStdError  = write_end.value;
        PROCESS_INFORMATION process{};
        // No application name: Windows searches the first token like a command prompt would (PATH included)
        if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) == 0)
            return std::unexpected{ std::format("can't start {} (error {})", argv.front(), GetLastError()) };
        const Handle child{ process.hProcess };
        const Handle thread{ process.hThread };
        CloseHandle(write_end.value);   // ours closed: ReadFile ends when the child's copy closes
        write_end.value = nullptr;

        std::string             output;
        std::array<char, 4096>  buffer{};
        DWORD                   got = 0;
        while (ReadFile(read_end.value, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) != 0 && got > 0)
            output.append(buffer.data(), got);

        WaitForSingleObject(child.value, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(child.value, &code);
        return ProcessResult{ static_cast<int>(code), std::move(output) };
    }

    auto find_program(std::string_view name) -> std::filesystem::path
    {
        std::error_code error;
        const std::filesystem::path given{ name };
        std::filesystem::path       with_exe = given;
        if (!given.has_extension()) with_exe += ".exe";
        if (given.has_parent_path()) return std::filesystem::is_regular_file(with_exe, error) ? with_exe : std::filesystem::path{};

        const char* path_env = std::getenv("PATH");   // NOLINT: read, never stored
        for (std::string_view rest = path_env != nullptr ? path_env : ""; !rest.empty();)
        {
            const std::size_t     cut = rest.find(';');
            const std::filesystem::path candidate = std::filesystem::path{ rest.substr(0, cut) } / with_exe;
            if (std::filesystem::is_regular_file(candidate, error)) return candidate;
            rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 1);
        }
        return {};
    }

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

    namespace
    {
        /** Closes a file descriptor at end of scope. */
        struct Fd
        {
            int value = -1;
            Fd() noexcept = default;
            Fd(const Fd&)                    = delete;
            auto operator=(const Fd&) -> Fd& = delete;
            ~Fd() { reset(); }
            void reset() noexcept
            {
                if (value >= 0) ::close(value);
                value = -1;
            }
        };
    }

    auto run_program(std::span<const std::string> argv) -> std::expected<ProcessResult, std::string>
    {
        if (argv.empty()) return std::unexpected{ std::string{ "no program to run" } };

        // One pipe for stdout and stderr. O_CLOEXEC: no other child started meanwhile inherits it
        std::array<int, 2> ends{ -1, -1 };
        if (::pipe2(ends.data(), O_CLOEXEC) != 0) return std::unexpected{ std::string{ "pipe failed" } };
        Fd read_end;
        Fd write_end;
        read_end.value  = ends[0];
        write_end.value = ends[1];

        // posix_spawn wants char* const[]: writable copies, NUL-terminated list
        std::vector<std::string> args{ argv.begin(), argv.end() };
        std::vector<char*>       raw;
        for (std::string& arg : args) raw.push_back(arg.data());
        raw.push_back(nullptr);

        posix_spawn_file_actions_t actions{};
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, write_end.value, STDOUT_FILENO);   // dup2 drops O_CLOEXEC on the copy
        posix_spawn_file_actions_adddup2(&actions, write_end.value, STDERR_FILENO);
        pid_t     child   = 0;
        const int spawned = posix_spawnp(&child, raw.front(), &actions, nullptr, raw.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        write_end.reset();   // ours closed: read() sees EOF when the child's copies close
        if (spawned != 0)
            return std::unexpected{ std::format("can't start {}: {}", argv.front(), std::system_category().message(spawned)) };

        std::string            output;
        std::array<char, 4096> buffer{};
        for (;;)
        {
            const ssize_t got = ::read(read_end.value, buffer.data(), buffer.size());
            if (got > 0) output.append(buffer.data(), static_cast<std::size_t>(got));
            else if (got == 0 || errno != EINTR) break;   // EOF, or a real error
        }

        int status = 0;
        while (waitpid(child, &status, 0) == -1 && errno == EINTR) {}   // a signal mid-wait is not the end
        const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        return ProcessResult{ code, std::move(output) };
    }

    auto find_program(std::string_view name) -> std::filesystem::path
    {
        const std::filesystem::path given{ name };
        const auto runnable = [](const std::filesystem::path& p) {
            std::error_code error;
            return std::filesystem::is_regular_file(p, error) && ::access(p.c_str(), X_OK) == 0;
        };
        if (given.has_parent_path()) return runnable(given) ? given : std::filesystem::path{};

        const char* path_env = std::getenv("PATH");   // NOLINT: read, never stored
        for (std::string_view rest = path_env != nullptr ? path_env : ""; !rest.empty();)
        {
            const std::size_t           cut       = rest.find(':');
            const std::filesystem::path candidate = std::filesystem::path{ rest.substr(0, cut) } / given;
            if (runnable(candidate)) return candidate;
            rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 1);
        }
        return {};
    }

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
        const std::string pid    = std::to_string(::getpid());
        const std::string prefix = path.string();
        const std::array<std::string, 4> argv{ "gcore", "-o", prefix, pid };
        const auto ran = run_program(argv);
        static_cast<void>(prctl(PR_SET_PTRACER, 0, 0, 0, 0));

        if (!ran) return std::unexpected{ std::string{ "gcore not found (install gdb)" } };
        if (ran->exit_code != 0) return std::unexpected{ std::format("gcore failed (exit {}): ptrace not allowed?", ran->exit_code) };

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
