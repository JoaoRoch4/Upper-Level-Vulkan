#include "judge.hpp"

#include <vkl/log.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <utility>

namespace
{
    using owl::sdl::Picture;

    struct Color
    {
        float red{ 0.0F };   // 0 to 1
        float green{ 0.0F };
        float blue{ 0.0F };
    };

    /** The color at (x, y), 0 to 1 over the whole picture, then so many pixels to the right. */
    [[nodiscard]] auto pixel(const Picture& shot, float x, float y, int right = 0) -> Color
    {
        const auto place = [](float share, int length) { return static_cast<int>(std::lround(share * static_cast<float>(length))); };
        const int  column = std::clamp(place(x, shot.size.width) + right, 0, shot.size.width - 1);
        const int  row    = std::clamp(place(y, shot.size.height), 0, shot.size.height - 1);
        const auto& texel = shot.texels[static_cast<std::size_t>(row) * static_cast<std::size_t>(shot.size.width) + static_cast<std::size_t>(column)];
        const auto  share = [](std::uint8_t value) { return static_cast<float>(value) / 255.0F; };
        return { share(texel[0]), share(texel[1]), share(texel[2]) };
    }

    [[nodiscard]] constexpr auto light(Color c) -> float
    {
        return (std::max({ c.red, c.green, c.blue }) + std::min({ c.red, c.green, c.blue })) / 2.0F;
    }
    static_assert(light({ 1.0F, 0.0F, 0.5F }) == 0.5F);

    /** How much a value changes from one pixel to the next, in the middle of the picture, where the cube is. */
    template <typename Value>
    [[nodiscard]] auto grain(const Picture& shot, Value&& value) -> float
    {
        constexpr int across = 60;   // pixels
        float         sum    = 0.0F;
        for (int row = 0; row < across; ++row)
        {
            const float y = 0.5F + static_cast<float>(row - across / 2) / static_cast<float>(shot.size.height);
            for (int column = 0; column < across; ++column)
                sum += std::abs(value(0.5F, y, column - across / 2 + 1) - value(0.5F, y, column - across / 2));
        }
        return sum / static_cast<float>(across * across);
    }

    void save(const Shots& shots)
    {
        const char* folder = std::getenv("VKL_CUBE_SHOTS");
        if (folder == nullptr) return;
        const std::array named{ std::pair{ "in_front.png", &shots.in_front }, std::pair{ "behind.png", &shots.behind },
                                std::pair{ "right.png", &shots.right }, std::pair{ "left.png", &shots.left } };
        for (const auto& [name, shot] : named)
            if (const auto saved = owl::sdl::save_png(*shot, std::filesystem::path{ folder } / name); !saved)
                vkl::println("{}: {}", name, saved.error().text());
    }
}

auto looks_right(const Shots& shots) -> bool
{
    save(shots);

    // the stone is more red here and more blue there; a plain gray cube isn't, whatever the light does
    const float stone = grain(shots.in_front, [&](float x, float y, int right) {
        const Color c = pixel(shots.in_front, x, y, right);
        return c.red / std::max(c.blue, 0.001F);
    });
    // a bump is bright on the lamp's side: divided, the two pictures cancel the stone's color and leave the relief
    const float bumps = grain(shots.right, [&](float x, float y, int right) {
        return light(pixel(shots.right, x, y, right)) / std::max(light(pixel(shots.left, x, y, right)), 0.001F);
    });
    const bool textured = stone > 0.009F;
    const bool relief   = bumps > 0.03F;
    vkl::println("grain {:.4f}, relief {:.4f}: {}, {}", stone, bumps, textured ? "of stone" : "PLAIN OR MISSING", relief ? "bumpy" : "FLAT");

    const float bright = light(pixel(shots.in_front, 0.5F, 0.5F));
    const float dark   = light(pixel(shots.behind, 0.5F, 0.5F));
    const bool  lit    = bright > dark * 1.5F;
    vkl::println("lamp in front {:.2f}, behind {:.2f}: {}", bright, dark, lit ? "lit" : "NOT LIT");

    // the lamp behind the cube throws its shadow to the front, along the middle of the floor
    const float middle   = light(pixel(shots.behind, 0.5F, 0.93F));
    const float sides    = std::min(light(pixel(shots.behind, 0.08F, 0.93F)), light(pixel(shots.behind, 0.92F, 0.93F)));
    const bool  shadowed = middle < sides * 0.85F;
    vkl::println("floor {:.2f} in the middle, {:.2f} at the sides: {}", middle, sides, shadowed ? "a shadow" : "NO SHADOW");

    return textured && relief && lit && shadowed;
}
