#pragma once
#include <vkl/vk_config.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vkl
{
    /** One way's drawing of the triangle, as pixels: or why there is none. */
    struct Drawing
    {
        std::string_view          way;       ///< "vkl", "vkg" or "glesk"
        std::string               thread;    ///< OS name of the thread that drew it
        std::vector<std::uint8_t> pixels;    ///< RGBA8, first row on top; empty after an error
        double                    ms;        ///< From the request to the pixels in hand
        std::string               error;
    };

    /**
     * The same GLSL triangle drawn by the three ways this repo has to use a GPU
     * (the user, 2026-12-22: "Testa no imgui do wayland e manda print com os
     * tres"):
     *   vkl    Vulkan, a CmdBuffer on the window's thread
     *   vkg    GLES in a context already current on the window's thread, as inside Qt
     *   glesk  GLES in a thread of its own; the pixels come back in the job's done
     *
     * Without vkc, vkg or glesk in the build, three_ways_none.cpp stands in and
     * draws nothing.
     */
    class ThreeWays
    {
    public:
        static constexpr vk::Extent2D extent{ 160, 160 };

        ThreeWays();
        ~ThreeWays();
        ThreeWays(const ThreeWays&)                    = delete;
        auto operator=(const ThreeWays&) -> ThreeWays& = delete;

        /** Asks all three for the triangle turned by 'angle' (radians). */
        void draw(float angle);
        /** The drawings that are ready, each one once; glesk's comes some frames later. */
        [[nodiscard]] auto take() -> std::vector<Drawing>;

    private:
        struct State;
        std::unique_ptr<State> state_;
    };
}
