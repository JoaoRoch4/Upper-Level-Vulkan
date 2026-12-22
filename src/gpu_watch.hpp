#pragma once
#include "job_label.hpp"
#include <owl/async/registry.h>
#include <chrono>
#include <cstdint>
#include <optional>

namespace vkl::detail
{
    /**
     * What a GPU thread is waiting for, told to owl::async's registry: while a
     * job is on the GPU the thread is at "job N on the GPU", and a Watchdog speaks
     * when that takes longer than gpu_timeout. Worker-only. Declared before any
     * other Busy of the same scope, so theirs nest inside it.
     */
    class GpuWatch
    {
    public:
        explicit GpuWatch(std::chrono::milliseconds limit) noexcept : limit_{ limit } {}

        /** The oldest job on the GPU, or 0 for none: then the thread is idle, and nobody asks it for anything. */
        void follow(std::uint64_t ticket)
        {
            if (ticket == ticket_) return;
            busy_.reset();
            ticket_ = ticket;
            if (ticket != 0) busy_.emplace(JobLabel<"job ", " on the GPU">{ ticket }, limit_);
        }

    private:
        std::chrono::milliseconds       limit_;
        std::uint64_t                   ticket_ = 0;
        std::optional<owl::async::Busy> busy_;
    };
}
