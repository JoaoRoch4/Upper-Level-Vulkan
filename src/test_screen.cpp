#include "test_screen.hpp"
#include "blit.hpp"
#include "build.hpp"
#include "debug.hpp"
#include "log.hpp"
#include "vk_names.hpp"
#include <imgui.h>
#include <imgui_impl_vulkan.h>
#include <algorithm>
#include <array>
#include <bit>
#include <format>

namespace
{
    using vkl::BufferUsage;
    using vkl::Layout;

    constexpr std::uint32_t stress_count = 64;
    constexpr std::uint64_t stress_size  = 1ULL << 20U;   // 1 MiB each
    constexpr float         preview_side = 128.0F;
    constexpr double        mib          = 1024.0 * 1024.0;

    /** Type-safe ImGui text: std::format checks the arguments at compile time (ImGui::Text is printf-style). */
    template <typename... Args>
    void text(std::format_string<Args...> fmt, Args&&... args)
    {
        const std::string line = std::format(fmt, std::forward<Args>(args)...);
        ImGui::TextUnformatted(line.c_str());
    }

    constexpr auto to_string(vke::Vendor v) noexcept -> std::string_view
    {
        switch (v)
        {
            case vke::Vendor::Nvidia:  return "NVIDIA";
            case vke::Vendor::Amd:     return "AMD";
            case vke::Vendor::Intel:   return "Intel";
            case vke::Vendor::Unknown: return "other";
        }
        std::unreachable();
    }

    struct ModeOption
    {
        vke::PresentMode mode;
        const char*      label;
    };

    // Radio buttons of the present-mode panel, fixed at compile time
    constexpr std::array mode_options{
        ModeOption{ vke::PresentMode::Fifo, "FIFO (VSync)" },
        ModeOption{ vke::PresentMode::Mailbox, "Mailbox (VSync, no wait)" },
        ModeOption{ vke::PresentMode::Immediate, "Immediate (may tear)" },
    };

    /** RGBA gradient: red grows to the right, green downward, blue constant. */
    auto make_gradient(std::uint32_t side) -> std::vector<std::uint8_t>
    {
        std::vector<std::uint8_t> px(std::size_t{ side } * side * 4U);
        const std::uint32_t       last = side - 1U;   // side >= 16, never zero
        for (std::uint32_t y = 0; y < side; ++y)
        {
            for (std::uint32_t x = 0; x < side; ++x)
            {
                const std::size_t i = (std::size_t{ y } * side + x) * 4U;   // texel start
                px[i + 0] = static_cast<std::uint8_t>(x * 255U / last);
                px[i + 1] = static_cast<std::uint8_t>(y * 255U / last);
                px[i + 2] = 160;
                px[i + 3] = 255;
            }
        }
        return px;
    }

    /** ImGui draws user textures through a descriptor set; the handle is the texture id. */
    auto texture_id(VkDescriptorSet set) -> ImTextureID { return std::bit_cast<ImTextureID>(set); }
}

namespace vkl
{
    /**
     * Grabs what the panels only read once (device name, heap count).
     * Starts with no textures: the buttons (or the autopilot) add them.
     */
    TestScreen::TestScreen(ref_ptr<GpuContext> ctx, ref_ptr<Allocator> alloc, TextureFactory textures,
                           std::uint32_t frames_in_flight)
        : ctx_{ std::move(ctx) }
        , alloc_{ std::move(alloc) }
        , textures_{ std::move(textures) }
        , frames_in_flight_{ frames_in_flight }
        , device_name_{ ctx_->gpu().getProperties().deviceName.data() }
        , heap_count_{ ctx_->gpu().getMemoryProperties().memoryHeapCount }
        , shown_{}
        , dying_{}
        , stress_{}
        , mode_change_{}
        , selected_{}
        , gradient_side_{ 512 }
        , background_{ vke::Background::Clear }
        , break_layout_{ false }
    {
    }

    /** Caller made the device idle: every ImGui descriptor set can go right away. */
    TestScreen::~TestScreen()
    {
        for (const Shown& s : shown_) ImGui_ImplVulkan_RemoveTexture(s.set);
        for (const Dying& d : dying_) ImGui_ImplVulkan_RemoveTexture(d.set);
    }

    /**
     * Call right after FrameRing::wait(). Each call is one more completed frame,
     * so after frames_in_flight + 1 calls no frame can still read the set.
     * Dropping the texture then hands it to the deletion queue as usual.
     */
    void TestScreen::collect()
    {
        std::erase_if(dying_, [](Dying& d) {
            if (--d.frames_left > 0U) return false;
            ImGui_ImplVulkan_RemoveTexture(d.set);
            return true;   // erasing drops the last ref_ptr<GpuTexture>
        });
    }

