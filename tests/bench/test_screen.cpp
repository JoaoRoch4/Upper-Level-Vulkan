#include "test_screen.hpp"
#include <vkl/blit.hpp>
#include <vkl/build.hpp>
#include <vkl/debug.hpp>
#include <vkl/log.hpp>
#include <vkl/meta_generated.hpp>
#include <owl/async/registry.h>
#include <vkl/vk_names.hpp>
#include <imgui.h>
#include <imgui_impl_vulkan.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <format>
#include <ranges>
#include <span>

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

    /** A described field's value as text: enums by their source name, the rest through std::format. */
    auto field_text(const vkl::meta::DescribedEnum auto& value) -> std::string { return std::string{ vkl::meta::name(value) }; }
    template <typename T>
        requires(!vkl::meta::DescribedEnum<T> && std::formattable<T, char>)
    auto field_text(const T& value) -> std::string { return std::format("{}", value); }
    template <typename T>
        requires(!vkl::meta::DescribedEnum<T> && !std::formattable<T, char>)
    auto field_text(const T&) -> std::string { return "-"; }

    /** How far a picture is from Vulkan's: the two APIs may round an edge's pixels differently. */
    auto compare(std::span<const std::uint8_t> vulkan, std::span<const std::uint8_t> other) -> std::string
    {
        if (vulkan.size() != other.size() || other.empty()) return "nothing to compare";
        std::size_t different = 0;
        int         worst     = 0;
        for (const auto [a, b] : std::views::zip(vulkan, other))
        {
            const int distance = std::abs(int{ a } - int{ b });
            different += distance != 0 ? 1U : 0U;
            worst      = std::max(worst, distance);
        }
        return different == 0 ? "same pixels as Vulkan" : std::format("{} bytes differ, by {} at most", different, worst);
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
    TestScreen::TestScreen(ref_ptr<GpuContext> ctx, ref_ptr<Allocator> alloc, TextureFactory textures)
        : ctx_{ std::move(ctx) }
        , alloc_{ std::move(alloc) }
        , textures_{ std::move(textures) }
        , device_name_{ ctx_->gpu().getProperties().deviceName.data() }
        , heap_count_{ ctx_->gpu().getMemoryProperties().memoryHeapCount }
        , shown_{}
        , stress_{}
        , mode_change_{}
        , selected_{}
        , gradient_side_{ 512 }
        , background_{ vke::Background::Clear }
        , three_ways_{}
        , ways_{}
        , angle_{ 0.35F }
        , break_layout_{ false }
        , worker_buffer_{}
        , jobs_per_tick_{ 4 }
        , heavy_{ false }
        , worker_{}
    {
    }

    /**
     * Caller made the device idle, flushed the deletion queue (released
     * textures' actions have run) and made this screen's ImGui context
     * current: only the listed sets remain.
     */
    TestScreen::~TestScreen()
    {
        for (const Shown& s : shown_) ImGui_ImplVulkan_RemoveTexture(s.set);
        for (const Way& way : ways_)
            if (way.shown) ImGui_ImplVulkan_RemoveTexture(way.shown->set);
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
            case 3:  draw_three_ways(); break;                                 // Vulkan, vkg and glesk, the same triangle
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
            case 8:  start_worker(); break;                                    // GPU jobs from another thread
            case 16: assign_body(true); break;                                 // new block of code, old one dropped
            case 26: angle_ = 0.6F; draw_three_ways(); break;                  // their pictures replaced while in flight
            case 28: worker_ = nullptr; break;                                 // stop with jobs still queued
            case 29: start_worker(); assign_body(true); break;                 // a new one: the final state shows it at work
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
        ui_threads();
        ImGui::End();

        ImGui::SetNextWindowPos(ImVec2{ 510.0F, 60.0F }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2{ 560.0F, 300.0F }, ImGuiCond_FirstUseEver);
        ImGui::Begin("three ways");
        ui_three_ways();
        ImGui::End();

        ImGui::SetNextWindowPos(ImVec2{ 510.0F, 380.0F }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2{ 560.0F, 290.0F }, ImGuiCond_FirstUseEver);
        ImGui::Begin("owl::async threads");
        ui_registry();
        ImGui::End();
    }

    /**
     * Records what goes before the ImGui pass and says how that pass must
     * treat the image: eLoad keeps the blitted background, eClear wipes it.
     */
    auto TestScreen::record(Frame& frame) -> vk::AttachmentLoadOp
    {
        if (break_layout_ && !shown_.empty())
        {
            // Deliberate, and only possible through the raw, untracked call:
            // claims eCopyDst, but the texture is in eShaderRead
            const auto lie = barrier(vke::Use::CopyDst, vke::Use::ShaderRead);
            transition(frame.cmd(), shown_.front().texture->image(), *lie);
            break_layout_ = false;
        }

        if (background_ == vke::Background::Blit && selected_ && *selected_ < shown_.size())
        {
            blit_fit(frame.cmd(), shown_.at(*selected_).texture->state(), frame.target());
            return vk::AttachmentLoadOp::eLoad;
        }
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
     * already reference the descriptor set. defer() runs the action once
     * the frame being recorded has finished on the GPU; the lambda owns the
     * texture, so the image lives exactly that long, then retires as usual.
     */
    void TestScreen::release(std::size_t index)
    {
        if (index >= shown_.size()) return;
        drop(std::move(shown_.at(index)));
        shown_.erase(shown_.begin() + static_cast<std::ptrdiff_t>(index));   // iterator offset, not pointer math

        if (selected_ == index) selected_.reset();
        else if (selected_ && *selected_ > index) --*selected_;   // keep pointing at the same texture
    }

    /** The deferred half of release(): the set and the texture go once this frame is done. */
    void TestScreen::drop(Shown shown)
    {
        // The action runs during some later frame, maybe while another window's
        // ImGui context is current: each context has its own Vulkan backend and
        // descriptor pool, so the set must go back to the one that made it
        ctx_->deletion().defer([set = shown.set, texture = std::move(shown.texture), owner = ImGui::GetCurrentContext()]() mutable {
            ImGuiContext* const current = ImGui::GetCurrentContext();
            ImGui::SetCurrentContext(owner);
            ImGui_ImplVulkan_RemoveTexture(set);
            ImGui::SetCurrentContext(current);
            texture = nullptr;   // last reference: retire() runs here, outside the queue's lock
        });
    }

    void TestScreen::draw_three_ways() { three_ways_.draw(angle_); }

    /** Every drawing that arrived becomes a texture, in place of that way's last one. */
    void TestScreen::take_three_ways()
    {
        for (Drawing& drawing : three_ways_.take())
        {
            if (!drawing.error.empty()) vkl::println(stderr, "[bench] {}: {}", drawing.way, drawing.error);
            auto way = std::ranges::find(ways_, drawing.way, [](const Way& w) { return w.drawing.way; });
            if (way == ways_.end()) way = ways_.insert(ways_.end(), Way{});
            if (way->shown) drop(std::move(*way->shown));
            way->shown.reset();
            way->drawing = std::move(drawing);
            if (way->drawing.pixels.empty()) continue;
            auto texture = textures_.from_rgba(way->drawing.pixels, ThreeWays::extent, vke::ColorSpace::Srgb, way->drawing.way);
            if (!texture) continue;
            const VkDescriptorSet set = ImGui_ImplVulkan_AddTexture(c((*texture)->view()), c<VkImageLayout>(Layout::eShaderRead));
            way->shown.emplace(Shown{ std::string{ way->drawing.way }, std::move(*texture), set });
        }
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

    /** 16 MiB of device memory, filled again and again from the worker thread. */
    void TestScreen::start_worker()
    {
        auto buffer = alloc_->create_buffer({
            .size   = 16ULL << 20U,
            .usage  = BufferUsage::eTransferDst,
            .memory = vke::Memory::GpuOnly,
            .name   = "worker target",
        });
        auto worker = GpuThread::create(ctx_, { .name = "bench-gpu", .in_flight = 2 });
        if (!buffer || !worker) return;
        worker_buffer_ = std::move(*buffer);
        worker_        = std::move(*worker);
        assign_body(false);
    }

    /**
     * The worker feeds itself: its body runs every 16 ms and queues N jobs.
     * Switching light/heavy hands it a new body; the old one is dropped on
     * the worker between two passes, its captured buffer reference with it.
     *
     * Ownership of a job's buffer: the record lambda moves its reference into
     * cmd.keep(), so the buffer lives exactly until the GPU has finished.
     */
    void TestScreen::assign_body(bool heavy)
    {
        if (!worker_) return;
        heavy_ = heavy;
        const vk::DeviceSize bytes = heavy ? vk::WholeSize : vk::DeviceSize{ 4096 };   // 16 MiB or 4 KiB per job
        worker_->assign([buffer = worker_buffer_, jobs = &jobs_per_tick_, bytes](GpuThread& self) {
            for (int i = 0; i < jobs->load(std::memory_order_relaxed); ++i)
            {
                static_cast<void>(self.submit([buffer, bytes, i](Cmd cmd) mutable {
                    cmd.fillBuffer(buffer->buffer(), 0, bytes, static_cast<std::uint32_t>(i));
                    cmd.keep(std::move(buffer));   // lives until this job is done on the GPU
                }));
            }
        });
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
        text("deletion queue: {} pending (objects + deferred actions)", ctx_->deletion().pending());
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

    void TestScreen::ui_threads()
    {
        if (!ImGui::CollapsingHeader("GPU threads", ImGuiTreeNodeFlags_DefaultOpen)) return;

        if (!worker_)
        {
            if (ImGui::Button("Start worker")) start_worker();
        }
        else if (ImGui::Button("Stop worker"))
        {
            worker_ = nullptr;   // queued jobs get JobError::Stopped; their buffers are released
        }
        else
        {
            ImGui::SameLine();
            if (ImGui::RadioButton("light (4 KiB)", !heavy_)) assign_body(false);
            ImGui::SameLine();
            if (ImGui::RadioButton("heavy (16 MiB)", heavy_)) assign_body(true);
        }
        int jobs = jobs_per_tick_.load();
        ImGui::SetNextItemWidth(120.0F);
        if (ImGui::SliderInt("jobs / 16 ms", &jobs, 0, 64)) jobs_per_tick_.store(jobs);

        // No hand-written list of fields: the table comes from the AST description
        // (vkl/meta_generated.hpp), so a new GpuThreadInfo field shows up by itself
        for (const GpuThreadInfo& t : gpu_threads())
        {
            if (!ImGui::BeginTable(t.name.c_str(), 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) continue;
            meta::for_each_field(t, [](const auto& field, const auto& value) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(field.name.data(), field.name.data() + field.name.size());
                if (!field.doc.empty()) ImGui::SetItemTooltip("%.*s", static_cast<int>(field.doc.size()), field.doc.data());
                ImGui::TableNextColumn();
                const std::string shown = field_text(value);
                ImGui::TextUnformatted(shown.c_str());
            });
            ImGui::EndTable();
        }
    }

    /** The same triangle by Vulkan, by GLES on this thread and by GLES on a thread of its own. */
    void TestScreen::ui_three_ways()
    {
        take_three_ways();
        if (ImGui::Button("Draw")) draw_three_ways();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200.0F);
        if (ImGui::SliderAngle("angle", &angle_, 0.0F, 360.0F)) draw_three_ways();
        if (ways_.empty())
        {
            ImGui::TextDisabled("nothing drawn yet (needs vkc, vkg and glesk in the build)");
            return;
        }
        if (!ImGui::BeginTable("ways", static_cast<int>(ways_.size()))) return;
        for (const Way& way : ways_)
        {
            const Drawing& d = way.drawing;
            ImGui::TableNextColumn();
            text("{}", d.way);
            if (way.shown)
                ImGui::Image(texture_id(way.shown->set), ImVec2{ static_cast<float>(ThreeWays::extent.width), static_cast<float>(ThreeWays::extent.height) });
            text("{}", d.thread);
            text("{:.1f} ms", d.ms);
            text("{}", d.error.empty() ? compare(ways_.front().drawing.pixels, d.pixels) : d.error);
        }
        ImGui::EndTable();
    }

    /** Every thread the stl's registry knows, and what each one is doing: what its watchdog sees. */
    void TestScreen::ui_registry() const
    {
        if (!ImGui::BeginTable("registry", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) return;
        ImGui::TableSetupColumn("thread");
        ImGui::TableSetupColumn("doing");
        ImGui::TableSetupColumn("for");
        ImGui::TableHeadersRow();
        for (const owl::async::ThreadInfo& t : owl::async::threads())
        {
            ImGui::TableNextColumn();
            text("{}", t.name);
            ImGui::TableNextColumn();
            text("{}", t.busy ? t.what : "idle");
            ImGui::TableNextColumn();
            text("{}", t.busy ? t.working : t.alive);
        }
        ImGui::EndTable();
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
