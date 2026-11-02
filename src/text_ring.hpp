#pragma once
// Private to src/: the last N lines of text, in fixed storage.
#include <algorithm>
#include <array>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace vkl::detail
{
    /**
     * Keeps the last Lines lines, each cut to Width bytes, without allocating.
     *
     * Trivially destructible on purpose: a thread_local with a destructor
     * crashes at thread exit with MinGW's static libstdc++ (GCC 13: the
     * destructor runs after emutls freed the block; reproduced with a bare
     * thread_local std::deque<std::string> under wine). With no destructor
     * there is nothing to run late, and constinit means no constructor
     * either. push() never allocates, so callbacks can use it freely.
     */
    template <std::size_t Lines, std::size_t Width>
    class TextRing
    {
    public:
        /** One line made of several pieces (saves building a temporary string). */
        void push(std::initializer_list<std::string_view> parts) noexcept
        {
            Line& line = lines_[next_];
            line.size  = 0;
            for (const std::string_view part : parts)
            {
                const std::size_t room = std::min(part.size(), Width - line.size);
                std::ranges::copy(part.substr(0, room), line.text.begin() + static_cast<std::ptrdiff_t>(line.size));
                line.size += room;
            }
            next_  = (next_ + 1) % Lines;
            count_ = std::min(count_ + 1, Lines);
        }

        /** Oldest first. */
        [[nodiscard]] auto copy() const -> std::vector<std::string>
        {
            std::vector<std::string> out;
            out.reserve(count_);
            for (std::size_t i = 0; i < count_; ++i)
            {
                const Line& line = lines_[(next_ + Lines - count_ + i) % Lines];
                out.emplace_back(line.text.data(), line.size);
            }
            return out;
        }

        void clear() noexcept { count_ = 0; }

    private:
        struct Line
        {
            std::array<char, Width> text{};
            std::size_t             size{ 0 };
        };
        std::array<Line, Lines> lines_{};
        std::size_t             next_{ 0 };
        std::size_t             count_{ 0 };
    };

    static_assert(std::is_trivially_destructible_v<TextRing<2, 8>>, "see TextRing: no thread_local destructors");
}