    /**
     * Scripted clicks for unattended runs (--frames N): every feature is
     * exercised once, including releasing the blit source while frames
     * that read it are still in flight.
     */
    void TestScreen::autopilot(std::uint64_t frame)
    {
        switch (frame)
        {
            case 2:  load_png(); break;
            case 4:  add_gradient(); break;
            case 6:
                selected_   = 0;
                background_ = vke::Background::Blit;
                break;
            case 10: stress_allocate(); break;
            case 12: stress_.clear(); break;                                   // 64 buffers -> deletion queue
            case 14: release(0); break;                                        // blit source, in use right now
            case 18: mode_change_ = vke::PresentMode::Fifo; break;
            case 20: selected_ = 0; break;                                     // the gradient, now first
            case 24: background_ = vke::Background::Clear; break;
            case 30: background_ = vke::Background::Blit; break;               // back on: final state shows it
            default: break;
        }
    }

    /** One window, one collapsing section per part of the library. */
    void TestScreen::ui(const Swapchain& swap)
    {
        ImGui::SetNextWindowSize(ImVec2{ 420.0F, 640.0F }, ImGuiCond_FirstUseEver);
        ImGui::Begin("vkl test bench");
        ui_gpu();
        ui_frame(swap);
        ui_textures();
        ui_memory();
        ui_validation();
        ImGui::End();
    }

    /**
     * Records what goes before the ImGui pass and says how that pass must
     * treat the image: eLoad keeps the blitted background, eClear wipes it.
     */
    auto TestScreen::record(vk::CommandBuffer cmd, vk::Image target, vk::Extent2D size) -> vk::AttachmentLoadOp
    {
        if (break_layout_ && !shown_.empty())
        {
            // Deliberate: claims eCopyDst, but the texture is in eShaderRead
            transition(cmd, shown_.front().texture->image(), to_shader_read);
            break_layout_ = false;
        }

        if (background_ == vke::Background::Blit && selected_ && *selected_ < shown_.size())
        {
            const GpuTexture& tex = *shown_.at(*selected_).texture;
            blit_fit(cmd, tex.image(), tex.extent(), target, size, blit_to_color);
            return vk::AttachmentLoadOp::eLoad;
        }

        transition(cmd, target, swap_to_color);
        return vk::AttachmentLoadOp::eClear;
    }

    /** Read once: the main loop recreates the swapchain when this has a value. */
    auto TestScreen::take_mode_change() noexcept -> std::optional<vke::PresentMode>
    {
        return std::exchange(mode_change_, std::nullopt);
    }

    // ───────────── actions ─────────────

    /** Registers the texture with ImGui and lists it. */
    void TestScreen::add(std::string label, ref_ptr<GpuTexture> texture)
    {
        const VkDescriptorSet set = ImGui_ImplVulkan_AddTexture(c(texture->view()), c<VkImageLayout>(Layout::eShaderRead));
        shown_.push_back(Shown{ std::move(label), std::move(texture), set });
    }

    /**
     * Removes from the list now, frees later: this frame's draw data may
     * already reference the descriptor set, and earlier frames may be in flight.
     */
    void TestScreen::release(std::size_t index)
    {
        if (index >= shown_.size()) return;
        Shown& s = shown_.at(index);
        dying_.push_back(Dying{ std::move(s.texture), s.set, frames_in_flight_ + 1U });
        shown_.erase(shown_.begin() + static_cast<std::ptrdiff_t>(index));   // iterator offset, not pointer math

        if (selected_ == index) selected_.reset();
        else if (selected_ && *selected_ > index) --*selected_;   // keep pointing at the same texture
    }

    void TestScreen::load_png()
    {
        if (auto tex = textures_.load("test.png")) add("test.png", std::move(*tex));
        else APP_LOG("[bench] test.png: {}", vke::to_string(tex.error()));
    }

    void TestScreen::add_gradient()
    {
        const auto side   = static_cast<std::uint32_t>(gradient_side_);
        const auto pixels = make_gradient(side);
        const auto label  = std::format("gradient {}", side);
        if (auto tex = textures_.from_rgba(pixels, { side, side }, vke::ColorSpace::Srgb, label))
            add(label, std::move(*tex));
    }

    void TestScreen::stress_allocate()
    {
        for (std::uint32_t i = 0; i < stress_count; ++i)
        {
            auto buffer = alloc_->create_buffer({
                .size   = stress_size,
                .usage  = BufferUsage::eStorageBuffer,
                .memory = vke::Memory::GpuOnly,
                .name   = "stress",
            });
            if (buffer) stress_.push_back(std::move(*buffer));
        }
    }

    // ───────────── panels ─────────────

    void TestScreen::ui_gpu() const
    {
        if (!ImGui::CollapsingHeader("GPU", ImGuiTreeNodeFlags_DefaultOpen)) return;
        text("{}", device_name_);
        text("vendor {} | Vulkan {} | queue family {}", to_string(ctx_->vendor()), version(ctx_->api()),
             ctx_->queue_family());
    }

