// SDL3 + ImGui bench: N windows (default 2) in one process, one GPU device.
//
// Each window owns what can't be shared: SDL window, surface, swapchain,
// command pool + frame ring, ImGui context and its TestScreen. Shared by all:
// the GpuContext (device, queue with its lock, deletion queue) and the VMA allocator.
//
//   GpuContext ──┬── window 1: surface → swapchain, pool → ring, ImGuiContext → TestScreen
//                └── window 2: surface → swapchain, pool → ring, ImGuiContext → TestScreen
//
// Windows render one after the other on the main thread (begin -> present,
// then the next): that's what lets their rings share the deletion queue's clock.
#include "test_screen.hpp"
#include <vkl/barrier.hpp>
#include <vkl/command_pool.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/loader.hpp>
#include <vkl/swapchain.hpp>
#include <vkl/texture_factory.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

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

    [[noreturn]] void fatal(std::string_view what, std::string_view why)
    {
        std::println(stderr, "fatal: {} ({})", what, why);
        std::abort();
    }

    /** Test-harness only: unwraps or aborts. Works for expected<void> too. */
    template <typename T>
    auto must(std::expected<T, vk::Result> e, std::string_view what) -> T
    {
        if (!e) fatal(what, vk::to_string(e.error()));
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

    /** The SDL window an event belongs to; 0 for events without one (quit, devices...). */
    auto window_of(const SDL_Event& e) -> SDL_WindowID
    {
        SDL_Window* const window = SDL_GetWindowFromEvent(&e);
        return window != nullptr ? SDL_GetWindowID(window) : 0;
    }

    /**
     * Makes 'context' current for one scope and puts the previous one back.
     * ImGui keeps a single global "current context", and every ImGui and
     * backend call works on it: with two windows, each call must be aimed.
     */
    class ContextScope
    {
    public:
        explicit ContextScope(ImGuiContext* context) noexcept : previous_{ ImGui::GetCurrentContext() }
        {
            ImGui::SetCurrentContext(context);
        }
        ~ContextScope() { ImGui::SetCurrentContext(previous_); }

        ContextScope(const ContextScope&) = delete;
        auto operator=(const ContextScope&) -> ContextScope& = delete;

    private:
        ImGuiContext* previous_;
    };

    /** One OS window with everything it needs to draw ImGui on the shared device. */
    class BenchWindow
    {
    public:
        BenchWindow(const vkl::ref_ptr<vkl::GpuContext>& ctx, std::string title);
        ~BenchWindow();

        BenchWindow(const BenchWindow&) = delete;   // ImGui and SDL hold pointers into it
        auto operator=(const BenchWindow&) -> BenchWindow& = delete;

        void process(const SDL_Event& e);
        [[nodiscard]] auto frame(std::optional<std::uint64_t> autopilot) -> bool;
        [[nodiscard]] auto closed() const noexcept -> bool { return closed_; }

    private:
        // Declaration order is destruction order reversed (the body of
        // ~BenchWindow handles ImGui first): ring, pool, swapchain, surface, window
        vkl::ref_ptr<vkl::GpuContext>    ctx_;
        SdlWindow                        window_;
        SDL_WindowID                     id_;
        UniqueSurface                    surface_;
        vkl::ref_ptr<vkl::Swapchain>     swap_;
        vk::Format                       format_;   // ImGui's pipeline info points at it: must outlive Init
        vkl::ref_ptr<vkl::CommandPool>   pool_;
        std::optional<vkl::FrameRing>    ring_;     // optional: FrameRing only comes out of create()
        ImGuiContext*                    imgui_;    // owned: destroyed in ~BenchWindow
        std::unique_ptr<vkl::TestScreen> screen_;
        bool                             resize_;
        bool                             closed_;
    };

    /**
     * Window, surface and swapchain first; then this window's own ImGui
     * context with both backends initialized inside it.
     */
    BenchWindow::BenchWindow(const vkl::ref_ptr<vkl::GpuContext>& ctx, std::string title)
        : ctx_{ ctx }
        , window_{ SDL_CreateWindow(title.c_str(), 1100, 700,
                                    SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY) }
        , id_{ window_ ? SDL_GetWindowID(window_.get()) : 0 }
        , surface_{}
        , swap_{}
        , format_{}
        , pool_{}
        , ring_{}
        , imgui_{ nullptr }
        , screen_{}
        , resize_{ false }
        , closed_{ false }
    {
        if (!window_) fatal("SDL window", SDL_GetError());

        const VkInstance instance = vkl::c(ctx_->instance());
        VkSurfaceKHR     raw{};
        if (!SDL_Vulkan_CreateSurface(window_.get(), instance, nullptr, &raw)) fatal("surface", SDL_GetError());
        surface_ = UniqueSurface{ raw, SurfaceDeleter{ instance } };

        swap_ = must(vkl::Swapchain::create(ctx_, {
                         .surface = vk::SurfaceKHR{ surface_.get() },
                         .extent  = pixel_extent(window_.get()),
                         .mode    = vke::PresentMode::Mailbox,
                     }), "swapchain");
        format_ = swap_->format();
        pool_   = must(vkl::CommandPool::create(ctx_, vke::PoolUsage::PerFrame), "frame pool");
        ring_.emplace(must(vkl::FrameRing::create(pool_, frames_in_flight), "frame ring"));

        // ── this window's ImGui: context, then both backends inside it ──
        imgui_ = ImGui::CreateContext();
        const ContextScope scope{ imgui_ };
        ImGui_ImplSDL3_InitForVulkan(window_.get());

        ImGui_ImplVulkan_InitInfo info{};
        info.ApiVersion          = std::to_underlying(ctx_->api());
        info.Instance            = instance;
        info.PhysicalDevice      = vkl::c(ctx_->gpu());
        info.Device              = vkl::c(ctx_->device());
        info.QueueFamily         = ctx_->queue_family();
        info.Queue               = vkl::c(ctx_->queue().handle());   // raw handle: lock around its submits
        // Each context gets its own backend and descriptor pool; +64 sets for the textures
        info.DescriptorPoolSize  = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE + 64U;
        info.MinImageCount       = 2;
        info.ImageCount          = swap_->image_count();
        info.UseDynamicRendering = true;
        info.PipelineInfoMain.MSAASamples = vkl::c<VkSampleCountFlagBits>(vk::SampleCountFlagBits::e1);
        const auto rendering = vk::PipelineRenderingCreateInfo{}.setColorAttachmentFormats(format_);
        info.PipelineInfoMain.PipelineRenderingCreateInfo = vkl::c(rendering);   // copied into info
        ImGui_ImplVulkan_Init(&info);
        if (vkl::is_srgb(format_)) linearize(ImGui::GetStyle());

        // Created inside the scope: its textures register with this context's backend
        screen_ = std::make_unique<vkl::TestScreen>(
            ctx_, vkl::global::alloc, must(vkl::TextureFactory::create(vkl::global::alloc), "texture factory"));
    }

    /**
     * Closing one window while others keep drawing:
     *  1. flush the deletion queue: pending actions may free this context's
     *     descriptor sets, and they must run while its backend exists;
     *  2. the screen goes (its sets, its GpuThread), inside this context;
     *  3. the backends shut down; ImGui's Vulkan shutdown calls
     *     vkDeviceWaitIdle on its own, so it holds the queue lock (other
     *     windows' GpuThreads may be submitting);
     *  4. members: ring (waits, detaches), pool, swapchain, surface, window.
     */
    BenchWindow::~BenchWindow()
    {
        ctx_->deletion().flush_all();
        {
            const ContextScope scope{ imgui_ };
            screen_.reset();
            {
                const auto lock = ctx_->queue().lock();
                ImGui_ImplVulkan_Shutdown();
            }
            ImGui_ImplSDL3_Shutdown();
        }
        ImGui::DestroyContext(imgui_);   // not the current one anymore: the scope restored the previous
    }

    /**
     * Every context sees every event: ImGui's SDL3 backend drops the ones
     * for other windows by their window ID. Resize and close are ours to route.
     */
    void BenchWindow::process(const SDL_Event& e)
    {
        {
            const ContextScope scope{ imgui_ };
            ImGui_ImplSDL3_ProcessEvent(&e);
        }
        if (window_of(e) != id_) return;
        if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) resize_ = true;
        if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) closed_ = true;
    }

    /** One frame of this window; false when nothing was drawn (minimized, resizing). */
    auto BenchWindow::frame(std::optional<std::uint64_t> autopilot) -> bool
    {
        if ((SDL_GetWindowFlags(window_.get()) & SDL_WINDOW_MINIMIZED) != 0U) return false;

        const ContextScope scope{ imgui_ };
        if (const auto mode = screen_->take_mode_change())   // radio button: VSync on/off
        {
            resize_ = !swap_->recreate(pixel_extent(window_.get()), *mode).has_value();
        }
        if (resize_)
        {
            resize_ = !swap_->recreate(pixel_extent(window_.get())).has_value();
            if (resize_) return false;   // still invalid (e.g. 0x0), try next iteration
        }

        // wait -> acquire -> begin, in the only order the type allows
        auto next = vkl::Frame::begin(*ring_, *swap_);
        if (!next)
        {
            resize_ = true;   // out of date: recreate, then try again
            return false;
        }
        vkl::Frame& f = *next;

        if (autopilot) screen_->autopilot(*autopilot);   // unattended run: scripted clicks

        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        screen_->ui(*swap_);
        ImGui::Render();

        // Background (clear or blit_fit), then ImGui on top of it
        const vk::AttachmentLoadOp load = screen_->record(f);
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
            // the raw queue: GpuThreads submit too, so take the queue lock
            const auto lock = ctx_->queue().lock();
            ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), vkl::c(f.cmd()));
        }
        f.cmd().endRendering();

        // Barrier to Present + submit + present; the frame is used up
        if (std::move(f).present() != vke::SwapStatus::Ok) resize_ = true;
        return true;
    }

    auto run(std::optional<std::uint64_t> max_frames, std::uint32_t window_count) -> int
    {
        // Volk needs a loader before the instance exists; SDL loads libvulkan for its windows
        if (!SDL_Vulkan_LoadLibrary(nullptr)) fatal("libvulkan", SDL_GetError());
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
        const auto ctx = vkl::global::gpu;   // local copy: outlives every window

        std::uint64_t frame{ 0 };   // outside the scope: reported after shutdown
        {
            std::vector<std::unique_ptr<BenchWindow>> windows;   // unique_ptr: SDL and ImGui hold pointers into each
            for (std::uint32_t i = 0; i < window_count; ++i)
                windows.push_back(std::make_unique<BenchWindow>(ctx, std::format("vkl test {}/{}", i + 1U, window_count)));

            bool running{ true };
            while (running && !windows.empty() && (!max_frames || frame < *max_frames))
            {
                for (SDL_Event e; SDL_PollEvent(&e);)
                {
                    if (e.type == SDL_EVENT_QUIT) running = false;
                    for (const auto& w : windows) w->process(e);
                }
                std::erase_if(windows, [](const auto& w) { return w->closed(); });   // close one, keep the rest

                bool drew{ false };
                for (const auto& w : windows) drew = w->frame(max_frames ? std::optional{ frame } : std::nullopt) || drew;
                if (!drew) SDL_Delay(16);   // all minimized: don't spin
                ++frame;
            }

            // Run deferred actions while every backend still exists, then idle
            ctx->deletion().flush_all();
            if (ctx->wait_idle() != vk::Result::eSuccess) std::println(stderr, "waitIdle failed");
        }   // windows close in order; each one shuts its own ImGui down

        vkl::global::shutdown();

        // Unattended runs report through the exit code: any validation error fails
        if constexpr (vkl::build::debug)
        {
            const auto stats = vkl::debug::stats();
            if (max_frames) std::println("{} frames x {} windows | validation: {} errors, {} warnings", frame,
                                         window_count, stats.errors, stats.warnings);
            if (max_frames && stats.errors > 0U) return 2;
        }
        return 0;
    }

    /** "--name N" as an unsigned number; absent or malformed = nullopt. */
    auto parse_number(std::span<char* const> args, std::string_view name) -> std::optional<std::uint64_t>
    {
        for (std::size_t i = 0; i + 1 < args.size(); ++i)
        {
            if (std::string_view{ args[i] } != name) continue;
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
    const std::span<char* const> args{ argv, static_cast<std::size_t>(argc) };
    const auto max_frames = parse_number(args, "--frames");                       // absent = interactive
    const auto windows    = std::clamp<std::uint64_t>(parse_number(args, "--windows").value_or(2), 1, 8);

    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::println(stderr, "SDL: {}", SDL_GetError());
        return 1;
    }
    const int code = run(max_frames, static_cast<std::uint32_t>(windows));   // all Vulkan objects are gone before SDL_Quit
    SDL_Vulkan_UnloadLibrary();
    SDL_Quit();
    return code;
}
