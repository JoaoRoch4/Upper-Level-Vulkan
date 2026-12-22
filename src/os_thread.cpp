// The one file with per-OS code for threads: everything else calls vkl::os::.
#include <vkl/os_thread.hpp>
#include <owl/async/registry.h>
#include <algorithm>
#include <array>
#include <bit>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #ifndef NOMINMAX   // MinGW's libstdc++ already defines it
        #define NOMINMAX
    #endif
    #include <windows.h>   // GetThreadDescription (Windows 10 1607+), GetCurrentThreadId
#else
    #include <pthread.h>   // pthread_getname_np
    #include <unistd.h>    // gettid (glibc 2.30+, Android's bionic)
#endif

namespace vkl::os
{
    auto thread_name(std::string_view name) -> std::string { return owl::async::detail::system_name(name); }

    auto current_thread_name() -> std::string
    {
#if defined(_WIN32)
        // Looked up at run time, not linked: MinGW-w64's headers don't declare it, and Windows before 10 1607 doesn't have it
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
        std::array<char, 16> buffer{};   // the kernel's limit, NUL included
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
