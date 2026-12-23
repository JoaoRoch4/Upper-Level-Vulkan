#pragma once
// The program both cubes are: an SDL3 window on Wayland, its events and its
// clock. Who draws in it is the Painter, one for GLES and one for Vulkan.
//
// The user, 2026-12-23: "usando apenas o SDL3. No Wayland."

#include "judge.hpp"
#include "scene.hpp"

#include <owl/sdl/app.h>
#include <owl/sdl/event.h>
#include <owl/sdl/window.h>
#include <vkl/log.hpp>

#include <charconv>
#include <chrono>
#include <concepts>
#include <cstdlib>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

/** Nothing, or what went wrong, ready to print. */
using Outcome = std::expected<void, std::string>;

template <typename P>
concept Painter = requires(P painter, owl::sdl::Window& window, owl::sdl::Size size, const Pose& pose) {
    { P::api } -> std::convertible_to<std::string_view>;
    { P::graphics } -> std::convertible_to<owl::sdl::Graphics>;
    { P::start(window) } -> std::same_as<std::expected<std::unique_ptr<P>, std::string>>;
    { painter.driver() } -> std::same_as<std::string>;
    { painter.draw(size, pose) } -> std::same_as<Outcome>;                                         // and shows it
    { painter.capture(size, pose) } -> std::same_as<std::expected<owl::sdl::Picture, std::string>>;
    { P::complaints() } -> std::same_as<unsigned>;   // what the driver or the validation found wrong
};

inline constexpr float background = 19.0F / 255.0F;   // #131313, behind the room

struct Options
{
    bool               check{ false };   ///< Judge the picture, show some frames and leave
    std::optional<int> frames;           ///< Leave after that many
};

namespace cube
{
    inline constexpr int exit_failed        = 1;
    inline constexpr int exit_wrong_picture = 2;
    inline constexpr int exit_usage         = 64;

    [[nodiscard]] inline auto read_options(std::span<char*> words) -> std::optional<Options>
    {
        Options options;
        for (std::size_t i = 1; i < words.size(); ++i)
        {
            const std::string_view word{ words[i] };
            if (word == "--check") options.check = true;
            else if (word == "--frames" && i + 1 < words.size())
            {
                const std::string_view count{ words[++i] };
                int                    frames = 0;
                const auto [end, error]       = std::from_chars(count.data(), count.data() + count.size(), frames);
                if (error != std::errc{} || end != count.data() + count.size() || frames < 1) return std::nullopt;
                options.frames = frames;
            }
            else return std::nullopt;
        }
        return options;
    }

    /** Takes what happened since the last frame; false when the person is done with the window. */
    [[nodiscard]] inline auto still_open(owl::sdl::App& app, bool sleeping) -> bool
    {
        using namespace owl::sdl;
        bool       open = true;
        const auto take = On{
            [&](const Quit&) { open = false; },
            [&](const CloseRequested&) { open = false; },
            [&](const Key& key) { open = open && !(key.down && key.code == SDLK_ESCAPE); },
            [](const auto&) {},
        };
        // nobody sees the window: sleep until something happens, instead of drawing for no one
        if (sleeping)
            if (const auto event = app.wait(std::chrono::milliseconds{ 200 })) std::visit(take, *event);
        while (const auto event = app.poll()) std::visit(take, *event);
        return open;
    }

    /** The four pictures of the test. */
    template <Painter P>
    [[nodiscard]] auto shoot(P& painter, owl::sdl::Size size) -> std::expected<Shots, std::string>
    {
        Shots shots;
        for (const auto& [angle, shot] : { std::pair{ Shots::in_front_angle, &shots.in_front }, std::pair{ Shots::behind_angle, &shots.behind },
                                           std::pair{ Shots::right_angle, &shots.right }, std::pair{ Shots::left_angle, &shots.left } })
        {
            auto picture = painter.capture(size, { .angle = 0.0F, .light_angle = angle });
            if (!picture) return std::unexpected{ picture.error() };
            *shot = std::move(*picture);
        }
        return shots;
    }

    template <Painter P>
    [[nodiscard]] auto animate(owl::sdl::App& app, owl::sdl::Window& window, P& painter, const Options& options) -> Outcome
    {
        constexpr int check_frames = 60;
        const int     last         = options.frames.value_or(options.check ? check_frames : 0);   // 0: until closed
        const auto    began        = std::chrono::steady_clock::now();

        for (int frame = 0; last == 0 || frame < last; ++frame)
        {
            if (!still_open(app, last == 0 && window.unseen())) return {};
            // the test also changes the window's size halfway
            if (options.check && frame == last / 2)
                if (const auto grown = window.resize({ 640, 400 }); !grown) return std::unexpected{ grown.error().text() };

            const std::chrono::duration<double> since = std::chrono::steady_clock::now() - began;
            if (const auto drawn = painter.draw(window.pixels(), pose_at(since.count())); !drawn) return drawn;
        }
        const std::chrono::duration<double> took = std::chrono::steady_clock::now() - began;
        const auto [width, height]               = window.pixels();
        vkl::println("{} frames in {:.2f} s, the last one {}x{}", last, took.count(), width, height);
        return {};
    }

    /** The whole program; its exit code. */
    template <Painter P>
    [[nodiscard]] auto run(std::span<char*> words) -> int
    {
        const auto fail = [](std::string_view why) {
            vkl::println("{}", why);
            return exit_failed;
        };

        const std::optional<Options> options = read_options(words);
        if (!options)
        {
            vkl::println("usage: {} [--check] [--frames N]", words.empty() ? "sdl_cube" : words[0]);
            return exit_usage;
        }

        auto app = owl::sdl::App::start({ .driver = owl::sdl::Driver::kWayland, .name = "Rock cube", .id = "com.rocha.vkl.sdlcube" });
        if (!app) return fail(app.error().text() + "\n(this window is for Wayland: is WAYLAND_DISPLAY set?)");
        auto window = owl::sdl::Window::create({ .title = "Rock cube", .size = { 480, 420 }, .graphics = P::graphics });
        if (!window) return fail(window.error().text());

        {
            auto painter = P::start(*window);
            if (!painter) return fail(painter.error());
            const std::string driver = (*painter)->driver();
            vkl::println("{}, window by SDL3 on {}", driver, app->driver());
            if (!driver.contains(P::api)) return fail("that isn't " + std::string{ P::api });
            if (const auto titled = window->title("Rock cube: " + driver); !titled) return fail(titled.error().text());

            if (options->check)
            {
                const auto shots = shoot(**painter, window->pixels());
                if (!shots) return fail(shots.error());
                if (!looks_right(*shots)) return exit_wrong_picture;
            }
            if (const auto shown = animate(*app, *window, **painter, *options); !shown) return fail(shown.error());
        }

        if (const unsigned complaints = P::complaints(); complaints != 0)
        {
            vkl::println("{} errors reported by the {} driver or its validation", complaints, P::api);
            return exit_wrong_picture;
        }
        return EXIT_SUCCESS;
    }
}
