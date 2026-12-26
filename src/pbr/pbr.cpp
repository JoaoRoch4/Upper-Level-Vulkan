#include <pbr/pbr.hpp>
#include <algorithm>
#include <cmath>
#include <format>

namespace pbr
{
    namespace
    {
        auto dot(const Vec3& a, const Vec3& b) -> float { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
        auto cross(const Vec3& a, const Vec3& b) -> Vec3
        {
            return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
        }
        auto normalized(const Vec3& a) -> Vec3
        {
            const float length = std::sqrt(dot(a, a));
            return { a[0] / length, a[1] / length, a[2] / length };
        }
    }

    auto sun_view(const Vec3& to_sun, float reach, float far) -> Mat4
    {
        // The lamp looks down its own way at the middle; which way is up is all the same, but it can't be that one
        const Vec3 out   = normalized(to_sun);
        const Vec3 right = normalized(cross(std::abs(out[1]) < 0.99F ? Vec3{ 0.0F, 1.0F, 0.0F } : Vec3{ 1.0F, 0.0F, 0.0F }, out));
        const Vec3 up    = cross(out, right);
        const float across = 1.0F / reach, deep = 1.0F / (far + reach);
        // Depth 0 at far towards the lamp, 1 at reach behind the middle
        return { right[0] * across, up[0] * across, -out[0] * deep, 0.0F,   //
                 right[1] * across, up[1] * across, -out[1] * deep, 0.0F,   //
                 right[2] * across, up[2] * across, -out[2] * deep, 0.0F,   //
                 0.0F, 0.0F, far * deep, 1.0F };
    }

    auto detail::pyramid(const Picture& pixels) -> Result<std::vector<Level>>
    {
        if (pixels.width == 0 || pixels.height == 0 || pixels.bytes.size() != std::size_t{ pixels.width } * pixels.height * 4)
            return std::unexpected{ Error{ std::format("{} bytes aren't {}x{} pixels of RGBA8", pixels.bytes.size(), pixels.width, pixels.height) } };
        std::vector<Level> levels{ { .width = pixels.width, .height = pixels.height, .bytes = { pixels.bytes.begin(), pixels.bytes.end() } } };
        while (levels.back().width > 1 || levels.back().height > 1)
        {
            const Level& from = levels.back();
            Level        to{ .width = std::max(from.width / 2, 1U), .height = std::max(from.height / 2, 1U), .bytes = {} };
            const auto   at = [&from](std::uint32_t x, std::uint32_t y, std::size_t channel) {
                // An odd side has no last neighbor: the border goes on
                const std::size_t texel = std::size_t{ std::min(y, from.height - 1) } * from.width + std::min(x, from.width - 1);
                return std::to_integer<std::uint32_t>(from.bytes[texel * 4 + channel]);
            };
            for (std::uint32_t y = 0; y < to.height; ++y)
                for (std::uint32_t x = 0; x < to.width; ++x)
                    for (std::size_t channel = 0; channel < 4; ++channel)
                    {
                        const std::uint32_t sum = at(2 * x, 2 * y, channel) + at(2 * x + 1, 2 * y, channel) + at(2 * x, 2 * y + 1, channel)
                                                + at(2 * x + 1, 2 * y + 1, channel);
                        to.bytes.push_back(static_cast<std::byte>((sum + 2) / 4));
                    }
            levels.push_back(std::move(to));   // made before it moves in: growing the vector moves 'from'
        }
        return levels;
    }
}
