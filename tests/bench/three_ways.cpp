#include "three_ways.hpp"
#include <vkpipe/vkpipe.hpp>
#include <vkc/vkc.hpp>
#include <vkl/cmd.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/os_thread.hpp>
#include <vkl/vk_names.hpp>
#include <glesk/glesk.hpp>
#include <owl/async/mutex.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <thread>
#include <utility>

namespace
{
    using Clock  = std::chrono::steady_clock;
    using Pixels = std::vector<std::uint8_t>;
    /** Every library has its own error; here each one is its report. */
    template <typename T>
    using Said = std::expected<T, std::string>;

    constexpr std::uint32_t side = vkl::ThreeWays::extent.width;
    constexpr std::size_t   row  = std::size_t{ side } * 4U;

    /** The triangle's push constants, in the shader's order. */
    struct Push
    {
        float angle;
        float aspect;
    };

    template <typename T, typename E>
    auto said(std::expected<T, E> result) -> Said<T>
    {
        return std::move(result).transform_error([](const E& error) { return error.report(); });
    }

    auto spv(std::string_view name) -> std::filesystem::path
    {
        return std::filesystem::path{ VKL_BENCH_SPV } / (std::string{ name } + ".spv");
    }

    // ───────────── vkl: Vulkan ─────────────

    using VkTriangle = vkl::ref_ptr<vkpipe::pipeline<vkpipe::kind::graphics>>;

    auto make_vk() -> Said<VkTriangle>
    {
        auto vs = said(vkshd::shader<vkc::Stage::vertex>::load(spv("triangle.vert.glsl")));
        auto fs = said(vkshd::shader<vkc::Stage::fragment>::load(spv("triangle.frag.glsl")));
        if (!vs) return std::unexpected{ vs.error() };
        if (!fs) return std::unexpected{ fs.error() };
        return said(vkpipe::pipeline<vkpipe::kind::graphics>::create({ .vertex = *vs, .fragment = *fs,
                                                                       .colors = { vk::Format::eR8G8B8A8Unorm }, .name = "three ways" }));
    }

    auto draw_vk(const VkTriangle& triangle, float angle) -> Said<Pixels>
    {
        constexpr vk::Extent2D extent = vkl::ThreeWays::extent;
        const auto failed = [](vk::Result r) { return std::unexpected{ vk::to_string(r) }; };
        auto image = vkl::global::alloc->create_image({ .extent = extent, .format = vk::Format::eR8G8B8A8Unorm,
                                                        .usage  = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                                                        .name   = "three ways target" });
        auto back  = vkl::global::alloc->create_buffer({ .size = row * side, .usage = vkl::BufferUsage::eTransferDst,
                                                         .memory = vke::Memory::Readback, .name = "three ways pixels" });
        if (!image) return failed(image.error());
        if (!back) return failed(back.error());
        auto [made, view] = vkl::global::gpu->device().createImageViewUnique(
            vk::ImageViewCreateInfo{ {}, (*image)->image(), vk::ImageViewType::e2D, vk::Format::eR8G8B8A8Unorm, {}, vkl::color_range });
        if (made != vk::Result::eSuccess) return failed(made);

        vkl::CmdBuffer cmd;
        cmd.use((*image)->state(), vke::Use::ColorTarget);
        {
            const auto pass  = cmd.render({ .view = *view, .extent = extent, .clear = vk::ClearColorValue{ 0.0F, 0.0F, 0.0F, 1.0F } });
            const auto drawn = said(vkpipe::use(cmd, *triangle).push(Push{ .angle = angle, .aspect = 1.0F }).viewport(extent).draw(3));
            if (!drawn) return std::unexpected{ drawn.error() };
        }
        cmd.use((*image)->state(), vke::Use::CopySrc);
        cmd.copyImageToBuffer((*image)->image(), vkl::Layout::eCopySrc, (*back)->buffer(),
                              vk::BufferImageCopy{ 0, 0, 0, vkl::color_layer, { 0, 0, 0 }, { extent.width, extent.height, 1 } });
        cmd.to_host();
        if (auto ran = std::move(cmd).run(); !ran) return failed(ran.error());
        Pixels pixels(row * side);
        std::memcpy(pixels.data(), (*back)->mapped().data(), pixels.size());
        return pixels;
    }

    // ───────────── vkg: GLES, whoever's context is current ─────────────

    /** Its objects need the context that made them current when they are deleted. */
    struct GlTriangle
    {
        vkg::pipeline<vkg::kind::graphics> pipeline;
        vkg::Texture                       color;
        vkg::Target                        target;
    };

