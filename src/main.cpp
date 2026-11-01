#include "barrier.hpp"
#include "command_pool.hpp"
#include "debug.hpp"
#include "gpu_global.hpp"
#include "loader.hpp"
#include "swapchain.hpp"
#include "texture_factory.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include <bit>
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

    /** Physical pixels: already includes the HiDPI scale. */
    auto pixel_extent(SDL_Window* window) -> vk::Extent2D
    {
        int w{ 0 };
        int h{ 0 };
        SDL_GetWindowSizeInPixels(window, &w, &h);
        return { static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h) };
    }

    auto run() -> int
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
        const auto vk_instance = static_cast<VkInstance>(ctx->instance());

        VkSurfaceKHR raw_surface{ VK_NULL_HANDLE };
        if (!SDL_Vulkan_CreateSurface(window.get(), vk_instance, nullptr, &raw_surface)) return 1;
        const UniqueSurface surface{ raw_surface, SurfaceDeleter{ vk_instance } };

        const auto swap = must(vkl::Swapchain::create(ctx, {
                                   .surface = vk::SurfaceKHR{ surface.get() },
                                   .extent  = pixel_extent(window.get()),
                                   .mode    = vke::PresentMode::Mailbox,
                               }), "swapchain");

        const auto      pool  = must(vkl::CommandPool::create(ctx, vke::PoolUsage::PerFrame), "frame pool");
        auto            ring  = must(vkl::FrameRing::create(pool, frames_in_flight), "frame ring");
        const vk::Queue queue = pool->queue();

        // ── texture under test ──
        auto textures = must(vkl::TextureFactory::create(vkl::global::alloc), "texture factory");
        auto logo     = textures.load("test.png");
        if (!logo)
        {
            std::println(stderr, "fatal: {}", vke::to_string(logo.error()));
            return 1;
        }

        // ── ImGui ──
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui_ImplSDL3_InitForVulkan(window.get());

        const auto color_format = static_cast<VkFormat>(swap->format());
        ImGui_ImplVulkan_InitInfo info{};
        info.ApiVersion          = std::to_underlying(ctx->api());
        info.Instance            = vk_instance;
        info.PhysicalDevice      = static_cast<VkPhysicalDevice>(ctx->gpu());
        info.Device              = static_cast<VkDevice>(ctx->device());
        info.QueueFamily         = ctx->queue_family();
        info.Queue               = static_cast<VkQueue>(queue);
        info.DescriptorPoolSize  = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE + 16U;   // backend owns the pool; +16 for our textures
        info.MinImageCount       = 2;
        info.ImageCount          = swap->image_count();
        info.UseDynamicRendering = true;
        info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        info.PipelineInfoMain.PipelineRenderingCreateInfo = VkPipelineRenderingCreateInfo{
            .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
            .colorAttachmentCount    = 1,
            .pColorAttachmentFormats = &color_format,
        };
        ImGui_ImplVulkan_Init(&info);

        // ImGui 1.93: the backend owns the sampler, so only view + layout are passed
        const VkDescriptorSet logo_set = ImGui_ImplVulkan_AddTexture(static_cast<VkImageView>((*logo)->view()),
                                                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        const auto logo_id = std::bit_cast<ImTextureID>(logo_set);   // ImTextureID is 64-bit, same size as the handle

        // ── loop ──
        bool running{ true };
        bool resize{ false };

        while (running)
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
            if (resize)
            {
                resize = !swap->recreate(pixel_extent(window.get())).has_value();
                if (resize) continue;   // still invalid (e.g. 0x0), try next iteration
            }

            must(ring.wait(), "wait frame");

            auto index = swap->acquire(ring.image_ready());
            if (!index)
            {
                resize = true;
                continue;
            }

            const vk::CommandBuffer cmd = must(ring.begin(), "begin frame");

            ImGui_ImplVulkan_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            ImGui::Begin("Texture");
            const vk::Extent2D size = (*logo)->extent();
            ImGui::Text("%u x %u", size.width, size.height);
            if constexpr (vkl::build::debug)
            {
                const auto vk_stats = vkl::debug::stats();
                ImGui::Text("validation: %u errors, %u warnings", vk_stats.errors, vk_stats.warnings);
            }
            ImGui::Image(logo_id, ImVec2{ static_cast<float>(size.width), static_cast<float>(size.height) });
            ImGui::End();
            ImGui::Render();

            vkl::transition(cmd, swap->image(*index), vkl::swap_to_color);

            const auto color = vk::RenderingAttachmentInfo{}
                                   .setImageView(swap->view(*index))
                                   .setImageLayout(Layout::eColorAttachmentOptimal)
                                   .setLoadOp(vk::AttachmentLoadOp::eClear)
                                   .setStoreOp(vk::AttachmentStoreOp::eStore)
                                   .setClearValue(vk::ClearColorValue{ 0.10F, 0.10F, 0.12F, 1.0F });
            cmd.beginRendering(vk::RenderingInfo{}
                                   .setRenderArea({ { 0, 0 }, swap->extent() })
                                   .setLayerCount(1)
                                   .setColorAttachments(color));
            ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), static_cast<VkCommandBuffer>(cmd));
            cmd.endRendering();

            vkl::transition(cmd, swap->image(*index), vkl::swap_to_present);

            must(ring.submit(swap->present_semaphore(*index)), "submit");
            if (swap->present(queue, *index) != vke::SwapStatus::Ok) resize = true;
        }

        // ── shutdown: ImGui first, while the device is alive ──
        if (ctx->device().waitIdle() != vk::Result::eSuccess) std::println(stderr, "waitIdle failed");
        ImGui_ImplVulkan_RemoveTexture(logo_set);
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        vkl::global::shutdown();
        return 0;
    }   // locals die in reverse: texture, factory, ring, pool, swapchain, surface, ctx (last reference)
}

auto main(int, char**) -> int
{
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::println(stderr, "SDL: {}", SDL_GetError());
        return 1;
    }
    const int code = run();   // all Vulkan objects are gone before SDL_Quit
    SDL_Quit();
    return code;
}
