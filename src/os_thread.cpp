// The one file with per-OS code for threads: everything else calls vkl::os::.
#include <vkl/os_thread.hpp>
#include <vkl/build.hpp>
#include <algorithm>
#include <array>
#include <bit>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #ifndef NOMINMAX   // MinGW's libstdc++ already defines it
        #define NOMINMAX
    #endif
    #include <windows.h>   // SetThreadDescription (Windows 10 1607+), GetCurrentThreadId
#else
    #include <pthread.h>   // pthread_setname_np
    #include <unistd.h>    // gettid (glibc 2.30+, Android's bionic)
#endif

#if defined(VKL_PROFILE)
    #include <tracy/Tracy.hpp>   // after <windows.h>: this file stays free of Vulkan's headers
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
#if defined(VKL_PROFILE)
        // Tracy copies it and has no 15-char limit; a fixed buffer keeps this noexcept function allocation-free
        std::array<char, 64> tracy_name{};
        std::ranges::copy(full_name.substr(0, tracy_name.size() - 1), tracy_name.begin());
        tracy::SetThreadName(tracy_name.data());
#endif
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

    auto current_thread_name() -> std::string
    {
#if defined(_WIN32)
        // Same reason as SetThreadDescription above: not in MinGW's headers, absent before Windows 10 1607
        using GetDescription                 = HRESULT(WINAPI*)(HANDLE, PWSTR*);
        static const auto get_description = [] {
            const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
            return kernel != nullptr ? std::bit_cast<GetDescription>(GetProcAddress(kernel, "GetThreadDescription")) : nullptr;
        }();
        if (get_description == nullptr) return {};
        PWSTR wide = nullptr;
        if (FAILED(get_description(GetCurrentThread(), &wide)) || wide == nullptr) return {};
        // UTF-16 -> UTF-8: ask for the size, then convert (the size includes the NUL)
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
        std::string name(static_cast<std::size_t>(std::max(bytes, 0)), '\0');
        if (bytes > 0) WideCharToMultiByte(CP_UTF8, 0, wide, -1, name.data(), bytes, nullptr, nullptr);
        if (!name.empty()) name.pop_back();   // the converted NUL
        LocalFree(wide);   // the API allocated it with LocalAlloc
        return name;
#else
        std::array<char, max_thread_name + 1> buffer{};   // the kernel's 16 bytes, NUL included
        if (pthread_getname_np(pthread_self(), buffer.data(), buffer.size()) != 0) return {};
        return std::string{ buffer.data() };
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
