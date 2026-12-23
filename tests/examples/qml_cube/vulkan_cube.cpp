// The cube's drawing in Vulkan: a vkqt::Painter. It doesn't know whether a Qt
// Quick item or a plain window shows what it draws.
#include "vulkan_cube.hpp"
#include "pictures.hpp"

#include <vkl/gpu_global.hpp>
#include <vkl/texture_factory.hpp>
#include <vkpipe/vkpipe.hpp>

#include <QtNumeric>
#include <array>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
    using vkqt::Error;
    using vkqt::ErrorKind;
    using vkqt::Result;
    using vkshd::Stage;
    using Pipeline = vkl::ref_ptr<vkpipe::pipeline<vkpipe::kind::graphics>>;
    using Texture  = vkl::ref_ptr<vkl::GpuTexture>;

    /** The rock's maps on the GPU, and how they are read. */
    struct Rock
    {
        Texture           color;
        Texture           normal;
        Texture           arm;
        vk::UniqueSampler sampler;
    };

    [[nodiscard]] auto refused(std::string_view what, std::string_view why) -> Error
    {
        return Error{ .kind = ErrorKind::Vulkan, .message = std::format("{}: {}", what, why) };
    }

    /** Linear, for the colors too: the shader decodes sRGB itself, because GLES hands it the bytes as they are. */
    [[nodiscard]] auto texture(vkl::TextureFactory& factory, const Pyramid& pyramid, std::string_view name) -> Result<Texture>
    {
        std::vector<vkl::TextureLevel> levels;
        levels.reserve(pyramid.size());
        for (const Picture& picture : pyramid)
        {
            const auto bytes = std::span{ picture.texels.front().data(), picture.texels.size() * sizeof(Picture::Texel) };
            levels.push_back({ .pixels = bytes, .extent = vk::Extent2D{ picture.width, picture.height } });
        }
        auto made = factory.from_levels(levels, vke::ColorSpace::Linear, name);
        if (!made) return std::unexpected{ refused(name, vke::to_string(made.error())) };
        return std::move(*made);
    }

    [[nodiscard]] auto make_rock() -> Result<Rock>
    {
        const auto pictures = Pictures::load();
        if (!pictures) return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = pictures.error() } };
        auto factory = vkl::TextureFactory::create(vkl::global::alloc);
        if (!factory) return std::unexpected{ refused("texture uploads", vk::to_string(factory.error())) };

        auto color = texture(*factory, pictures->color, "rock color");
        if (!color) return std::unexpected{ std::move(color.error()) };
        auto normal = texture(*factory, pictures->normal, "rock normal");
        if (!normal) return std::unexpected{ std::move(normal.error()) };
        auto arm = texture(*factory, pictures->arm, "rock arm");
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
        if (result != vk::Result::eSuccess) return std::unexpected{ refused("vkCreateSampler", vk::to_string(result)) };
        return Rock{ .color = std::move(*color), .normal = std::move(*normal), .arm = std::move(*arm), .sampler = std::move(sampler) };
    }

    /** The pipeline of name.vert.glsl and name.frag.glsl, compiled only if they changed. */
    [[nodiscard]] auto make_pipeline(const std::string& name, const vkqt::Surface& surface, vk::CullModeFlags cull = {}) -> Result<Pipeline>
    {
        const std::filesystem::path sources{ VKL_CUBE_SOURCES };
        const vkc::BuildDesc        build{ .output = std::filesystem::path{ VKL_CUBE_SPV } };
        auto vertex = vkshd::shader<Stage::vertex>::compile(sources / (name + ".vert.glsl"), build);
        if (!vertex) return std::unexpected{ std::move(vertex.error()) };
        auto fragment = vkshd::shader<Stage::fragment>::compile(sources / (name + ".frag.glsl"), build);
        if (!fragment) return std::unexpected{ std::move(fragment.error()) };
        return vkpipe::pipeline<vkpipe::kind::graphics>::create({
            .vertex   = std::move(*vertex),
            .fragment = std::move(*fragment),
            .colors   = { surface.format },
            .state    = { .cull = cull, .blend = true, .premultiplied = true, .samples = surface.samples },
            .name     = name,
        });
    }

    class CubePainter final : public vkqt::Painter
    {
    public:
        CubePainter(Pipeline room, Pipeline cube, Pipeline lamp, Rock rock)
            : room_{ std::move(room) }
            , cube_{ std::move(cube) }
            , lamp_{ std::move(lamp) }
            , rock_{ std::move(rock) }
            , pose_{}
        {
        }

        void set(const Pose& pose) { pose_ = pose; }

        auto paint(vkl::Cmd cmd, const vkqt::Canvas& canvas) -> Result<void> override
        {
            const QSizeF size{ static_cast<qreal>(canvas.extent.width), static_cast<qreal>(canvas.extent.height) };
            const Scene  scene = compose(size, filling(size), pose_, 1);   // the item's opacity is Qt's business here

            const auto read = vkl::Layout::eShaderRead;
            return vkpipe::use(cmd, *room_).push(scene.room).viewport(canvas.extent).draw(6)
                .and_then([&] { return vkpipe::use(cmd, *lamp_).push(scene.glow_under).viewport(canvas.extent).draw(6); })
                .and_then([&] {
                    return vkpipe::use(cmd, *cube_)
                        .bind("color_map", rock_.color->view(), read, *rock_.sampler)
                        .bind("normal_map", rock_.normal->view(), read, *rock_.sampler)
                        .bind("arm_map", rock_.arm->view(), read, *rock_.sampler)
                        .push(scene.cube).viewport(canvas.extent).draw(36);
                })
                .and_then([&] { return vkpipe::use(cmd, *lamp_).push(scene.glow_over).viewport(canvas.extent).draw(6); });
        }

    private:
        Pipeline room_;
        Pipeline cube_;
        Pipeline lamp_;
        Rock     rock_;
        Pose     pose_;
    };

    [[nodiscard]] auto make_cube(const vkqt::Surface& surface) -> Result<std::unique_ptr<vkqt::Painter>>
    {
        auto room = make_pipeline("room", surface);
        if (!room) return std::unexpected{ std::move(room.error()) };
        auto cube = make_pipeline("cube", surface, vk::CullModeFlagBits::eBack);
        if (!cube) return std::unexpected{ std::move(cube.error()) };
        auto lamp = make_pipeline("lamp", surface);
        if (!lamp) return std::unexpected{ std::move(lamp.error()) };
        auto rock = make_rock();
        if (!rock) return std::unexpected{ std::move(rock.error()) };
        return std::make_unique<CubePainter>(std::move(*room), std::move(*cube), std::move(*lamp), std::move(*rock));
    }

    /** Both hosts only ever get back the painter that make_cube() gave them. */
    void hand_over(vkqt::Painter& painter, const Pose& pose) { static_cast<CubePainter&>(painter).set(pose); }
}

