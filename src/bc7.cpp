#include <vkl/bc7.hpp>
#include <owl/async/thread.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numeric>
#include <thread>
#include <utility>

namespace vkl::bc7
{
    namespace
    {
        using Color = std::array<float, 4>;     // RGBA, 0 to 255
        using Block = std::array<Color, 16>;    // row by row
        using Steps = std::array<std::uint32_t, 16>;

        /** How far from the first color to the second each step is, in 64ths (the format's table). */
        constexpr std::array<int, 16> weights{ 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };
        /** Turned around, each step is as far from the other end: what lets a block swap its colors. */
        static_assert([] {
            for (std::size_t i = 0; i < weights.size(); ++i)
                if (weights[i] + weights[15 - i] != 64) return false;
            return true;
        }());

        /** One end of a block's colors, as the block keeps it: 7 bits a channel, and the last bit of all four. */
        struct End
        {
            std::array<std::uint32_t, 4> high{};
            std::uint32_t                low{ 0 };

            [[nodiscard]] constexpr auto channel(std::size_t c) const noexcept -> int { return static_cast<int>((high[c] << 1U) | low); }
        };

        /** The End nearest to color. An opaque block's keep an alpha of 255, whatever it costs the colors. */
        auto nearest(const Color& color, bool opaque) noexcept -> End
        {
            const auto with = [&](std::uint32_t low) {
                End   end{ .low = low };
                float off{ 0.0F };
                for (std::size_t c = 0; c < 4; ++c)
                {
                    const float code = std::clamp((color[c] - static_cast<float>(low)) * 0.5F + 0.5F, 0.0F, 127.0F);
                    end.high[c]      = static_cast<std::uint32_t>(code);
                    const float by   = static_cast<float>(end.channel(c)) - color[c];
                    off += by * by;
                }
                return std::pair{ end, off };
            };
            const auto odd = with(1);
            if (opaque) return odd.first;
            const auto even = with(0);
            return even.second < odd.second ? even.first : odd.first;
        }

        struct Fit
        {
            std::array<End, 2> ends;
            Steps              steps{};
            float              off{ 0.0F };   ///< The squares of what is wrong, added up
        };

        /** Each pixel's best step between two colors. */
        auto fit(const Block& block, const std::array<End, 2>& ends) noexcept -> Fit
        {
            Fit   made{ .ends = ends };
            Color from{};
            Color way{};
            float length{ 0.0F };
            for (std::size_t c = 0; c < 4; ++c)
            {
                from[c] = static_cast<float>(ends[0].channel(c));
                way[c]  = static_cast<float>(ends[1].channel(c)) - from[c];
                length += way[c] * way[c];
            }
            const float scale = length > 0.0F ? 15.0F / length : 0.0F;
            for (std::size_t i = 0; i < block.size(); ++i)
            {
                float along{ 0.0F };
                for (std::size_t c = 0; c < 4; ++c) along += (block[i][c] - from[c]) * way[c];
                const auto step = static_cast<std::uint32_t>(std::clamp(along * scale + 0.5F, 0.0F, 15.0F));
                made.steps[i]   = step;
                const float weight = static_cast<float>(weights[step]) / 64.0F;
                for (std::size_t c = 0; c < 4; ++c)
                {
                    const float by = from[c] + way[c] * weight - block[i][c];
                    made.off += by * by;
                }
            }
            return made;
        }

        /** The two colors that suit the steps best (least squares); the ones there if every step is the same. */
        auto refined(const Block& block, const Fit& before, bool opaque) noexcept -> std::array<End, 2>
        {
            float aa{ 0.0F }, ab{ 0.0F }, bb{ 0.0F };
            Color a{}, b{};
            for (std::size_t i = 0; i < block.size(); ++i)
            {
                const float second = static_cast<float>(weights[before.steps[i]]) / 64.0F;
                const float first  = 1.0F - second;
                aa += first * first;
                ab += first * second;
                bb += second * second;
                for (std::size_t c = 0; c < 4; ++c)
                {
                    a[c] += first * block[i][c];
                    b[c] += second * block[i][c];
                }
            }
            const float whole = aa * bb - ab * ab;
            if (whole < 1e-4F) return before.ends;
            Color one{}, other{};
            for (std::size_t c = 0; c < 4; ++c)
            {
                one[c]   = std::clamp((a[c] * bb - b[c] * ab) / whole, 0.0F, 255.0F);
                other[c] = std::clamp((b[c] * aa - a[c] * ab) / whole, 0.0F, 255.0F);
            }
            return { nearest(one, opaque), nearest(other, opaque) };
        }

