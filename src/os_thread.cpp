// The one file with per-OS code for threads: everything else calls vkl::os::.
#include <vkl/os_thread.hpp>
#include <algorithm>
#include <array>
#include <bit>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>   // SetThreadDescription (Windows 10 1607+), GetCurrentThreadId
#else
    #include <pthread.h>   // pthread_setname_np
    #include <unistd.h>    // gettid (glibc 2.30+, Android's bionic)
#endif

namespace vkl::os
{
    auto thread_name(std::string_view name) -> std::string
    {
        std::string full = name.starts_with(thread_prefix) ? std::string{ name }
                                                           : std::string{ thread_prefix } + std::string{ name };
        if (full.size() > max_thread_name) full.resize(max_thread_name);
        return full;
    }

    void name_current_thread(std::string_view full_name) noexcept
    {
#if defined(_WIN32)
        // Looked up at run time, not linked: MinGW-w64's headers don't declare it
        // (found compiling with x86_64-w64-mingw32-g++ 13), and Windows before
        // 10 1607 doesn't have it. Absent = the thread just stays unnamed.
        using SetDescription         = HRESULT(WINAPI*)(HANDLE, PCWSTR);
        static const auto set_description = [] {
            const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
            // GetProcAddress returns a generic FARPROC: bit_cast to the real signature (same size, Win32 contract)
            return kernel != nullptr ? std::bit_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription")) : nullptr;
        }();
        if (set_description == nullptr) return;

        // UTF-8 -> UTF-16: the API only takes wide strings
        std::array<wchar_t, max_thread_name + 1> wide{};
        const int chars = MultiByteToWideChar(CP_UTF8, 0, full_name.data(), static_cast<int>(full_name.size()),
                                              wide.data(), static_cast<int>(max_thread_name));
        if (chars > 0) static_cast<void>(set_description(GetCurrentThread(), wide.data()));
#elif defined(__APPLE__)
        const std::string name{ full_name.substr(0, max_thread_name) };
        static_cast<void>(pthread_setname_np(name.c_str()));   // macOS: names the calling thread only
#else
        const std::string name{ full_name.substr(0, max_thread_name) };   // longer fails with ERANGE
        static_cast<void>(pthread_setname_np(pthread_self(), name.c_str()));
#endif
    }

    auto current_thread_id() noexcept -> std::uint64_t
    {
#if defined(_WIN32)
        return GetCurrentThreadId();
#elif defined(__APPLE__)
        std::uint64_t id = 0;
        static_cast<void>(pthread_threadid_np(nullptr, &id));
        return id;
#else
        return static_cast<std::uint64_t>(::gettid());
#endif
    }
}