    auto make_gl() -> vkg::Result<GlTriangle>
    {
        auto vs = vkg::shader<vkg::Stage::vertex>::load(vkc::gles_of(spv("triangle.vert.glsl")));
        auto fs = vkg::shader<vkg::Stage::fragment>::load(vkc::gles_of(spv("triangle.frag.glsl")));
        if (!vs) return std::unexpected{ vs.error() };
        if (!fs) return std::unexpected{ fs.error() };
        auto pipeline = vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *vs, .fragment = *fs });
        auto color    = vkg::Texture::create({ .width = side, .height = side });
        if (!pipeline) return std::unexpected{ pipeline.error() };
        if (!color) return std::unexpected{ color.error() };
        auto target = vkg::Target::create(*color);
        if (!target) return std::unexpected{ target.error() };
        return GlTriangle{ .pipeline = std::move(*pipeline), .color = std::move(*color), .target = std::move(*target) };
    }

    auto draw_gl(const GlTriangle& triangle, float angle) -> vkg::Result<vkg::Readback>
    {
        glBindFramebuffer(GL_FRAMEBUFFER, triangle.target.id());   // plain GL beside vkg: only the clear needs it
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        auto drawn = vkg::use(triangle.pipeline).push(Push{ .angle = angle, .aspect = 1.0F }).into(triangle.target).draw(3);
        if (!drawn) return std::unexpected{ drawn.error() };
        return vkg::Readback::start(triangle.target, 0, 0, side, side);
    }

    /** GL's rows start at the bottom, the other way around from Vulkan's. */
    auto upright(std::span<const std::byte> bottom_up) -> Pixels
    {
        Pixels pixels(row * side);
        for (std::size_t y = 0; y < side; ++y)
            std::memcpy(std::span{ pixels }.subspan(y * row, row).data(), bottom_up.subspan((side - 1U - y) * row, row).data(), row);
        return pixels;
    }

    auto finished(std::string_view way, std::string thread, Clock::time_point since, Said<Pixels> pixels) -> vkl::Drawing
    {
        const std::chrono::duration<double, std::milli> took = Clock::now() - since;
        return { .way = way, .thread = std::move(thread), .pixels = pixels.value_or(Pixels{}), .ms = took.count(),
                 .error = pixels ? std::string{} : pixels.error() };
    }
}

namespace vkl
{
    struct ThreeWays::State
    {
        void add(Drawing drawing)
        {
            const owl::async::lock lock{ mutex };
            ready.push_back(std::move(drawing));
        }

        owl::async::mutex<std::jthread> mutex{ "the three ways' drawings" };
        std::vector<Drawing> ready OWL_GUARDED_BY(mutex);

        Said<VkTriangle>              vk = std::unexpected{ std::string{ "not made" } };
        std::optional<glesk::Context> context;   // vkg's, on the window's thread; declared before what lives in it
        Said<GlTriangle>              gl = std::unexpected{ std::string{ "not made" } };
        std::unique_ptr<glesk::GpuThread> worker;   // last: joined first, its done writes to 'ready'
        std::string                       no_worker;
    };

    ThreeWays::ThreeWays() : state_{ std::make_unique<State>() }
    {
        // One GLSL source, two results: the .spv for Vulkan and the .gles beside it
        const auto built = said(vkc::build(std::filesystem::path{ VKL_BENCH_SHADERS }, { .output = VKL_BENCH_SPV, .gles = true }));
        if (!built)
        {
            state_->vk        = std::unexpected{ built.error() };
            state_->gl        = std::unexpected{ built.error() };
            state_->no_worker = built.error();
            return;
        }
        state_->vk = make_vk();
        if (auto context = said(glesk::Context::create())) state_->context.emplace(std::move(*context));
        else state_->gl = std::unexpected{ context.error() };
        if (state_->context)
        {
            const auto here = said(state_->context->make_current());
            if (here) state_->gl = said(make_gl());
            else state_->gl = std::unexpected{ here.error() };
        }
        if (auto worker = said(glesk::GpuThread::create({ .name = "bench-gles" }))) state_->worker = std::move(*worker);
        else state_->no_worker = worker.error();
    }

    ThreeWays::~ThreeWays()
    {
        state_->worker.reset();
        if (!state_->context) return;
        const auto here = state_->context->make_current();   // GL deletes nothing without its context
        state_->gl      = std::unexpected{ std::string{ "closed" } };
    }

    void ThreeWays::draw(float angle)
    {
        const std::string here = os::current_thread_name();
        {
            const auto since = Clock::now();
            state_->add(finished("vkl", here, since, state_->vk.and_then([angle](const VkTriangle& t) { return draw_vk(t, angle); })));
        }
        {
            const auto since = Clock::now();
            const auto drawn = state_->gl.and_then([this, angle](const GlTriangle& t) -> Said<Pixels> {
                const auto current = said(state_->context->make_current());   // put back at the end of the scope
                if (!current) return std::unexpected{ current.error() };
                return said(draw_gl(t, angle)).transform([](const vkg::Readback& r) { return upright(r.pixels()); });
            });
            state_->add(finished("vkg", here, since, drawn));
        }
        const auto since = Clock::now();
        if (!state_->worker)
        {
            state_->add(finished("glesk", {}, since, std::unexpected{ state_->no_worker }));
            return;
        }
        // This thread never waits: the worker makes the triangle, draws it and hands the pixels over in done
        const auto queued = said(state_->worker->submit(
            [angle] { return make_gl().and_then([angle](const GlTriangle& t) { return draw_gl(t, angle); }); },
            [state = state_.get(), since](glesk::Result<vkg::Readback> r) {
                state->add(finished("glesk", os::current_thread_name(), since,
                                    said(std::move(r)).transform([](const vkg::Readback& ready) { return upright(ready.pixels()); })));
            }));
        if (!queued) state_->add(finished("glesk", {}, since, std::unexpected{ queued.error() }));
    }

    auto ThreeWays::take() -> std::vector<Drawing>
    {
        const owl::async::lock lock{ state_->mutex };
        return std::exchange(state_->ready, {});
    }
}
