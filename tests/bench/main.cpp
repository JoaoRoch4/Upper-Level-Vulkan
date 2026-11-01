#include <vkl/barrier.hpp>
#include <vkl/command_pool.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/loader.hpp>
#include <vkl/swapchain.hpp>
#include "test_screen.hpp"
#include <vkl/texture_factory.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include <bit>
#include <charconv>
#include <cmath>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <print>
#include <type_traits>

namespace
{
    using vkl::Layout;

    constexpr std::uint32_t frames_in_flight = 2;

    using SdlWindow = std::unique_ptr<SDL_Window, decltype([](SDL_Window* w) { SDL_DestroyWindow(w); })>;

    /** Owns a surface created by SDL; destroyed through volk's vkDestroySurfaceKHR. */
    struct SurfaceDeleter
    {
        VkInstance instance;
        void operator()(VkSurfaceKHR s) const noexcept { vkDestroySurfaceKHR(instance, s, nullptr); }
    };
    // Non-dispatchable handles are opaque pointers on 64-bit, so unique_ptr can own one
    using UniqueSurface = std::unique_ptr<std::remove_pointer_t<VkSurfaceKHR>, SurfaceDeleter>;

    [[noreturn]] void fatal(std::string_view what, vk::Result r)
    {
        std::println(stderr, "fatal: {} ({})", what, vk::to_string(r));
        std::abort();
    }

    /** Test-harness only: unwraps or aborts. Works for expected<void> too. */
    template <typename T>
    auto must(std::expected<T, vk::Result> e, std::string_view what) -> T
    {
        if (!e) fatal(what, e.error());
        if constexpr (!std::is_void_v<T>) return std::move(*e);   // discarded branch when T is void
    }

    /** One sRGB-encoded channel to linear (IEC 61966-2-1). */
    auto srgb_to_linear(float v) -> float
    {
        return v <= 0.04045F ? v / 12.92F : std::pow((v + 0.055F) / 1.055F, 2.4F);
    }

    /**
     * ImGui's palette is sRGB-encoded, written for UNORM targets. On an sRGB
     * swapchain the GPU encodes again and every color looks washed out.
     * Decoding the style once makes the second encode land on the intended color.
     * Alpha is coverage, not color: it stays as is.
     */
    void linearize(ImGuiStyle& style)
    {
        for (ImVec4& color : style.Colors)   // ImGui's own fixed array; range-for, no indexing
        {
            color.x = srgb_to_linear(color.x);
            color.y = srgb_to_linear(color.y);
            color.z = srgb_to_linear(color.z);
        }
    }

