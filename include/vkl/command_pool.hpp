#pragma once
#include "cmd.hpp"
#include "gpu_factory.hpp"
#include "profile.hpp"
#include "ref_ptr.hpp"
#include <concepts>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace vke
{
    enum class PoolUsage : std::uint8_t
    {
        OneShot,    ///< Short-lived work (uploads): driver may optimize for fast recycling
        PerFrame,   ///< Buffers re-recorded every frame
    };

    constexpr auto to_string(PoolUsage usage) noexcept -> std::string_view
    {
        switch (usage)
        {
            case PoolUsage::OneShot:  return "one-shot";
            case PoolUsage::PerFrame: return "per-frame";
        }
        std::unreachable();
    }
}

namespace vkl
{
    class CommandPool final : public RefCounted<CommandPool>
    {
    public:
        class Key { Key() = default; friend class CommandPool; };

        CommandPool(Key, ref_ptr<GpuContext> ctx, vk::UniqueCommandPool pool,
                    vk::UniqueCommandBuffer immediate, vk::UniqueFence immediate_done) noexcept;

        [[nodiscard]] static auto create(ref_ptr<GpuContext> ctx, vke::PoolUsage usage)
            -> std::expected<ref_ptr<CommandPool>, vk::Result>;

        /** Buffers must not outlive the pool: keep a ref_ptr to it next to them. */
        [[nodiscard]] auto allocate(std::uint32_t count)
            -> std::expected<std::vector<vk::UniqueCommandBuffer>, vk::Result>;

        /** Records through 'record', submits and blocks until the GPU is done. */
        template <std::invocable<Cmd> Record>
        [[nodiscard]] auto submit_now(Record&& record) -> std::expected<void, vk::Result>
        {
            if (auto begun = begin_immediate(); !begun) return begun;
            std::invoke(std::forward<Record>(record), Cmd{ immediate_.get(), &immediate_keep_ });   // caller fills it
            return finish_immediate();   // waits, then releases what cmd.keep() held
        }

        [[nodiscard]] auto queue() const noexcept -> GpuQueue& { return ctx_->queue(); }
        [[nodiscard]] auto device() const noexcept -> vk::Device { return ctx_->device(); }
        [[nodiscard]] auto context() const noexcept -> const ref_ptr<GpuContext>& { return ctx_; }

    private:
        [[nodiscard]] auto begin_immediate() -> std::expected<void, vk::Result>;
        [[nodiscard]] auto finish_immediate() -> std::expected<void, vk::Result>;

        ref_ptr<GpuContext>     ctx_;              // first: device outlives every handle below
        vk::UniqueCommandPool   pool_;
        vk::UniqueCommandBuffer immediate_;        // after pool_: freed into it before the pool dies
        vk::UniqueFence         immediate_done_;
        KeepList                immediate_keep_;   // last: released before the handles above
    };

    struct FrameSlot
    {
        vk::UniqueSemaphore          image_ready;   ///< Signaled by acquire, waited by submit
        vk::UniqueFence              done;          ///< Signaled when the GPU finishes this slot
        vk::UniqueCommandBuffer      cmd;
        std::optional<std::uint64_t> submitted;     ///< Frame number in flight in this slot, if any
        KeepList                     keep;          ///< What this frame's cmd.keep() holds until its fence
    };

    class FrameRing
    {
    public:
        [[nodiscard]] static auto create(ref_ptr<CommandPool> pool, std::uint32_t frames_in_flight)
            -> std::expected<FrameRing, vk::Result>;

        ~FrameRing();
        FrameRing(FrameRing&&) noexcept = default;                       // user-declared dtor would delete the implicit move
        auto operator=(FrameRing&&) noexcept -> FrameRing& = default;
        FrameRing(const FrameRing&) = delete;
        auto operator=(const FrameRing&) -> FrameRing& = delete;

        [[nodiscard]] auto wait() -> std::expected<void, vk::Result>;
        [[nodiscard]] auto image_ready() const noexcept -> vk::Semaphore;
        [[nodiscard]] auto begin() -> std::expected<Cmd, vk::Result>;
        [[nodiscard]] auto submit(vk::Semaphore present_signal) -> std::expected<void, vk::Result>;   ///< Window frame
        [[nodiscard]] auto submit() -> std::expected<void, vk::Result>;                              ///< Offscreen frame
        [[nodiscard]] auto queue() const noexcept -> GpuQueue& { return pool_->queue(); }

    private:
        FrameRing(ref_ptr<CommandPool> pool, std::vector<FrameSlot> frames) noexcept;

        [[nodiscard]] auto submit_impl(std::span<const vk::SemaphoreSubmitInfo> waits,
                                       std::span<const vk::SemaphoreSubmitInfo> signals)
            -> std::expected<void, vk::Result>;

        ref_ptr<CommandPool> pool_;     // first: frames are destroyed before the pool
        std::vector<FrameSlot>   frames_;
        std::uint32_t        index_;
        std::unique_ptr<profile::GpuTimeline> gpu_trace_;    // Tracy's GPU timeline of this ring (null without VKL_PROFILE)
        std::unique_ptr<profile::GpuZone>     frame_zone_;   // after gpu_trace_: the open frame's zone dies first
    };
}
