#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace vkl::os
{
    /**
     * Every thread vkl starts is named "vkl-<name>": debuggers, top -H, Nsight
     * and Tracy sort threads by name, so all of vkl's sit together.
     */
    inline constexpr std::string_view thread_prefix = "vkl-";

    /**
     * Longest name the OS keeps. Linux and Android: 16 bytes with the NUL
     * (pthread_setname_np fails with ERANGE past that). Windows'
     * SetThreadDescription has no practical limit.
     */
#if defined(_WIN32)
    inline constexpr std::size_t max_thread_name = 256;
#else
    inline constexpr std::size_t max_thread_name = 15;
#endif

    /**
     * "decoder" -> "vkl-decoder": adds the prefix (unless already there) and
     * cuts to max_thread_name. constexpr-friendly logic, so tests can predict it.
     */
    [[nodiscard]] auto thread_name(std::string_view name) -> std::string;

    /** Names the calling thread (pthread_setname_np / SetThreadDescription). Best effort, never fails loudly. */
    void name_current_thread(std::string_view full_name) noexcept;

    /**
     * The calling thread's name as the OS has it (pthread_getname_np /
     * GetThreadDescription); empty when it has none or the OS can't tell.
     * Unnamed threads on Linux report the process name, as `top -H` shows.
     */
    [[nodiscard]] auto current_thread_name() -> std::string;

    /** The kernel's id for the calling thread, as debuggers show it (gettid / GetCurrentThreadId). */
    [[nodiscard]] auto current_thread_id() noexcept -> std::uint64_t;
}
