#pragma once
#include "build.hpp"
#include "vk_config.hpp"
#include "vk_meta.hpp"
#include <cstdint>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>

// Tracy, when the build asks for it (VKL_PROFILE: the "profile" feature of
// vcpkg.json, python build.py --features profile). Without it every type here
// is empty and every function does nothing: zones cost nothing in a normal build.
#if defined(VKL_PROFILE)
    #include <tracy/Tracy.hpp>
    #include <tracy/TracyVulkan.hpp>
#endif

namespace vkl
{
    class GpuContext;
}

/**
 * Profiling with Tracy, without its macros.
 *
 * Tracy's macros exist to give every zone a static source location. Tracy
 * also takes the location at run time (the "transient" zones), so here it
 * comes from std::source_location as a default argument, like make() does:
 *
 *     const vkl::profile::Zone zone{ "decode" };              // CPU, to the end of the scope
 *     const vkl::profile::GpuZone gpu{ timeline, cmd, "blur" };   // GPU, timestamps in cmd
 *
 * The run-time location costs one small allocation per zone: fine for the
 * coarse zones vkl places (a frame, a job, a wait), not for a tight loop.
 */
namespace vkl::profile
{
    /** A named CPU zone, from construction to the end of the scope. */
    class Zone
    {
    public:
        explicit Zone(std::string_view name, std::source_location where = std::source_location::current()) noexcept
#if defined(VKL_PROFILE)
            : zone_{ where.line(),
                     where.file_name(), std::char_traits<char>::length(where.file_name()),
                     where.function_name(), std::char_traits<char>::length(where.function_name()),
                     name.data(), name.size(),
                     0 }   // color 0: Tracy picks one
        {
        }
#else
        {
            static_cast<void>(name);
            static_cast<void>(where);
        }
#endif

        Zone(const Zone&) = delete;
        auto operator=(const Zone&) -> Zone& = delete;
        Zone(Zone&&) = delete;
        auto operator=(Zone&&) -> Zone& = delete;
        ~Zone() = default;

    private:
#if defined(VKL_PROFILE)
        tracy::ScopedZone zone_;
#endif
    };

    /** End of a frame for Tracy's frame graph (vkl calls it after each present). */
    inline void frame_mark() noexcept
    {
#if defined(VKL_PROFILE)
        tracy::Profiler::SendFrameMark(nullptr);
#endif
    }

    /**
     * One GPU timeline in Tracy: a query pool whose timestamps are written
     * around GpuZones and read back by collect(). One per thread that records
     * (a GpuThread, a FrameRing): Tracy's context is not shared between them.
     */
    class GpuTimeline
    {
    public:
        class Key { Key() = default; friend class GpuTimeline; };   // passkey: only create() makes one

        /**
         * Creates the query pool and calibrates it with a few submissions on
         * the context's queue (under the queue's lock). Empty without VKL_PROFILE.
         */
        [[nodiscard]] static auto create(GpuContext& ctx, std::string_view name) -> std::unique_ptr<GpuTimeline>;

        GpuTimeline(const GpuTimeline&) = delete;
        auto operator=(const GpuTimeline&) -> GpuTimeline& = delete;
        GpuTimeline(GpuTimeline&&) = delete;
        auto operator=(GpuTimeline&&) -> GpuTimeline& = delete;
        /**
         * Destroys the query pool right away: owners wait for the GPU before
         * their members die (FrameRing idles, GpuThread drains its jobs), the
         * same guarantee their own fences and pools rely on.
         */
        ~GpuTimeline();

        /**
         * Reads the timestamps the GPU finished and records the reset of their
         * queries into cmd. At the start of each recording, outside a render pass.
         */
        void collect(vk::CommandBuffer cmd) noexcept;

#if defined(VKL_PROFILE)
        GpuTimeline(Key, tracy::VkCtx* ctx) noexcept;

        [[nodiscard]] auto tracy_context() const noexcept -> tracy::VkCtx* { return ctx_; }

    private:
        tracy::VkCtx* ctx_;
#endif
    };

    /** A named GPU zone: timestamps around what is recorded into cmd while it lives. */
    class GpuZone
    {
    public:
        /** A null timeline (profiling off, or a recorder without one) records nothing. */
        GpuZone(GpuTimeline* timeline, vk::CommandBuffer cmd, std::string_view name,
                std::source_location where = std::source_location::current()) noexcept
#if defined(VKL_PROFILE)
            : scope_{ timeline != nullptr ? timeline->tracy_context() : nullptr,
                      where.line(),
                      where.file_name(), std::char_traits<char>::length(where.file_name()),
                      where.function_name(), std::char_traits<char>::length(where.function_name()),
                      name.data(), name.size(),
                      c(cmd),
                      timeline != nullptr }   // inactive scope: no timestamp, no message
        {
        }
#else
        {
            static_cast<void>(timeline);
            static_cast<void>(cmd);
            static_cast<void>(name);
            static_cast<void>(where);
        }
#endif

        GpuZone(const GpuZone&) = delete;
        auto operator=(const GpuZone&) -> GpuZone& = delete;
        GpuZone(GpuZone&&) = delete;
        auto operator=(GpuZone&&) -> GpuZone& = delete;
        ~GpuZone() = default;   // Tracy writes the closing timestamp here: before the buffer ends

    private:
#if defined(VKL_PROFILE)
        tracy::VkCtxScope scope_;
#endif
    };

    /**
     * A GpuZone that outlives the function that opened it (a frame: opened in
     * begin(), closed in submit()). Null when there is no timeline, so a
     * build without profiling never allocates.
     */
    [[nodiscard]] inline auto open_gpu_zone(GpuTimeline* timeline, vk::CommandBuffer cmd, std::string_view name,
                                            std::source_location where = std::source_location::current())
        -> std::unique_ptr<GpuZone>
    {
        if (timeline == nullptr) return nullptr;
        return std::make_unique<GpuZone>(timeline, cmd, name, where);
    }
}
