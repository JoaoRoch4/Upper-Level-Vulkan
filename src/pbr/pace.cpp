#include <pbr/pace.hpp>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace pbr
{
    namespace
    {
        /** A frame may be so much late: a display's own don't come evenly. */
        constexpr float slack = 1.15F;
        /** After longer than this, it wasn't drawing. */
        constexpr float pause = 0.25F;
        /** Fewer pixels help if a frame then takes less than this of what it did. */
        constexpr float helps = 0.93F;
        /** Windows: about a second at first, and at most twenty. */
        constexpr int first_wait = 6;
        constexpr int last_wait  = 120;
    }

    Pace::Pace(const Desc& desc) noexcept
        : frame_{ desc.frame }, most_{ 0 }, wait_{ first_wait }
    {
        while (most_ + 1 < shares.size() && shares[most_ + 1] >= desc.least - 1e-3F) ++most_;
    }

    auto Pace::of(std::uint32_t pixels) const noexcept -> std::uint32_t
    {
        return std::max(1U, static_cast<std::uint32_t>(std::lround(static_cast<float>(pixels) * share())));
    }

    void Pace::restart() noexcept
    {
        level_  = 0;
        count_  = 0;
        before_ = 0.0F;
        trying_ = false;
        calm_   = 0;
        wait_   = first_wait;
        idle_   = 0;
    }

    auto Pace::took(float seconds) noexcept -> bool
    {
        if (!(seconds > 0.0F) || seconds > pause)
        {
            count_ = 0;
            return false;
        }
        times_[count_++] = seconds;
        if (count_ < window) return false;
        count_ = 0;
        // Without the longest: one frame held by something else says nothing
        std::ranges::nth_element(times_, times_.end() - 1);
        return decide(std::accumulate(times_.begin(), times_.end() - 1, 0.0F) / static_cast<float>(window - 1));
    }

    auto Pace::move(std::size_t level) noexcept -> bool
    {
        const bool other = level != level_;
        level_ = level;
        calm_  = 0;
        return other;
    }

    auto Pace::decide(float mean) noexcept -> bool
    {
        const bool late  = mean > frame_ * slack;
        const bool tried = std::exchange(trying_, false);
        idle_            = std::max(0, idle_ - 1);
        if (!late)
        {
            before_ = 0.0F;
            if (tried) wait_ = std::max(first_wait, wait_ / 2);
            if (++calm_ < wait_ || level_ == 0) return false;
            trying_ = true;
            return move(level_ - 1);
        }
        if (tried)
        {
            wait_ = std::min(last_wait, wait_ * 2);
            return move(level_ + 1);
        }
        if (idle_ > 0) return move(level_);
        if (level_ == most_)
        {
            // Only here can it be known: a display shows a frame at its next turn, so half a gain shows as none
            if (before_ <= 0.0F || mean <= before_ * helps) return move(level_);
            before_ = 0.0F;
            idle_   = last_wait;
            return move(from_);
        }
        if (before_ <= 0.0F)
        {
            before_ = mean;
            from_   = level_;
        }
        // The cost goes by the pixels, both ways of the picture
        const float share_for = share() * std::sqrt(frame_ / mean);
        std::size_t next      = level_ + 1;
        while (next < most_ && shares[next] > share_for) ++next;
        return move(next);
    }
}