        /** The ends of the line the pixels lie along: through their mean, the way they differ most. */
        auto line_of(const Block& block, bool opaque) noexcept -> std::array<End, 2>
        {
            Color mean{};
            for (const Color& pixel : block)
                for (std::size_t c = 0; c < 4; ++c) mean[c] += pixel[c] / 16.0F;
            std::array<Color, 4> spread{};   // the covariance
            for (const Color& pixel : block)
                for (std::size_t r = 0; r < 4; ++r)
                    for (std::size_t c = 0; c < 4; ++c) spread[r][c] += (pixel[r] - mean[r]) * (pixel[c] - mean[c]);
            // The channel that varies most is a start that can't be square to the answer
            std::size_t most{ 0 };
            for (std::size_t c = 1; c < 4; ++c)
                if (spread[c][c] > spread[most][most]) most = c;
            Color way = spread[most];
            for (int round = 0; round < 4; ++round)
            {
                Color next{};
                for (std::size_t r = 0; r < 4; ++r) next[r] = std::inner_product(way.begin(), way.end(), spread[r].begin(), 0.0F);
                const float length = std::sqrt(std::inner_product(next.begin(), next.end(), next.begin(), 0.0F));
                if (length <= 0.0F) break;
                for (std::size_t c = 0; c < 4; ++c) way[c] = next[c] / length;
            }
            const float length = std::inner_product(way.begin(), way.end(), way.begin(), 0.0F);
            float       low{ 0.0F }, high{ 0.0F };
            if (length > 0.0F)
                for (const Color& pixel : block)
                {
                    float along{ 0.0F };
                    for (std::size_t c = 0; c < 4; ++c) along += (pixel[c] - mean[c]) * way[c];
                    low  = std::min(low, along / length);
                    high = std::max(high, along / length);
                }
            Color one{}, other{};
            for (std::size_t c = 0; c < 4; ++c)
            {
                one[c]   = std::clamp(mean[c] + way[c] * low, 0.0F, 255.0F);
                other[c] = std::clamp(mean[c] + way[c] * high, 0.0F, 255.0F);
            }
            return { nearest(one, opaque), nearest(other, opaque) };
        }

        /** Bits put one after the other, the lowest first, as the format reads them. */
        class Bits
        {
        public:
            constexpr void put(std::uint32_t value, std::size_t count) noexcept
            {
                for (std::size_t i = 0; i < count; ++i, ++at_)
                    bytes_[at_ / 8] |= static_cast<std::byte>(((value >> i) & 1U) << (at_ % 8));
            }
            [[nodiscard]] constexpr auto bytes() const noexcept -> const std::array<std::byte, block_bytes>& { return bytes_; }
            [[nodiscard]] constexpr auto count() const noexcept -> std::size_t { return at_; }

        private:
            std::array<std::byte, block_bytes> bytes_{};
            std::size_t                        at_{ 0 };
        };

        auto written(Fit fit) noexcept -> std::array<std::byte, block_bytes>
        {
            // The first pixel's step has three bits: its highest is always 0, or the colors swap
            if (fit.steps[0] > 7U)
            {
                std::swap(fit.ends[0], fit.ends[1]);
                for (std::uint32_t& step : fit.steps) step = 15U - step;
            }
            Bits bits;
            bits.put(1U << 6U, 7);   // mode 6
            for (std::size_t c = 0; c < 4; ++c)
                for (const End& end : fit.ends) bits.put(end.high[c], 7);
            for (const End& end : fit.ends) bits.put(end.low, 1);
            for (std::size_t i = 0; i < fit.steps.size(); ++i) bits.put(fit.steps[i], i == 0 ? 3 : 4);
            return bits.bytes();
        }

        auto encoded(const Block& block) noexcept -> std::array<std::byte, block_bytes>
        {
            const bool opaque = std::ranges::all_of(block, [](const Color& pixel) { return pixel[3] >= 255.0F; });
            Fit        best   = fit(block, line_of(block, opaque));
            for (int round = 0; round < 2 && best.off > 0.0F; ++round)
            {
                const Fit again = fit(block, refined(block, best, opaque));
                if (again.off >= best.off) break;
                best = again;
            }
            return written(best);
        }

        /** The rows of blocks from first to last - 1. */
        void encode_rows(std::span<const std::byte> pixels, vk::Extent2D extent, std::uint32_t first, std::uint32_t last, std::span<std::byte> out)
        {
            const std::uint32_t across = (extent.width + 3U) / 4U;
            for (std::uint32_t row = first; row < last; ++row)
                for (std::uint32_t column = 0; column < across; ++column)
                {
                    Block block;
                    for (std::uint32_t i = 0; i < 16U; ++i)
                    {
                        // Past the edge, the pixel on it
                        const std::size_t x  = std::min(column * 4U + i % 4U, extent.width - 1U);
                        const std::size_t y  = std::min(row * 4U + i / 4U, extent.height - 1U);
                        const auto        at = pixels.subspan((y * extent.width + x) * 4U, 4);
                        for (std::size_t c = 0; c < 4; ++c) block[i][c] = static_cast<float>(std::to_integer<int>(at[c]));
                    }
                    std::ranges::copy(encoded(block), out.subspan((std::size_t{ row } * across + column) * block_bytes).begin());
                }
        }
    }

    auto encode(std::span<const std::byte> pixels, vk::Extent2D extent) -> std::vector<std::byte>
    {
        if (extent.width == 0U || extent.height == 0U || pixels.size() != std::size_t{ extent.width } * extent.height * 4U) return {};
        std::vector<std::byte> out(size_of(extent));
        const std::uint32_t    down = (extent.height + 3U) / 4U;
        // A thread takes a while to start: 256 rows of pixels each, at least
        const std::uint32_t shares = std::clamp(std::min(std::thread::hardware_concurrency(), down / 64U), 1U, 8U);
        const auto          share  = [&](std::uint32_t i) { encode_rows(pixels, extent, down * i / shares, down * (i + 1U) / shares, out); };
        {
            std::vector<owl::async::thread<std::jthread>> others;
            others.reserve(shares - 1U);
            for (std::uint32_t i = 1; i < shares; ++i)
                others.push_back(owl::async::thread<std::jthread>::create("bc7", [&share, i] { share(i); }));
            share(0);
        }   // each is waited for here
        return out;
    }
}
