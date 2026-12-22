#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace vkl::os
{
    /**
     * What a debugger, top -H and perf show for a thread called name:
     * "decoder" -> "decoder-owl". The stl names its threads so
     * (owl::async::thread::create), vkl's among them; on Linux it is name that is
     * cut to fit the 15 characters, never the mark.
     */
    [[nodiscard]] auto thread_name(std::string_view name) -> std::string;

    /** What the name of every thread of ours ends in, to tell them from the driver's. */
    inline constexpr std::string_view thread_mark = "-owl";

    /**
     * The calling thread's name as the OS has it (pthread_getname_np /
     * GetThreadDescription); empty when it has none or the OS can't tell.
     * Unnamed threads on Linux report the process name, as `top -H` shows.
     */
    [[nodiscard]] auto current_thread_name() -> std::string;

    /** The kernel's id for the calling thread, as debuggers show it (gettid / GetCurrentThreadId). */
    [[nodiscard]] auto current_thread_id() noexcept -> std::uint64_t;
}
