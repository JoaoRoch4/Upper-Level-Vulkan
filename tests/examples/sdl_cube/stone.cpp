#include "stone.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <utility>

namespace
{
    using owl::sdl::Picture;
    using Texel = Picture::Texel;

    using Four = std::array<std::uint8_t, 4>;       // one channel of four neighbours
    using Mean = std::uint8_t (*)(const Four&);

    [[nodiscard]] constexpr auto mean(const Four& four) -> std::uint8_t
    {
        return static_cast<std::uint8_t>((four[0] + four[1] + four[2] + four[3] + 2) / 4);
    }
    static_assert(mean({ 0, 0, 255, 255 }) == 128);

    /** Colors are averaged as light, not as sRGB bytes (a square is close enough), or the stone darkens far away. */
    [[nodiscard]] auto mean_light(const Four& four) -> std::uint8_t
    {
        double sum = 0.0;
        for (const std::uint8_t value : four) sum += static_cast<double>(value) * value;
        return static_cast<std::uint8_t>(std::lround(std::sqrt(sum / 4.0)));
    }

    /** A texel, or the closest one when it would be past the border. */
    [[nodiscard]] auto at(const Picture& picture, int x, int y) -> const Texel&
    {
        const auto column = static_cast<std::size_t>(std::min(x, picture.size.width - 1));
        const auto row    = static_cast<std::size_t>(std::min(y, picture.size.height - 1));
        return picture.texels[row * static_cast<std::size_t>(picture.size.width) + column];
    }

    [[nodiscard]] auto halved(const Picture& from, Mean average) -> Picture
    {
        Picture half{ .size = { std::max(from.size.width / 2, 1), std::max(from.size.height / 2, 1) }, .texels = {} };
        half.texels.reserve(static_cast<std::size_t>(half.size.width) * static_cast<std::size_t>(half.size.height));
        for (int y = 0; y < half.size.height; ++y)
            for (int x = 0; x < half.size.width; ++x)
            {
                const std::array<Texel, 4> from_texels{ at(from, 2 * x, 2 * y), at(from, 2 * x + 1, 2 * y),
                                                        at(from, 2 * x, 2 * y + 1), at(from, 2 * x + 1, 2 * y + 1) };
                Texel texel{};
                for (std::size_t channel = 0; channel < texel.size(); ++channel)
                    texel[channel] = average({ from_texels[0][channel], from_texels[1][channel],
                                               from_texels[2][channel], from_texels[3][channel] });
                half.texels.push_back(texel);
            }
        return half;
    }

    [[nodiscard]] auto pyramid(const char* map, Mean average) -> std::expected<Pyramid, std::string>
    {
        const auto file  = std::filesystem::path{ VKL_CUBE_TEXTURES } / ("dark_rock_02_" + std::string{ map } + "_1k.jpg");
        auto       whole = owl::sdl::load_picture(file);
        if (!whole) return std::unexpected{ file.string() + ": " + whole.error().text() };

        Pyramid levels;
        levels.push_back(std::move(*whole));
        while (levels.back().size.width > 1 || levels.back().size.height > 1)
        {
            Picture next = halved(levels.back(), average);
            levels.push_back(std::move(next));
        }
        return levels;
    }
}

auto Stone::load() -> std::expected<Stone, std::string>
{
    auto color = pyramid("diff", &mean_light);
    if (!color) return std::unexpected{ color.error() };
    auto normal = pyramid("nor_gl", &mean);
    if (!normal) return std::unexpected{ normal.error() };
    auto arm = pyramid("arm", &mean);
    if (!arm) return std::unexpected{ arm.error() };
    return Stone{ .color = std::move(*color), .normal = std::move(*normal), .arm = std::move(*arm) };
}
