// The same rock cube in a Wayland window made by SDL3 alone, drawn in Vulkan by
// the vkl: a Presenter for the window, the vkpipe for the drawing.
#include "stone.hpp"
#include "window.hpp"

#include <owl/sdl/vulkan.h>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/loader.hpp>
#include <vkl/presenter.hpp>
#include <vkl/texture_factory.hpp>
#include <vkl/vk_meta.hpp>
#include <vkpipe/vkpipe.hpp>

#include <bit>
#include <cstring>
#include <filesystem>
#include <format>
#include <utility>
#include <vector>

namespace
{
    using owl::sdl::Picture;
    using vkshd::Stage;
    using Pipeline = vkl::ref_ptr<vkpipe::pipeline<vkpipe::kind::graphics>>;
    using Texture  = vkl::ref_ptr<vkl::GpuTexture>;
    template <typename T>
    using Made = std::expected<T, std::string>;

    constexpr vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e4;

    struct Rock
    {
        Texture           color;
        Texture           normal;
        Texture           arm;
        vk::UniqueSampler sampler;
    };

    struct Stock
    {
        Pipeline room;
        Pipeline cube;
        Pipeline lamp;
        Rock     rock;
    };

    /** An image and the view it is drawn through. */
    struct Canvas
    {
        vkl::ref_ptr<vkl::GpuImage> image;
        vk::UniqueImageView         view;
    };

    /** The vkl's GPU, for as long as the painter lives. */
    class Gpu
    {
    public:
        Gpu() noexcept = default;
        ~Gpu() { vkl::global::shutdown(); }
        Gpu(const Gpu&)                    = delete;
        auto operator=(const Gpu&) -> Gpu& = delete;
    };

    [[nodiscard]] auto refused(std::string_view what, vk::Result why) -> std::unexpected<std::string>
    {
        return std::unexpected{ std::format("{}: {}", what, vk::to_string(why)) };
    }

