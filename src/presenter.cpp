#include <vkl/presenter.hpp>
#include <vkl/log.hpp>

namespace vkl
{
    Presenter::Presenter(Key, ref_ptr<GpuContext> ctx, vk::SurfaceKHR surface) noexcept
        : ctx_{ std::move(ctx) }
        , surface_{ ctx_->instance(), surface }
        , swap_{}
        , pool_{}
        , ring_{}
        , pending_mode_{}
        , requested_{}
        , stale_{ false }
    {
    }

    /** Members go in reverse: ring (waits idle, detaches), pool, swapchain, surface. */
    Presenter::~Presenter() = default;

    /**
     * Adopts the surface first, so it is destroyed on every failure path too;
     * then swapchain, pool and ring.
     */
    auto Presenter::create(ref_ptr<GpuContext> ctx, const PresenterDesc& desc) -> std::expected<ref_ptr<Presenter>, vk::Result>
    {
        auto self = make_ref<Presenter>(Key{}, ctx, desc.surface);

        auto swap = Swapchain::create(ctx, { .surface = desc.surface, .extent = desc.extent, .mode = desc.mode, .encoded = desc.encoded });
        if (!swap) return std::unexpected{ swap.error() };
        self->swap_      = std::move(*swap);
        self->requested_ = desc.extent;

        auto pool = CommandPool::create(ctx, vke::PoolUsage::PerFrame);
        if (!pool) return std::unexpected{ pool.error() };
        self->pool_ = std::move(*pool);

        auto ring = FrameRing::create(self->pool_, desc.frames_in_flight);
        if (!ring) return std::unexpected{ ring.error() };
        self->ring_.emplace(std::move(*ring));
        return self;
    }

    /**
     * Rebuild when needed (size changed, last present said so, new mode),
     * then the usual wait -> acquire -> begin. An out-of-date acquire marks
     * the swapchain stale and skips: the next call rebuilds it.
     */
    auto Presenter::begin(vk::Extent2D window) -> std::optional<Frame>
    {
        if (window.width == 0 || window.height == 0) return std::nullopt;   // minimized: nothing to draw into

        // Compared with what we asked for, not with swap_->extent(): the driver may
        // clamp the size, and comparing with the clamped one would rebuild every frame
        const bool resized = window != requested_;
        if (stale_ || resized || pending_mode_)
        {
            const auto mode = pending_mode_.value_or(swap_->requested_mode());
            if (!swap_->recreate(window, mode)) return std::nullopt;   // e.g. surface lost for a moment: try again
            pending_mode_.reset();
            requested_ = window;
            stale_     = false;
        }

        auto frame = Frame::begin(*ring_, *swap_);
        if (!frame)
        {
            stale_ = true;
            return std::nullopt;
        }
        return std::move(*frame);
    }

    void Presenter::present(Frame&& frame)
    {
        if (std::move(frame).present() != vke::SwapStatus::Ok) stale_ = true;
    }
}
