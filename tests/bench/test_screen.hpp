#pragma once
#include "three_ways.hpp"
#include <vkl/frame.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/gpu_thread.hpp>
#include <vkl/swapchain.hpp>
#include <vkl/texture_factory.hpp>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vke
{
    /** What fills the window behind the ImGui panels. */
    enum class Background : std::uint8_t
    {
        Clear,   ///< Plain clear color
        Blit,    ///< Selected texture, letterboxed by blit_fit
    };
}

namespace vkl
{
    /**
     * ImGui test bench for the vkl library: every panel drives one part of it
     * (swapchain, textures, deletion queue, VMA, validation) on live frames.
     */
    class TestScreen
    {
    public:
        TestScreen(ref_ptr<GpuContext> ctx, ref_ptr<Allocator> alloc, TextureFactory textures);
        ~TestScreen();

        TestScreen(const TestScreen&) = delete;
        auto operator=(const TestScreen&) -> TestScreen& = delete;

        void autopilot(std::uint64_t frame);
        void ui(const Swapchain& swap);
        [[nodiscard]] auto record(Frame& frame) -> vk::AttachmentLoadOp;
        [[nodiscard]] auto take_mode_change() noexcept -> std::optional<vke::PresentMode>;

    private:
        /** A texture on screen: ImGui needs its own descriptor set to draw it. */
        struct Shown
        {
            std::string         label;
            ref_ptr<GpuTexture> texture;
            VkDescriptorSet     set;
        };
        /** What one of the three ways drew last, and how it compares with Vulkan's. */
        struct Way
        {
            Drawing              drawing;
            std::optional<Shown> shown;
        };

        void add(std::string label, ref_ptr<GpuTexture> texture);
        void release(std::size_t index);
        void drop(Shown shown);
        void draw_three_ways();
        void take_three_ways();
        void load_png();
        void add_gradient();
        void stress_allocate();
        void start_worker();
        void assign_body(bool heavy);

        void ui_gpu() const;
        void ui_frame(const Swapchain& swap);
        void ui_textures();
        void ui_memory();
        void ui_validation();
        void ui_threads();
        void ui_three_ways();
        void ui_registry() const;

        ref_ptr<GpuContext>             ctx_;
        ref_ptr<Allocator>              alloc_;
        TextureFactory                  textures_;
        std::string                     device_name_;
        std::uint32_t                   heap_count_;
        std::vector<Shown>              shown_;
        std::vector<ref_ptr<GpuBuffer>> stress_;
        std::optional<vke::PresentMode> mode_change_;
        std::optional<std::size_t>      selected_;        // texture used as blit background
        int                             gradient_side_;   // int: ImGui sliders work on int
        vke::Background                 background_;
        ThreeWays                       three_ways_;
        std::vector<Way>                ways_;            // vkl, vkg, glesk: in the order they first arrive
        float                           angle_;           // of the triangle, radians
        bool                            break_layout_;    // one-shot deliberate validation error
        ref_ptr<GpuBuffer>              worker_buffer_;   // what the worker's jobs fill
        std::atomic<int>                jobs_per_tick_;   // read by the worker's body, set by the slider
        bool                            heavy_;           // which body is assigned
        ref_ptr<GpuThread>              worker_;          // last: stopped first, while the rest still exists
    };
}
