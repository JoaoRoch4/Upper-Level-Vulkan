// The hello triangle, the vkl way: an SDL3 window, vkl::Presenter for the swapchain,
// shaders compiled from GLSL at start-up by vkc, a vkpipe graphics pipeline whose
// layout comes from the shaders, and hot reload: edit triangle.vert.glsl or
// triangle.frag.glsl while it runs and the next frame uses the new code.
//
//   vkl_triangle                interactive (close the window to quit)
//   vkl_triangle --frames 120   draws 120 frames and exits; 2 if validation complained
#include <vkpipe/vkpipe.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/loader.hpp>
#include <vkl/log.hpp>
#include <vkl/presenter.hpp>
#include <vkl/vk_meta.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <bit>
#include <charconv>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace
{
    // Set by CMake: the sources stay in the repo (edit them there), the .spv go to the build folder
    constexpr std::string_view shader_dir = VKL_TRIANGLE_SOURCES;
    constexpr std::string_view spv_dir    = VKL_TRIANGLE_SPV;

    /** What the vertex shader's push constant block holds, in the same order. */
    struct Push
    {
        float angle;
        float aspect;
    };

    auto pixel_extent(SDL_Window* window) -> vk::Extent2D
    {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);   // pixels, not points: HiDPI screens differ
        return vk::Extent2D{ static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h) };
    }

    auto parse_frames(std::span<char* const> args) -> std::optional<std::uint64_t>
    {
        for (std::size_t i = 0; i + 1 < args.size(); ++i)
            if (std::string_view{ args[i] } == "--frames")
            {
                std::uint64_t n = 0;
                const std::string_view text{ args[i + 1] };
                if (std::from_chars(text.data(), text.data() + text.size(), n).ec == std::errc{}) return n;
            }
        return std::nullopt;
    }

    auto run(std::optional<std::uint64_t> max_frames) -> int
    {
        // ── 1. Vulkan through SDL's loader, a device that can present ──
        if (!SDL_Vulkan_LoadLibrary(nullptr)) return vkl::println(stderr, "libvulkan: {}", SDL_GetError()), 1;
        if (!vkl::loader::init(std::bit_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr()))) return 1;
        Uint32             ext_count = 0;
        const char* const* exts      = SDL_Vulkan_GetInstanceExtensions(&ext_count);   // the platform's surface extensions
        if (auto r = vkl::global::init(vkl::GpuFactory{}.app_name("vkl triangle").presentation({ exts, ext_count })); !r)
            return vkl::println(stderr, "gpu: {}", vke::to_string(r.error())), 1;

        // ── 2. window + presenter (surface, swapchain, frames in flight, resize) ──
        const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window{
            SDL_CreateWindow("vkl triangle", 800, 600, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY), &SDL_DestroyWindow
        };
        if (!window) return vkl::println(stderr, "window: {}", SDL_GetError()), 1;
        VkSurfaceKHR surface{};
        if (!SDL_Vulkan_CreateSurface(window.get(), vkl::c(vkl::global::gpu->instance()), nullptr, &surface)) return 1;

        int code = 0;
        {   // everything Vulkan lives in this scope: gone before the device (shutdown) and the window
            auto presenter = vkl::Presenter::create(vkl::global::gpu, { .surface = vk::SurfaceKHR{ surface }, .extent = pixel_extent(window.get()) });
            if (!presenter) return vkl::println(stderr, "presenter: {}", vk::to_string(presenter.error())), 1;

            // ── 3. shaders (compiled now, only if changed) and the pipeline, its layout read from them ──
            const vkc::BuildDesc build{ .output = std::filesystem::path{ spv_dir } };
            auto vs = vkshd::shader<vkc::Stage::vertex>::compile(std::filesystem::path{ shader_dir } / "triangle.vert.glsl", build);
            auto fs = vkshd::shader<vkc::Stage::fragment>::compile(std::filesystem::path{ shader_dir } / "triangle.frag.glsl", build);
            if (!vs || !fs) return vkl::println(stderr, "{}", (!vs ? vs.error() : fs.error()).report()), 1;
            auto cache = vkpipe::Cache::open();   // vkl-pipelines.cache next to the executable
            auto pipe  = vkpipe::pipeline<vkpipe::kind::graphics>::create({ .vertex = *vs, .fragment = *fs,
                                                                            .colors = { (*presenter)->format() },   // the swapchain's format
                                                                            .cache  = cache ? *cache : vkl::ref_ptr<vkpipe::Cache>{},
                                                                            .name   = "triangle" });
            if (!pipe) return vkl::println(stderr, "{}", pipe.error().report()), 1;

            // ── 4. the loop ──
            std::uint64_t frame   = 0;
            bool          running = true;
            while (running && (!max_frames || frame < *max_frames))
            {
                for (SDL_Event e; SDL_PollEvent(&e);)
                    if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;

                // Edited shaders swap in here; a compile error is printed and the old code keeps drawing
                for (const vkc::Error& error : vkpipe::reload_all().errors) vkl::println(stderr, "{}", error.report());

                auto next = (*presenter)->begin(pixel_extent(window.get()));   // nothing while minimized or rebuilding
                if (!next) continue;
                vkl::Frame&        f      = *next;
                const vk::Extent2D extent = f.extent();

                f.cmd().use(f.target(), vke::Use::ColorTarget);   // barrier from "just acquired" to "render into"
                {
                    const auto pass = f.cmd().render(f.render_target(vk::AttachmentLoadOp::eClear, vk::ClearColorValue{ 0.07F, 0.07F, 0.09F, 1.0F }));
                    const Push push{ .angle  = static_cast<float>(frame) * 0.01F,
                                     .aspect = static_cast<float>(extent.width) / static_cast<float>(std::max(extent.height, 1U)) };
                    if (auto drawn = vkpipe::use(f.cmd(), **pipe).push(push).viewport(extent).draw(3); !drawn)
                    {
                        vkl::println(stderr, "{}", drawn.error().report());
                        running = false;
                    }
                }   // endRendering
                (*presenter)->present(std::move(f));   // barrier to present + submit + present
                ++frame;
            }
            static_cast<void>(vkl::global::gpu->wait_idle());   // takes the queue lock: frames in flight finish
            if (vkl::debug::stats().errors != 0) code = 2;   // the autopilot run fails on any validation error
            vkl::println("{} frames, {} validation errors", frame, vkl::debug::stats().errors);
        }   // pipeline, shaders, cache (saved here), then swapchain and surface
        vkl::global::shutdown();
        return code;
    }
}

auto main(int argc, char** argv) -> int
{
    if (!SDL_Init(SDL_INIT_VIDEO)) return vkl::println(stderr, "SDL: {}", SDL_GetError()), 1;
    const int code = run(parse_frames({ argv, static_cast<std::size_t>(argc) }));
    SDL_Vulkan_UnloadLibrary();
    SDL_Quit();
    return code;
}