    [[nodiscard]] constexpr auto extent_of(owl::sdl::Size size) -> vk::Extent2D
    {
        return { static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height) };
    }
    static_assert(extent_of({ 480, 420 }) == vk::Extent2D{ 480, 420 });

    /** Linear, for the colors too: the shader decodes sRGB itself, because GLES hands it the bytes as they are. */
    [[nodiscard]] auto texture(vkl::TextureFactory& factory, const Pyramid& pyramid, std::string_view name) -> Made<Texture>
    {
        std::vector<vkl::TextureLevel> levels;
        levels.reserve(pyramid.size());
        for (const Picture& picture : pyramid)
        {
            const auto bytes = std::span{ picture.texels.front().data(), picture.texels.size() * sizeof(Picture::Texel) };
            levels.push_back({ .pixels = bytes, .extent = extent_of(picture.size) });
        }
        auto made = factory.from_levels(levels, vke::ColorSpace::Linear, name);
        if (!made) return std::unexpected{ std::format("{}: {}", name, vke::to_string(made.error())) };
        return std::move(*made);
    }

    [[nodiscard]] auto make_rock() -> Made<Rock>
    {
        const auto stone = Stone::load();
        if (!stone) return std::unexpected{ stone.error() };
        auto factory = vkl::TextureFactory::create(vkl::global::alloc);
        if (!factory) return refused("texture uploads", factory.error());

        auto color = texture(*factory, stone->color, "rock color");
        if (!color) return std::unexpected{ std::move(color.error()) };
        auto normal = texture(*factory, stone->normal, "rock normal");
        if (!normal) return std::unexpected{ std::move(normal.error()) };
        auto arm = texture(*factory, stone->arm, "rock arm");
        if (!arm) return std::unexpected{ std::move(arm.error()) };

        // As vkg reads its textures: linear between texels and between levels
        const auto info = vk::SamplerCreateInfo{}
                              .setMagFilter(vk::Filter::eLinear)
                              .setMinFilter(vk::Filter::eLinear)
                              .setMipmapMode(vk::SamplerMipmapMode::eLinear)
                              .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
                              .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
                              .setMaxLod(vk::LodClampNone);
        auto [result, sampler] = vkl::global::gpu->device().createSamplerUnique(info);
        if (result != vk::Result::eSuccess) return refused("vkCreateSampler", result);
        return Rock{ .color = std::move(*color), .normal = std::move(*normal), .arm = std::move(*arm), .sampler = std::move(sampler) };
    }

    /** The pipeline of name.vert.glsl and name.frag.glsl, compiled only if they changed. */
    [[nodiscard]] auto make_pipeline(const std::string& name, vk::Format format, vk::CullModeFlags cull = {}) -> Made<Pipeline>
    {
        const std::filesystem::path sources{ VKL_CUBE_SOURCES };
        const vkc::BuildDesc        build{ .output = std::filesystem::path{ VKL_CUBE_SPV } };
        auto vertex = vkshd::shader<Stage::vertex>::compile(sources / (name + ".vert.glsl"), build);
        if (!vertex) return std::unexpected{ vertex.error().report() };
        auto fragment = vkshd::shader<Stage::fragment>::compile(sources / (name + ".frag.glsl"), build);
        if (!fragment) return std::unexpected{ fragment.error().report() };
        auto pipeline = vkpipe::pipeline<vkpipe::kind::graphics>::create({
            .vertex   = std::move(*vertex),
            .fragment = std::move(*fragment),
            .colors   = { format },
            .state    = { .cull = cull, .blend = true, .premultiplied = true, .samples = samples },
            .name     = name,
        });
        if (!pipeline) return std::unexpected{ pipeline.error().report() };
        return std::move(*pipeline);
    }

    [[nodiscard]] auto make_stock(vk::Format format) -> Made<Stock>
    {
        auto room = make_pipeline("room", format);
        if (!room) return std::unexpected{ std::move(room.error()) };
        auto cube = make_pipeline("cube", format, vk::CullModeFlagBits::eBack);
        if (!cube) return std::unexpected{ std::move(cube.error()) };
        auto lamp = make_pipeline("lamp", format);
        if (!lamp) return std::unexpected{ std::move(lamp.error()) };
        auto rock = make_rock();
        if (!rock) return std::unexpected{ std::move(rock.error()) };
        return Stock{ .room = std::move(*room), .cube = std::move(*cube), .lamp = std::move(*lamp), .rock = std::move(*rock) };
    }

    [[nodiscard]] auto make_canvas(vkl::ImageDesc desc) -> Made<Canvas>
    {
        const vk::Format format = desc.format;
        auto             image  = vkl::global::alloc->create_image(desc);
        if (!image) return refused("vkCreateImage", image.error());
        auto [result, view] = vkl::global::gpu->device().createImageViewUnique(
            vk::ImageViewCreateInfo{ {}, (*image)->image(), vk::ImageViewType::e2D, format, {}, vkl::color_range });
        if (result != vk::Result::eSuccess) return refused("vkCreateImageView", result);
        return Canvas{ .image = std::move(*image), .view = std::move(view) };
    }

    class VulkanPainter
    {
    public:
        static constexpr std::string_view api = "Vulkan";
        static constexpr owl::sdl::Vulkan graphics{};

        // Only start() makes one: the members come in the order they depend on each other
        VulkanPainter(owl::sdl::VulkanLoader loader, std::unique_ptr<Gpu> gpu) noexcept
            : loader_{ std::move(loader) }
            , gpu_{ std::move(gpu) }
        {
        }

        ~VulkanPainter() { static_cast<void>(vkl::global::gpu->wait_idle()); }
        VulkanPainter(const VulkanPainter&)                    = delete;
        auto operator=(const VulkanPainter&) -> VulkanPainter& = delete;

        [[nodiscard]] static auto start(owl::sdl::Window& window) -> Made<std::unique_ptr<VulkanPainter>>
        {
            auto loader = owl::sdl::VulkanLoader::load();
            if (!loader) return std::unexpected{ loader.error().text() };
            // SDL hands out a plain function pointer; the loader's entry point has this type
            if (const auto ready = vkl::loader::init(std::bit_cast<PFN_vkGetInstanceProcAddr>(loader->instance_proc())); !ready)
                return std::unexpected{ std::string{ "the Vulkan loader has no entry points" } };

            const auto extensions = loader->instance_extensions();
            const auto made       = vkl::global::init(vkl::GpuFactory{}.app_name("vkl sdl cube").presentation(
                { extensions.data(), static_cast<std::uint32_t>(extensions.size()) }));
            if (!made) return std::unexpected{ std::format("no Vulkan GPU: {}", vke::to_string(made.error())) };
            auto painter = std::make_unique<VulkanPainter>(std::move(*loader), std::make_unique<Gpu>());

            const auto surface = owl::sdl::create_surface(window, vkl::c(vkl::global::gpu->instance()));
            if (!surface) return std::unexpected{ surface.error().text() };
            auto presenter = vkl::Presenter::create(
                vkl::global::gpu, { .surface = vk::SurfaceKHR{ *surface },
                                    .extent  = extent_of(window.pixels()),
                                    .mode    = vke::PresentMode::Fifo,   // no picture the screen wouldn't show
                                    .encoded = true });
            if (!presenter) return refused("the swapchain", presenter.error());
            painter->presenter_ = std::move(*presenter);

            auto stock = make_stock(painter->presenter_->format());
            if (!stock) return std::unexpected{ std::move(stock.error()) };
            painter->stock_.emplace(std::move(*stock));
            return painter;
        }

        [[nodiscard]] auto driver() const -> std::string
        {
            const auto props = vkl::global::gpu->gpu().getProperties();
            return std::format("{} | Vulkan {}", std::string_view{ props.deviceName.data() }, vkl::version(vkl::global::gpu->api()));
        }

        [[nodiscard]] auto draw(owl::sdl::Size size, const Pose& pose) -> Outcome
        {
            auto frame = presenter_->begin(extent_of(size));
            if (!frame) return {};   // no swapchain to draw in yet: the next frame tries again
            // The swapchain's own size: the compositor has the last word on it
            const vk::Extent2D extent = frame->extent();
            if (const auto fits = fit_samples(extent); !fits) return fits;

            vkl::Cmd cmd = frame->cmd();
            cmd.use(frame->target(), vke::Use::ColorTarget);
            const auto painted = paint(cmd, extent, frame->view(), pose);
            presenter_->present(std::move(*frame));
            return painted;
        }

        [[nodiscard]] auto capture(owl::sdl::Size size, const Pose& pose) -> Made<Picture>
        {
            const vk::Extent2D extent = extent_of(size);
            const vk::Format   format = presenter_->format();
            if (const auto fits = fit_samples(extent); !fits) return std::unexpected{ fits.error() };
            // Not the swapchain's image: that one can't be copied from
            auto shot = make_canvas({ .extent = extent,
                                      .format = format,
                                      .usage  = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                                      .name   = "cube shot" });
            if (!shot) return std::unexpected{ std::move(shot.error()) };
            Picture    picture{ .size = size, .texels = std::vector<Picture::Texel>(std::size_t{ extent.width } * extent.height) };
            const auto bytes    = picture.texels.size() * sizeof(Picture::Texel);
            auto       readback = vkl::global::alloc->create_buffer(
                { .size = bytes, .usage = vkl::BufferUsage::eTransferDst, .memory = vke::Memory::Readback, .name = "cube readback" });
            if (!readback) return refused("vkCreateBuffer", readback.error());

            vkl::CmdBuffer cmd;
            cmd.use(shot->image->state(), vke::Use::ColorTarget);
            if (const auto painted = paint(cmd, extent, *shot->view, pose); !painted) return std::unexpected{ painted.error() };
            cmd.use(shot->image->state(), vke::Use::CopySrc);
            cmd.copyImageToBuffer(shot->image->image(), vkl::Layout::eCopySrc, (*readback)->buffer(),
                                  vk::BufferImageCopy{ 0, 0, 0, vkl::color_layer, { 0, 0, 0 }, { extent.width, extent.height, 1 } });
            cmd.to_host();
            if (!std::move(cmd).run()) return std::unexpected{ std::string{ "the capture's commands failed" } };

            std::memcpy(picture.texels.data(), (*readback)->mapped().data(), bytes);
            if (format == vk::Format::eB8G8R8A8Unorm)
                for (auto& texel : picture.texels) std::swap(texel[0], texel[2]);
            return picture;
        }

        [[nodiscard]] static auto complaints() -> unsigned { return vkl::debug::stats().errors; }

    private:
        /** The 4 samples a pixel the frame is drawn in, at the window's size. */
        [[nodiscard]] auto fit_samples(vk::Extent2D extent) -> Outcome
        {
            if (many_ && many_->image->state().extent() == extent) return {};
            // The frames in flight still use the old one's view
            static_cast<void>(vkl::global::gpu->wait_idle());
            auto many = make_canvas({ .extent  = extent,
                                      .format  = presenter_->format(),
                                      .usage   = vk::ImageUsageFlagBits::eColorAttachment,
                                      .samples = samples,
                                      .name    = "cube samples" });
            if (!many) return std::unexpected{ std::move(many.error()) };
            many_.emplace(std::move(*many));
            return {};
        }

        /** Draws the frame and resolves it into that view, which is already a color target. */
        [[nodiscard]] auto paint(vkl::Cmd cmd, vk::Extent2D extent, vk::ImageView into, const Pose& pose) -> Outcome
        {
            const Scene scene = compose({ static_cast<int>(extent.width), static_cast<int>(extent.height) }, pose);
            const Rock& rock  = stock_->rock;
            const auto  map   = [&rock](auto& bound, std::string_view name, const Texture& texture) {
                bound.bind(name, texture->view(), vkl::Layout::eShaderRead, *rock.sampler);
            };
            const auto lamp = [&](const LampPush& glow) {
                return vkpipe::use(cmd, *stock_->lamp).push(glow).viewport(extent).draw(6);
            };

            cmd.use(many_->image->state(), vke::Use::ColorTarget);
            const auto pass = cmd.render({
                .view    = *many_->view,
                .extent  = extent,
                .clear   = vk::ClearColorValue{ background, background, background, 1.0F },
                .resolve = into,
            });
            return vkpipe::use(cmd, *stock_->room)
                .push(scene.room)
                .viewport(extent)
                .draw(6)
                .and_then([&] { return lamp(scene.glow_under); })
                .and_then([&] {
                    auto bound = vkpipe::use(cmd, *stock_->cube);
                    map(bound, "color_map", rock.color);
                    map(bound, "normal_map", rock.normal);
                    map(bound, "arm_map", rock.arm);
                    return bound.push(scene.cube).viewport(extent).draw(36);
                })
                .and_then([&] { return lamp(scene.glow_over); })
                .transform_error([](const auto& error) { return error.report(); });
        }

        owl::sdl::VulkanLoader       loader_;      // first: the last to go
        std::unique_ptr<Gpu>         gpu_;         // everything below dies before the GPU does
        vkl::ref_ptr<vkl::Presenter> presenter_;
        std::optional<Stock>         stock_;
        std::optional<Canvas>        many_;
    };
}

auto main(int argc, char** argv) -> int
{
    return cube::run<VulkanPainter>({ argv, static_cast<std::size_t>(argc) });
}
