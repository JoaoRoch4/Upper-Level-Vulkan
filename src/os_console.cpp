// Per-OS code for console output (the thread half is in os_thread.cpp).
// Out of the unity build: <windows.h> defines macros (min, max, near...) that must not reach other files.
#include <vkl/os_console.hpp>
#include <bit>
#include <cstdint>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #ifndef NOMINMAX   // MinGW's libstdc++ already defines it
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <io.h>   // _get_osfhandle, _fileno
    #include <string>
#else
    #include <unistd.h>   // isatty
#endif

namespace vkl::os
{
#if defined(_WIN32)
    namespace
    {
        /** The console behind a CRT stream, or nullptr when it is a file or a pipe. */
        auto console_of(std::FILE* stream) noexcept -> HANDLE
        {
            const intptr_t raw = _get_osfhandle(_fileno(stream));
            if (raw == -1) return nullptr;
            // _get_osfhandle returns the HANDLE as an integer (CRT contract): same size, bit_cast back
            const auto handle = std::bit_cast<HANDLE>(raw);
            DWORD      mode   = 0;
            return GetConsoleMode(handle, &mode) != 0 ? handle : nullptr;   // fails for files and pipes
        }
    }

    auto is_terminal(std::FILE* stream) noexcept -> bool { return console_of(stream) != nullptr; }

    auto enable_ansi(std::FILE* stream) noexcept -> bool
    {
        const HANDLE console = console_of(stream);
        if (console == nullptr) return true;   // a pipe: escapes pass through untouched (VKL_COLOR=always)
        DWORD mode = 0;
        if (GetConsoleMode(console, &mode) == 0) return false;
        if ((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0) return true;
        // Fails on consoles older than Windows 10: then the report goes out plain
        return SetConsoleMode(console, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
    }

    void write_text(std::FILE* stream, std::string_view utf8) noexcept
    {
        const HANDLE console = console_of(stream);
        if (console == nullptr || utf8.empty())
        {
            static_cast<void>(std::fwrite(utf8.data(), 1, utf8.size(), stream));
            return;
        }
        try
        {
            const int    bytes = static_cast<int>(utf8.size());
            const int    chars = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), bytes, nullptr, 0);   // size first
            std::wstring wide(static_cast<std::size_t>(chars), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, utf8.data(), bytes, wide.data(), chars);
            std::fflush(stream);   // what the CRT still buffers must come out before ours
            DWORD written = 0;
            static_cast<void>(WriteConsoleW(console, wide.data(), static_cast<DWORD>(chars), &written, nullptr));
        }
        catch (...)   // bad_alloc: a lost report line is better than terminate()
        {
        }
    }
#else
    auto is_terminal(std::FILE* stream) noexcept -> bool { return isatty(fileno(stream)) != 0; }

    auto enable_ansi(std::FILE* /*stream*/) noexcept -> bool { return true; }   // POSIX terminals speak ANSI

    void write_text(std::FILE* stream, std::string_view utf8) noexcept
    {
        static_cast<void>(std::fwrite(utf8.data(), 1, utf8.size(), stream));
    }
#endif
}
