// The rock's pictures: from the program's resources to the GPU, each with its smaller copies (mipmaps).
// Without them, a cube smaller than the picture would skip texels, and the stone would sparkle as it turns.
#include "rock.hpp"

#include <QImage>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using Texel = std::array<std::uint8_t, 4>;
    using Four  = std::array<std::uint8_t, 4>;   // the same channel of four neighbors

    struct Picture
    {
        std::uint32_t      width;
        std::uint32_t      height;
        std::vector<Texel> texels;

        [[nodiscard]] auto at(std::uint32_t x, std::uint32_t y) const -> const Texel&
        {
            return texels[std::size_t{ std::min(y, height - 1) } * width + std::min(x, width - 1)];
        }
    };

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

    /** Half the size: each texel out of the four it covers. */
    template <typename Average>
    [[nodiscard]] auto halved(const Picture& from, Average average) -> Picture
    {
        Picture to{ .width = vkg::next_level(from.width), .height = vkg::next_level(from.height), .texels = {} };
        to.texels.reserve(std::size_t{ to.width } * to.height);
        for (std::uint32_t y = 0; y < to.height; ++y)
        {
            for (std::uint32_t x = 0; x < to.width; ++x)
            {
                const std::array four{ from.at(2 * x, 2 * y), from.at(2 * x + 1, 2 * y), from.at(2 * x, 2 * y + 1), from.at(2 * x + 1, 2 * y + 1) };
                Texel& texel = to.texels.emplace_back();
                for (std::size_t channel = 0; channel < texel.size(); ++channel)
                    texel[channel] = average(Four{ four[0][channel], four[1][channel], four[2][channel], four[3][channel] });
            }
        }
        return to;
    }

    template <typename Average>
    [[nodiscard]] auto texture(const std::string& map, Average average) -> vkg::Result<vkg::Texture>
    {
        const std::string file  = ":/qt/qml/VklCube/textures/dark_rock_02_" + map + "_1k.jpg";
        const QImage      image = QImage{ QString::fromStdString(file) }.convertToFormat(QImage::Format_RGBA8888);
        if (image.isNull())
            return std::unexpected{ vkg::Error{ .kind = vkg::ErrorKind::Io, .message = "can't decode the picture", .file = file } };

        std::vector<Picture> pyramid;
        Picture&             whole = pyramid.emplace_back(Picture{ .width  = static_cast<std::uint32_t>(image.width()),
                                                                   .height = static_cast<std::uint32_t>(image.height()),
                                                                   .texels = {} });
        whole.texels.resize(std::size_t{ whole.width } * whole.height);
        // Four bytes a pixel: QImage leaves no gap between rows
        std::ranges::copy(std::as_bytes(std::span{ image.constBits(), static_cast<std::size_t>(image.sizeInBytes()) }),
                          std::as_writable_bytes(std::span{ whole.texels }).begin());
        while (pyramid.back().width > 1 || pyramid.back().height > 1)
        {
            Picture next = halved(pyramid.back(), average);   // before it moves in: growing the vector would move its source
            pyramid.push_back(std::move(next));
        }

        std::vector<vkg::Level> levels;
        levels.reserve(pyramid.size());
        for (const Picture& picture : pyramid)
            levels.push_back({ .width = picture.width, .height = picture.height, .bytes = std::as_bytes(std::span{ picture.texels }) });
        return vkg::Texture::create({ .width = whole.width, .height = whole.height, .levels = levels });
    }
}

auto Rock::load() -> vkg::Result<Rock>
{
    auto color = texture("diff", &mean_light);
    if (!color) return std::unexpected{ std::move(color.error()) };
    auto normal = texture("nor_gl", &mean);
    if (!normal) return std::unexpected{ std::move(normal.error()) };
    auto arm = texture("arm", &mean);
    if (!arm) return std::unexpected{ std::move(arm.error()) };
    return Rock{ .color = std::move(*color), .normal = std::move(*normal), .arm = std::move(*arm) };
}
