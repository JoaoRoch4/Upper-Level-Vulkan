#pragma once
#include "gpu_global.hpp"
#include "swapchain.hpp"
#include "texture_factory.hpp"
#include <cstdint>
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
        TestScreen(ref_ptr<GpuContext> ctx, ref_ptr<Allocator> alloc, TextureFactory textures,
                   std::uint32_t frames_in_flight);
        ~TestScreen();

        TestScreen(const TestScreen&) = delete;
        auto operator=(const TestScreen&) -> TestScreen& = delete;

        void collect();
        void autopilot(std::uint64_t frame);
        void ui(const Swapchain& swap);
        [[nodiscard]] auto record(vk::CommandBuffer cmd, vk::Image target, vk::Extent2D size) -> vk::AttachmentLoadOp;
        [[nodiscard]] auto take_mode_change() noexcept -> std::optional<vke::PresentMode>;

    private:
        /** A texture on screen: ImGui needs its own descriptor set to draw it. */
        struct Shown
        {
            std::string         label;
            ref_ptr<GpuTexture> texture;
            VkDescriptorSet     set;
        };

        /** Released texture whose descriptor set may still be read by a frame in flight. */
        struct Dying
        {
            ref_ptr<GpuTexture> texture;
            VkDescriptorSet     set;
            std::uint32_t       frames_left;
        };

        void add(std::string label, ref_ptr<GpuTexture> texture);
        void release(std::size_t index);
        void load_png();
        void add_gradient();
        void stress_allocate();

        void ui_gpu() const;
        void ui_frame(const Swapchain& swap);
        void ui_textures();
        void ui_memory();
        void ui_validation();

        ref_ptr<GpuContext>             ctx_;
        ref_ptr<Allocator>              alloc_;
        TextureFactory                  textures_;
        std::uint32_t                   frames_in_flight_;
        std::string                     device_name_;
        std::uint32_t                   heap_count_;
        std::vector<Shown>              shown_;
        std::vector<Dying>              dying_;
        std::vector<ref_ptr<GpuBuffer>> stress_;
        std::optional<vke::PresentMode> mode_change_;
        std::optional<std::size_t>      selected_;        // texture used as blit background
        int                             gradient_side_;   // int: ImGui sliders work on int
        vke::Background                 background_;
        bool                            break_layout_;    // one-shot deliberate validation error
    };
}