// ───────────── the Qt Quick item ─────────────

VulkanCube::VulkanCube(QQuickItem* parent) : vkqt::Item{ parent } {}

void VulkanCube::setAngle(qreal degrees)
{
    if (qFuzzyCompare(angle_ + 1, degrees + 1)) return;   // + 1: the comparison is meaningless around zero
    angle_ = degrees;
    update();
    Q_EMIT angleChanged();
}

void VulkanCube::setLightAngle(qreal degrees)
{
    if (qFuzzyCompare(light_angle_ + 1, degrees + 1)) return;
    light_angle_ = degrees;
    update();
    Q_EMIT lightAngleChanged();
}

auto VulkanCube::make_painter(const vkqt::Surface& surface) -> vkqt::Result<std::unique_ptr<vkqt::Painter>> { return make_cube(surface); }

void VulkanCube::sync(vkqt::Painter& painter)
{
    hand_over(painter, { .angle = static_cast<float>(angle_), .light_angle = static_cast<float>(light_angle_) });
}

// ───────────── the window without QML ─────────────

CubeWindow::CubeWindow(vkqt::Instance& instance)
    : vkqt::Window{ instance }
    , pose_{}
{
}

void CubeWindow::set(const Pose& pose)
{
    pose_ = pose;
    requestUpdate();
}

auto CubeWindow::make_painter(const vkqt::Surface& surface) -> vkqt::Result<std::unique_ptr<vkqt::Painter>> { return make_cube(surface); }

void CubeWindow::sync(vkqt::Painter& painter) { hand_over(painter, pose_); }
