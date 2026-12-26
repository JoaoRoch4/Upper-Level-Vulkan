#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

/**
 * pbr::Pace: how finely to draw, so that the frames come in time (the user,
 * 2026-12-26: "se eu colocar o modelo mais perto possível, começa a lagar. Mas
 * se eu colocar lá longe, aí ele roda super suave"). What fills the screen
 * costs by the pixel: drawn in a smaller Canvas, and laid over the screen
 * larger, it costs that much less.
 *
 *   pbr::Pace pace;                                       // 60 frames a second
 *   if (pace.took(seconds)) ...                           // each frame: a new size
 *   Canvas::create(device, pace.of(width), pace.of(height));
 *
 * It needs no clock of the GPU's, and knows no API: it goes by when the frames
 * come. One that is late is drawn with fewer pixels; when they have been in
 * time for a while, it tries more, and waits longer each time that fails, so
 * the picture doesn't go back and forth. Where even the fewest don't help (the
 * processor is what is slow), it gives them all back.
 */
namespace pbr
{
    class Pace
    {
    public:
        struct Desc
        {
            float frame = 1.0F / 60.0F;   ///< Seconds a frame has. A display's own, or longer
            float least = 0.5F;           ///< Of each side of the picture: no less than this
        };

        Pace() noexcept : Pace(Desc{}) {}
        explicit Pace(const Desc& desc) noexcept;

        /** So much of each side is drawn, of 1. */
        [[nodiscard]] auto share() const noexcept -> float { return shares[level_]; }
        /** A side of so many pixels, at that share. */
        [[nodiscard]] auto of(std::uint32_t pixels) const noexcept -> std::uint32_t;

        /** A frame came so many seconds after the one before. Whether share() is another now. */
        auto took(float seconds) noexcept -> bool;
        /** All of the pixels again: what is drawn is something else now. */
        void restart() noexcept;

        /** A few steps, and not any number: a Canvas is made anew for each. */
        static constexpr std::array shares{ 1.0F, 0.85F, 0.7F, 0.6F, 0.5F, 0.4F, 0.33F };

    private:
        /** It goes by so many frames at a time. */
        static constexpr std::size_t window = 10;

        auto decide(float mean) noexcept -> bool;
        auto move(std::size_t level) noexcept -> bool;

        float       frame_;
        std::size_t most_;               ///< The last level Desc::least allows
        std::size_t level_ = 0;
        std::array<float, window> times_{};
        std::size_t count_ = 0;
        float       before_ = 0.0F;      ///< A frame's time when it began to go down; 0: it isn't
        std::size_t from_   = 0;         ///< And from which level
        bool        trying_ = false;     ///< It has just gone up
        int         calm_   = 0;         ///< Windows in time, one after another
        int         wait_   = 0;         ///< So many of them before it goes up
        int         idle_   = 0;         ///< Windows in which it won't go down: it didn't help
    };
}
