#pragma once
#include <owl/async/registry.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

namespace vkl::detail
{
    /** A string literal as a template argument: its text is part of the type. */
    template <std::size_t N>
    struct Literal
    {
        std::array<char, N> text{};
        consteval Literal(const char (&literal)[N]) { std::ranges::copy(literal, text.begin()); }   // implicit: JobLabel<"job ">
        [[nodiscard]] constexpr auto view() const noexcept -> std::string_view { return { text.data(), N - 1U }; }
    };

    /**
     * "recording job 12" for the registry, written on every job of a GPU thread:
     * the words are template arguments and the buffer's size is worked out by the
     * compiler, so naming a job is one std::to_chars and no heap.
     */
    template <Literal Before, Literal After = "">
    class JobLabel
    {
    public:
        static constexpr std::size_t digits   = std::numeric_limits<std::uint64_t>::digits10 + 1;
        static constexpr std::size_t capacity = Before.view().size() + digits + After.view().size();
        static_assert(capacity <= owl::async::detail::Work::kNameSize, "the registry would cut this label");

        constexpr explicit JobLabel(std::uint64_t job) noexcept
        {
            char* const begin = std::ranges::copy(Before.view(), text_.data()).out;
            char* const end   = std::to_chars(begin, begin + digits, job).ptr;   // always fits: digits is the longest uint64
            size_ = static_cast<std::size_t>(std::ranges::copy(After.view(), end).out - text_.data());
        }

        [[nodiscard]] constexpr operator std::string_view() const noexcept { return { text_.data(), size_ }; }

    private:
        std::array<char, capacity> text_{};
        std::size_t                size_ = 0;
    };
    static_assert(std::string_view{ JobLabel<"job ", " on the GPU">{ 12 } } == "job 12 on the GPU");
    static_assert(std::string_view{ JobLabel<"job ">{ 0 } } == "job 0");
    static_assert(std::string_view{ JobLabel<"job ", "!">{ std::numeric_limits<std::uint64_t>::max() } } == "job 18446744073709551615!");
}