    void TestScreen::ui_frame(const Swapchain& swap)
    {
        if (!ImGui::CollapsingHeader("Frame", ImGuiTreeNodeFlags_DefaultOpen)) return;
        const float fps = ImGui::GetIO().Framerate;
        text("{:.0f} fps | {:.2f} ms", fps, 1000.0F / fps);
        text("swapchain {}x{} | {} images | {}", swap.extent().width, swap.extent().height, swap.image_count(),
             vk::to_string(swap.format()));
        text("running: {}", vk::to_string(swap.present_mode()));

        for (const ModeOption& option : mode_options)
        {
            if (ImGui::RadioButton(option.label, swap.requested_mode() == option.mode)) mode_change_ = option.mode;
        }
    }

    void TestScreen::ui_textures()
    {
        if (!ImGui::CollapsingHeader("Textures", ImGuiTreeNodeFlags_DefaultOpen)) return;

        if (ImGui::Button("Load test.png")) load_png();
        ImGui::SameLine();
        if (ImGui::Button("Gradient")) add_gradient();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0F);
        ImGui::SliderInt("side", &gradient_side_, 16, 2048);

        ImGui::TextUnformatted("Background:");
        ImGui::SameLine();
        if (ImGui::RadioButton("clear", background_ == vke::Background::Clear)) background_ = vke::Background::Clear;
        ImGui::SameLine();
        ImGui::BeginDisabled(!selected_);   // blit needs a source
        if (ImGui::RadioButton("blit_fit", background_ == vke::Background::Blit)) background_ = vke::Background::Blit;
        ImGui::EndDisabled();

        std::optional<std::size_t> to_release;   // released after the loop: the list can't change mid-iteration
        for (std::size_t i = 0; i < shown_.size(); ++i)
        {
            const Shown& s = shown_.at(i);
            ImGui::PushID(static_cast<int>(i));
            ImGui::Separator();

            const vk::Extent2D size = s.texture->extent();
            const Rect         r    = fit(size, { static_cast<std::uint32_t>(preview_side),
                                                  static_cast<std::uint32_t>(preview_side) });
            ImGui::Image(texture_id(s.set), ImVec2{ static_cast<float>(r.w), static_cast<float>(r.h) });
            ImGui::SameLine();

            ImGui::BeginGroup();
            text("{} ({}x{})", s.label, size.width, size.height);
            if (ImGui::RadioButton("use as background", selected_ == i)) selected_ = i;
            if (ImGui::Button("Release")) to_release = i;
            ImGui::EndGroup();
            ImGui::PopID();
        }
        if (to_release) release(*to_release);

        ImGui::Separator();
        text("waiting for frames: {} ImGui set(s)", dying_.size());
        text("deletion queue: {} GPU object(s)", ctx_->deletion().pending());
    }

    void TestScreen::ui_memory()
    {
        if (!ImGui::CollapsingHeader("Memory (VMA)", ImGuiTreeNodeFlags_DefaultOpen)) return;

        std::array<VmaBudget, vk::MaxMemoryHeaps> budgets{};
        vmaGetHeapBudgets(alloc_->handle(), budgets.data());

        for (std::uint32_t h = 0; h < heap_count_; ++h)
        {
            const VmaBudget& b        = budgets.at(h);
            const double     used     = static_cast<double>(b.usage) / mib;
            const double     limit    = static_cast<double>(b.budget) / mib;
            const float      fraction = limit > 0.0 ? static_cast<float>(used / limit) : 0.0F;
            const auto       overlay  = std::format("heap {}: {:.0f} / {:.0f} MiB", h, used, limit);
            ImGui::ProgressBar(fraction, ImVec2{ -1.0F, 0.0F }, overlay.c_str());
        }
        ImGui::TextDisabled("budget is VMA's estimate (VK_EXT_memory_budget not enabled)");

        if (ImGui::Button("Allocate 64 x 1 MiB")) stress_allocate();
        ImGui::SameLine();
        if (ImGui::Button("Release them")) stress_.clear();   // each buffer -> deletion queue
        ImGui::SameLine();
        text("{} live", stress_.size());
    }

    void TestScreen::ui_validation()
    {
        if (!ImGui::CollapsingHeader("Validation", ImGuiTreeNodeFlags_DefaultOpen)) return;

        if constexpr (build::debug)
        {
            const debug::Stats stats = debug::stats();
            text("{} errors | {} warnings (details in the terminal)", stats.errors, stats.warnings);

            ImGui::BeginDisabled(shown_.empty());
            if (ImGui::Button("Deliberate layout error")) break_layout_ = true;
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Records a barrier with a wrong old layout: the counter must go up");
        }
        else
        {
            ImGui::TextDisabled("Release build: validation is compiled out");
        }
    }
}
