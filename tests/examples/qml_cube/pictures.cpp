#include "pictures.hpp"

#include <QImage>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <utility>

namespace
{
    using Texel = Picture::Texel;
    using Four  = std::array<std::uint8_t, 4>;   // the same channel of four neighbors

    /** The border goes on past the end: a side of odd length has no last neighbor. */
    [[nodiscard]] auto at(const Picture& picture, std::uint32_t x, std::uint32_t y) -> const Texel&
    {
        return picture.texels[std::size_t{ std::min(y, picture.height - 1) } * picture.width + std::min(x, picture.width - 1)];
    }

    /** For numbers (directions, roughness): their mean. */
    [[nodiscard]] constexpr auto mean(const Four& four) -> std::uint8_t
    {
        return static_cast<std::uint8_t>((four[0] + four[1] + four[2] + four[3] + 2) / 4);
    }
    static_assert(mean({ 0, 0, 255, 255 }) == 128);

    /** For sRGB colors: light adds up, not its code. Squaring is close to sRGB's curve and needs no pow(). */
    [[nodiscard]] auto mean_light(const Four& four) -> std::uint8_t
    {
        float sum = 0;
        for (const std::uint8_t value : four) sum += static_cast<float>(value) * static_cast<float>(value);
        return static_cast<std::uint8_t>(std::lround(std::sqrt(sum / 4)));
    }

    /** Half the size, rounded down, as OpenGL and Vulkan count levels: each texel out of the four it covers. */
    template <typename Average>
    [[nodiscard]] auto halved(const Picture& from, Average average) -> Picture
    {
        Picture to{ .width = std::max(from.width / 2, 1U), .height = std::max(from.height / 2, 1U), .texels = {} };
        to.texels.reserve(std::size_t{ to.width } * to.height);
        for (std::uint32_t y = 0; y < to.height; ++y)
        {
            for (std::uint32_t x = 0; x < to.width; ++x)
            {
                const std::array four{ at(from, 2 * x, 2 * y), at(from, 2 * x + 1, 2 * y), at(from, 2 * x, 2 * y + 1), at(from, 2 * x + 1, 2 * y + 1) };
                Texel& texel = to.texels.emplace_back();
                for (std::size_t channel = 0; channel < texel.size(); ++channel)
                    texel[channel] = average(Four{ four[0][channel], four[1][channel], four[2][channel], four[3][channel] });
            }
        }
        return to;
    }

    template <typename Average>
    [[nodiscard]] auto pyramid(const std::string& map, Average average) -> std::expected<Pyramid, std::string>
    {
        const std::string file  = ":/qt/qml/VklCube/textures/dark_rock_02_" + map + "_1k.jpg";
        const QImage      image = QImage{ QString::fromStdString(file) }.convertToFormat(QImage::Format_RGBA8888);
        if (image.isNull()) return std::unexpected{ "can't decode " + file };

        Pyramid  levels;
        Picture& whole = levels.emplace_back(Picture{ .width  = static_cast<std::uint32_t>(image.width()),
                                                      .height = static_cast<std::uint32_t>(image.height()),
                                                      .texels = {} });
        whole.texels.resize(std::size_t{ whole.width } * whole.height);
        // Four bytes a pixel: QImage leaves no gap between rows
        std::ranges::copy(std::as_bytes(std::span{ image.constBits(), static_cast<std::size_t>(image.sizeInBytes()) }),
                          std::as_writable_bytes(std::span{ whole.texels }).begin());
        while (levels.back().width > 1 || levels.back().height > 1)
        {
            Picture next = halved(levels.back(), average);   // before it moves in: growing the vector would move its source
            levels.push_back(std::move(next));
        }
        return levels;
    }
}

auto Pictures::load() -> std::expected<Pictures, std::string>
{
    auto color = pyramid("diff", &mean_light);
    if (!color) return std::unexpected{ std::move(color.error()) };
    auto normal = pyramid("nor_gl", &mean);
    if (!normal) return std::unexpected{ std::move(normal.error()) };
    auto arm = pyramid("arm", &mean);
    if (!arm) return std::unexpected{ std::move(arm.error()) };
    return Pictures{ .color = std::move(*color), .normal = std::move(*normal), .arm = std::move(*arm) };
}