    /** Physical pixels: already includes the HiDPI scale. */
    auto pixel_extent(SDL_Window* window) -> vk::Extent2D
    {
        int w{ 0 };
        int h{ 0 };
        SDL_GetWindowSizeInPixels(window, &w, &h);
        return { static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h) };
    }

    auto run(std::optional<std::uint64_t> max_frames) -> int
    {
        const SdlWindow window{ SDL_CreateWindow("vkl test", 1280, 720,
                                                 SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY) };
        if (!window)
        {
            std::println(stderr, "SDL window: {}", SDL_GetError());
            return 1;
        }

        // SDL already loaded libvulkan for the window: volk reuses that same loader
        if (!vkl::loader::init(std::bit_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr()))) return 1;

        Uint32 ext_count{ 0 };
        const char* const* exts = SDL_Vulkan_GetInstanceExtensions(&ext_count);   // surface extensions for this platform

        if (auto r = vkl::global::init(vkl::GpuFactory{}
                                           .app_name("vkl test")
                                           .presentation({ exts, static_cast<std::size_t>(ext_count) }));
            !r)
        {
            std::println(stderr, "fatal: {}", vke::to_string(r.error()));
            return 1;
        }

        const auto ctx         = vkl::global::gpu;   // local copy: outlives the surface below
        const VkInstance vk_instance = vkl::c(ctx->instance());

        VkSurfaceKHR raw_surface{};
        if (!SDL_Vulkan_CreateSurface(window.get(), vk_instance, nullptr, &raw_surface)) return 1;
        const UniqueSurface surface{ raw_surface, SurfaceDeleter{ vk_instance } };

        const auto swap = must(vkl::Swapchain::create(ctx, {
                                   .surface = vk::SurfaceKHR{ surface.get() },
                                   .extent  = pixel_extent(window.get()),
                                   .mode    = vke::PresentMode::Mailbox,
                               }), "swapchain");

        const auto      pool  = must(vkl::CommandPool::create(ctx, vke::PoolUsage::PerFrame), "frame pool");
        auto            ring  = must(vkl::FrameRing::create(pool, frames_in_flight), "frame ring");
        const vk::Queue queue = ring.queue().handle();   // raw handle for ImGui: lock around its submits

        // ── ImGui ──
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui_ImplSDL3_InitForVulkan(window.get());

        // Must outlive ImGui_ImplVulkan_Init: the rendering info below points at it
        const vk::Format color_format = swap->format();
        ImGui_ImplVulkan_InitInfo info{};
        info.ApiVersion          = std::to_underlying(ctx->api());
        info.Instance            = vk_instance;
        info.PhysicalDevice      = vkl::c(ctx->gpu());
        info.Device              = vkl::c(ctx->device());
        info.QueueFamily         = ctx->queue_family();
        info.Queue               = vkl::c(queue);
        // The backend owns the pool; +64 sets for the bench's textures
        info.DescriptorPoolSize  = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE + 64U;
        info.MinImageCount       = 2;
        info.ImageCount          = swap->image_count();
        info.UseDynamicRendering = true;
        info.PipelineInfoMain.MSAASamples = vkl::c<VkSampleCountFlagBits>(vk::SampleCountFlagBits::e1);
        // Vulkan-Hpp fills sType by itself; c() hands ImGui the C layout (copied into info)
        const auto rendering = vk::PipelineRenderingCreateInfo{}.setColorAttachmentFormats(color_format);
        info.PipelineInfoMain.PipelineRenderingCreateInfo = vkl::c(rendering);
        ImGui_ImplVulkan_Init(&info);
        if (vkl::is_srgb(swap->format())) linearize(ImGui::GetStyle());

        std::uint64_t frame{ 0 };   // outside the scope: reported after shutdown

        // Inner scope: the bench owns ImGui descriptor sets, so it must die
        // before ImGui_ImplVulkan_Shutdown
        {
            vkl::TestScreen screen{ ctx, vkl::global::alloc,
                                    must(vkl::TextureFactory::create(vkl::global::alloc), "texture factory") };

            bool running{ true };
            bool resize{ false };

            while (running && (!max_frames || frame < *max_frames))
            {
                for (SDL_Event e; SDL_PollEvent(&e);)
                {
                    ImGui_ImplSDL3_ProcessEvent(&e);
                    if (e.type == SDL_EVENT_QUIT) running = false;
                    if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) resize = true;
                }
                if ((SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED) != 0U)
                {
                    SDL_Delay(16);
                    continue;
                }
                if (const auto mode = screen.take_mode_change())   // radio button: VSync on/off
                {
                    resize = !swap->recreate(pixel_extent(window.get()), *mode).has_value();
                }
                if (resize)
                {
                    resize = !swap->recreate(pixel_extent(window.get())).has_value();
                    if (resize) continue;   // still invalid (e.g. 0x0), try next iteration
                }

                // wait -> acquire -> begin, in the only order the type allows
                auto next = vkl::Frame::begin(ring, *swap);
                if (!next)
                {
                    resize = true;   // out of date: recreate, then try again
                    continue;
                }
                vkl::Frame& f = *next;

                if (max_frames) screen.autopilot(frame);   // unattended run: scripted clicks

                ImGui_ImplVulkan_NewFrame();
                ImGui_ImplSDL3_NewFrame();
                ImGui::NewFrame();
                screen.ui(*swap);
                ImGui::Render();

                // Background (clear or blit_fit), then ImGui on top of it.
                // use() derives the barrier from whatever happened before:
                // Acquired -> ColorTarget, or BlitDst -> ColorTarget
                const vk::AttachmentLoadOp load = screen.record(f);
                f.target().use(f.cmd(), vke::Use::ColorTarget);

                const auto color = vk::RenderingAttachmentInfo{}
                                       .setImageView(f.view())
                                       .setImageLayout(Layout::eColor)
                                       .setLoadOp(load)
                                       .setStoreOp(vk::AttachmentStoreOp::eStore)
                                       .setClearValue(vk::ClearColorValue{ 0.07F, 0.07F, 0.07F, 1.0F });
                f.cmd().beginRendering(vk::RenderingInfo{}
                                           .setRenderArea({ { 0, 0 }, f.extent() })
                                           .setLayerCount(1)
                                           .setColorAttachments(color));
                {
                    // The backend may upload textures here with its own vkQueueSubmit on
                    // the raw queue: the worker thread submits too, so take the queue lock
                    const auto lock = ctx->queue().lock();
                    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), vkl::c(f.cmd()));
                }
                f.cmd().endRendering();

                // Barrier to Present + submit + present; the frame is used up
                if (std::move(f).present() != vke::SwapStatus::Ok) resize = true;
                ++frame;
            }

            // ── shutdown, in order ──
            // 1. idle GPU + run deferred actions: they call ImGui_ImplVulkan_RemoveTexture,
            //    so they must run while the ImGui backend still exists
            ctx->deletion().flush_all();
            if (ctx->wait_idle() != vk::Result::eSuccess) std::println(stderr, "waitIdle failed");
        }   // 2. the bench frees the sets still on screen

        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        vkl::global::shutdown();

        // Unattended runs report through the exit code: any validation error fails
        if constexpr (vkl::build::debug)
        {
            const auto stats = vkl::debug::stats();
            if (max_frames) std::println("{} frames | validation: {} errors, {} warnings", frame, stats.errors,
                                         stats.warnings);
            if (max_frames && stats.errors > 0U) return 2;
        }
        return 0;
    }   // locals die in reverse: ring, pool, swapchain, surface, ctx (last reference)

    /** "--frames N": run N frames with the autopilot, then exit. Absent = interactive. */
    auto parse_frames(std::span<char* const> args) -> std::optional<std::uint64_t>
    {
        for (std::size_t i = 0; i + 1 < args.size(); ++i)
        {
            if (std::string_view{ args[i] } != "--frames") continue;
            const std::string_view value{ args[i + 1] };
            std::uint64_t          n{ 0 };
            // from_chars: no exceptions, no locale; the whole token must be a number.
            // to_address turns the end iterator into the pointer from_chars wants
            const char* const last = std::to_address(value.end());
            const auto [stop, ec]  = std::from_chars(value.data(), last, n);
            if (ec == std::errc{} && stop == last) return n;
        }
        return std::nullopt;
    }
}

auto main(int argc, char** argv) -> int
{
    // argv as a span: indexed access instead of walking the pointer
    const auto max_frames = parse_frames(std::span<char* const>{ argv, static_cast<std::size_t>(argc) });

    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::println(stderr, "SDL: {}", SDL_GetError());
        return 1;
    }
    const int code = run(max_frames);   // all Vulkan objects are gone before SDL_Quit
    SDL_Quit();
    return code;
}
