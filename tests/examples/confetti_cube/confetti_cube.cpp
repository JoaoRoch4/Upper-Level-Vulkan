// The drawing of OwlView's demo in Vulkan. There is no depth buffer, as in the app: the cube is
// convex, so the order of drawing does its work (CubeWorld::order).
#include "confetti_cube.hpp"
#include "../qml_cube/pictures.hpp"

#include <vkl/gpu_global.hpp>
#include <vkl/texture_factory.hpp>
#include <vkpipe/vkpipe.hpp>

#include <QFile>
#include <QMatrix4x4>
#include <QMetaObject>
#include <algorithm>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
    using owl::presentation::demo::CubeWorld;
    using owl::presentation::demo::Environment;
    using owl::presentation::demo::readHdr;
    using vkqt::Error;
    using vkqt::ErrorKind;
    using vkqt::Result;
    using vkshd::Stage;
    using Pipeline = vkl::ref_ptr<vkpipe::pipeline<vkpipe::kind::graphics>>;
    using Texture  = vkl::ref_ptr<vkl::GpuTexture>;
    using Vec4     = std::array<float, 4>;
    using Mat4     = std::array<float, 16>;
    using Scenery  = ConfettiCube::Scenery;

    // ───────────── what the shaders read (world.glsl) ─────────────

    /** World, laid out by std140. */
    struct World
    {
        struct Piece
        {
            Vec4 at;
            Vec4 turn;
            Vec4 color;
        };
        Mat4                                  clip_from_world;
        Mat4                                  clip_from_view;
        Mat4                                  world_from_cube;
        Mat4                                  view_from_world;
        Vec4                                  eye;
        Vec4                                  to_sun;
        Vec4                                  sunlight;
        std::array<Vec4, 9>                   wall;
        std::array<Piece, CubeWorld::kPieces> pieces;
    };
    static_assert(sizeof(World) == 448 + 48 * CubeWorld::kPieces);
    static_assert(sizeof(World) <= 16384);   // the least every driver takes (maxUniformBufferRange)

    /** piece.vert.glsl's Draw. */
    struct Draw
    {
        std::int32_t first;
        std::int32_t alone;   ///< 1 into the picture the glass bends
    };

    /** cube.vert.glsl's six faces of 11 by 11 quads. */
    constexpr std::uint32_t cube_vertices = 6 * 11 * 11 * 6;
    constexpr std::uint32_t quad_vertices = 6;

    /** The numbers of one frame. */
    struct Frame
    {
        World         world{};
        std::uint32_t behind = 0;   ///< So many pieces are drawn before the cube
        Place         place  = Place::Day;
        bool          glass  = true;
    };

    [[nodiscard]] auto vec4(const QVector3D& xyz, float w) -> Vec4 { return { xyz.x(), xyz.y(), xyz.z(), w }; }

    [[nodiscard]] auto mat4(const QMatrix4x4& from) -> Mat4
    {
        Mat4 to{};
        std::ranges::copy_n(from.constData(), 16, to.begin());
        return to;
    }

    /** Of the picture of the confetti behind the cube. */
    constexpr vk::Format behind_format = vk::Format::eR8G8B8A8Unorm;

    /** Vulkan's y goes down. The depth goes too: what is behind the eye is cut by its w. */
    [[nodiscard]] auto clip_from_view() -> QMatrix4x4
    {
        QMatrix4x4 clip;
        clip.scale(1, -1, 0);
        return clip;
    }

    [[nodiscard]] auto frame_of(const CubeWorld& world, const Environment& light, const QSizeF& size, Place place, bool glass) -> Frame
    {
        QMatrix4x4 world_from_cube;
        world_from_cube.rotate(world.turned());
        const CubeWorld::Order order = world.order();

        Frame  frame{ .behind = static_cast<std::uint32_t>(order.behind), .place = place, .glass = glass };
        World& to          = frame.world;
        to.clip_from_view  = mat4(clip_from_view());
        to.clip_from_world = mat4(clip_from_view() * world.clipFromWorld());
        to.world_from_cube = mat4(world_from_cube);
        to.view_from_world = mat4(world.clipFromWorld());
        to.eye             = vec4(world.eye(), static_cast<float>(size.width() / size.height()));
        to.to_sun          = vec4(light.to_sun, 1);   // the item's opacity is Qt's business here
        to.sunlight        = vec4(light.sunlight, glass ? 1.0F : 0.0F);
        std::ranges::transform(light.wall, to.wall.begin(), [](const QVector3D& term) { return vec4(term, 0); });
        std::ranges::transform(order.pieces, to.pieces.begin(), [&](std::uint16_t which) {
            const CubeWorld::Piece& piece = world.pieces()[which];
            return World::Piece{ .at    = vec4(piece.at, piece.size * piece.shown()),
                                 .turn  = { piece.turn.x(), piece.turn.y(), piece.turn.z(), piece.turn.scalar() },
                                 .color = vec4(piece.color, piece.round ? 1.0F : 0.0F) };
        });
        return frame;
    }

    // ───────────── from the disk, on the reader's thread ─────────────

    /** How bright a white wall in its sun is: the same as the app's. */
    struct Source
    {
        std::string_view file;
        float            exposed;
    };
    constexpr std::array sources{ Source{ .file = "simons_town_rocks.hdr", .exposed = 4.4F },
                                  Source{ .file = "golden_bay.hdr", .exposed = 1.6F } };

    [[nodiscard]] auto read_place(const Source& source) -> std::expected<Environment, std::string>
    {
        QFile file{ QString::fromStdString(std::format(":/confetti/textures/{}", source.file)) };
        if (!file.open(QIODevice::ReadOnly)) return std::unexpected{ std::format("no {}", source.file) };
        const QByteArray bytes   = file.readAll();
        const auto       picture = readHdr(std::as_bytes(std::span{ bytes.constData(), static_cast<std::size_t>(bytes.size()) }));
        if (!picture) return std::unexpected{ std::format("{} isn't a whole Radiance picture", source.file) };
        auto light = Environment::of(*picture, source.exposed);
        if (!light) return std::unexpected{ std::format("{} isn't a picture of all directions", source.file) };
        return std::move(*light);
    }

    [[nodiscard]] auto read_scenery() -> std::expected<std::shared_ptr<const Scenery>, std::string>
    {
        auto stone = Pictures::load();
        if (!stone) return std::unexpected{ std::move(stone.error()) };
        auto scenery   = std::make_shared<Scenery>();
        scenery->stone = std::make_shared<const Pictures>(std::move(*stone));
        for (std::size_t i = 0; i < sources.size(); ++i)
        {
            auto light = read_place(sources.at(i));
            if (!light) return std::unexpected{ std::move(light.error()) };
            scenery->places.at(i) = std::move(*light);
        }
        return scenery;
    }

    // ───────────── to the GPU ─────────────

    [[nodiscard]] auto refused(std::string_view what, std::string_view why) -> Error
    {
        return Error{ .kind = ErrorKind::Vulkan, .message = std::format("{}: {}", what, why) };
    }

    /** Linear, for the colors too: the shaders decode them, as in GLES. */
    [[nodiscard]] auto upload(vkl::TextureFactory& factory, std::span<const vkl::TextureLevel> levels, std::string_view name) -> Result<Texture>
    {
        auto made = factory.from_levels(levels, vke::ColorSpace::Linear, name);
        if (!made) return std::unexpected{ refused(name, vke::to_string(made.error())) };
        return std::move(*made);
    }

    [[nodiscard]] auto texture(vkl::TextureFactory& factory, const Pyramid& pyramid, std::string_view name) -> Result<Texture>
    {
        std::vector<vkl::TextureLevel> levels;
        levels.reserve(pyramid.size());
        for (const Picture& picture : pyramid)
        {
            const auto bytes = std::span{ picture.texels.front().data(), picture.texels.size() * sizeof(Picture::Texel) };
            levels.push_back({ .pixels = bytes, .extent = vk::Extent2D{ picture.width, picture.height } });
        }
        return upload(factory, levels, name);
    }

    [[nodiscard]] auto texture(vkl::TextureFactory& factory, const Environment& light, std::string_view name) -> Result<Texture>
    {
        // The factory reads std::uint8_t, the app's pictures are std::byte
        std::vector<std::vector<std::uint8_t>> texels;
        std::vector<vkl::TextureLevel>         levels;
        texels.reserve(light.levels.size());
        levels.reserve(light.levels.size());
        for (const Environment::Level& level : light.levels)
        {
            auto& copy = texels.emplace_back(level.bytes.size());
            std::ranges::transform(level.bytes, copy.begin(), [](std::byte value) { return std::to_integer<std::uint8_t>(value); });
            levels.push_back({ .pixels = copy, .extent = vk::Extent2D{ static_cast<std::uint32_t>(level.width), static_cast<std::uint32_t>(level.height) } });
        }
        return upload(factory, levels, name);
    }

    [[nodiscard]] auto make_pipeline(const std::string& name, const vkqt::Surface& surface, vk::CullModeFlags cull = {},
                                     const std::string& shape = {}) -> Result<Pipeline>
    {
        const std::filesystem::path folder{ VKL_CONFETTI_SOURCES };
        const vkc::BuildDesc        build{ .output = std::filesystem::path{ VKL_CONFETTI_SPV } };
        auto vertex = vkshd::shader<Stage::vertex>::compile(folder / ((shape.empty() ? name : shape) + ".vert.glsl"), build);
        if (!vertex) return std::unexpected{ std::move(vertex.error()) };
        auto fragment = vkshd::shader<Stage::fragment>::compile(folder / (name + ".frag.glsl"), build);
        if (!fragment) return std::unexpected{ std::move(fragment.error()) };
        return vkpipe::pipeline<vkpipe::kind::graphics>::create({
            .vertex   = std::move(*vertex),
            .fragment = std::move(*fragment),
            .colors   = { surface.format },
            .state    = { .cull = cull, .blend = true, .premultiplied = true, .samples = surface.samples },
            .name     = "confetti " + name,
        });
    }

    struct Pipelines
    {
        Pipeline ground;
        Pipeline piece;
        Pipeline alone;   ///< The confetti by itself, for the glass: one sample a pixel
        Pipeline cube;
        Pipeline glass;
        Pipeline shadow;
    };

    [[nodiscard]] auto make_pipelines(const vkqt::Surface& surface) -> Result<Pipelines>
    {
        auto ground = make_pipeline("ground", surface);
        if (!ground) return std::unexpected{ std::move(ground.error()) };
        auto piece = make_pipeline("piece", surface);
        if (!piece) return std::unexpected{ std::move(piece.error()) };
        auto cube = make_pipeline("cube", surface, vk::CullModeFlagBits::eBack);
        if (!cube) return std::unexpected{ std::move(cube.error()) };
        auto alone = make_pipeline("piece", { .format = behind_format, .samples = vk::SampleCountFlagBits::e1 });
        if (!alone) return std::unexpected{ std::move(alone.error()) };
        auto glass = make_pipeline("glass", surface, vk::CullModeFlagBits::eBack, "cube");   // the stone's shape
        if (!glass) return std::unexpected{ std::move(glass.error()) };
        auto shadow = make_pipeline("shadow", surface);
        if (!shadow) return std::unexpected{ std::move(shadow.error()) };
        return Pipelines{ .ground = std::move(*ground), .piece = std::move(*piece), .alone = std::move(*alone),
                          .cube = std::move(*cube), .glass = std::move(*glass), .shadow = std::move(*shadow) };
    }

    struct Maps
    {
        Texture                color;
        Texture                normal;
        Texture                arm;
        std::array<Texture, 2> places;   ///< By Place: both stay, so changing it waits for nothing
        vk::UniqueSampler      sampler;
    };

    [[nodiscard]] auto make_maps(const Scenery& scenery) -> Result<Maps>
    {
        auto factory = vkl::TextureFactory::create(vkl::global::alloc);
        if (!factory) return std::unexpected{ refused("texture uploads", vk::to_string(factory.error())) };
        auto color = texture(*factory, scenery.stone->color, "stone color");
        if (!color) return std::unexpected{ std::move(color.error()) };
        auto normal = texture(*factory, scenery.stone->normal, "stone normal");
        if (!normal) return std::unexpected{ std::move(normal.error()) };
        auto arm = texture(*factory, scenery.stone->arm, "stone arm");
        if (!arm) return std::unexpected{ std::move(arm.error()) };
        auto day = texture(*factory, scenery.places[0], "place by day");
        if (!day) return std::unexpected{ std::move(day.error()) };
        auto night = texture(*factory, scenery.places[1], "place by night");
        if (!night) return std::unexpected{ std::move(night.error()) };

        const auto info = vk::SamplerCreateInfo{}
                              .setMagFilter(vk::Filter::eLinear)
                              .setMinFilter(vk::Filter::eLinear)
                              .setMipmapMode(vk::SamplerMipmapMode::eLinear)
                              .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
                              .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
                              .setMaxLod(vk::LodClampNone);
        auto [result, sampler] = vkl::global::gpu->device().createSamplerUnique(info);
        if (result != vk::Result::eSuccess) return std::unexpected{ refused("vkCreateSampler", vk::to_string(result)) };
        return Maps{ .color   = std::move(*color),
                     .normal  = std::move(*normal),
                     .arm     = std::move(*arm),
                     .places  = { std::move(*day), std::move(*night) },
                     .sampler = std::move(sampler) };
    }

    /** An image and its view: drawn into, then read. */
    class Behind : public vkl::RefCounted<Behind>
    {
    public:
        class Key { Key() = default; friend class Behind; };

        Behind(Key, vkl::ref_ptr<vkl::GpuImage> image, vk::UniqueImageView view, vk::Extent2D extent) noexcept
            : image_{ std::move(image) }
            , view_{ std::move(view) }
            , extent_{ extent }
        {
        }

        [[nodiscard]] static auto create(vk::Extent2D extent) -> Result<vkl::ref_ptr<Behind>>
        {
            auto image = vkl::global::alloc->create_image({ .extent = extent,
                                                            .format = behind_format,
                                                            .usage  = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
                                                            .name   = "confetti behind the glass" });
            if (!image) return std::unexpected{ refused("the glass's picture", vk::to_string(image.error())) };
            const auto info = vk::ImageViewCreateInfo{}
                                  .setImage((*image)->image())
                                  .setViewType(vk::ImageViewType::e2D)
                                  .setFormat(behind_format)
                                  .setSubresourceRange(vkl::color_range);
            auto [result, view] = vkl::global::gpu->device().createImageViewUnique(info);
            if (result != vk::Result::eSuccess) return std::unexpected{ refused("vkCreateImageView", vk::to_string(result)) };
            return vkl::make_ref<Behind>(Key{}, std::move(*image), std::move(view), extent);
        }

        [[nodiscard]] auto state() -> vkl::ImageState& { return image_->state(); }
        [[nodiscard]] auto view() const -> vk::ImageView { return *view_; }
        [[nodiscard]] auto extent() const -> vk::Extent2D { return extent_; }

    private:
        vkl::ref_ptr<vkl::GpuImage> image_;
        vk::UniqueImageView         view_;    // after image_: destroyed before it
        vk::Extent2D                extent_;
    };

    class ConfettiPainter final : public vkqt::Painter
    {
    public:
        explicit ConfettiPainter(Pipelines pipelines) : pipelines_{ std::move(pipelines) } {}

        void set(Frame frame, std::shared_ptr<const Scenery> scenery)
        {
            frame_   = frame;
            scenery_ = std::move(scenery);
        }

        auto prepare(vkl::Cmd cmd, const vkqt::Canvas& canvas) -> Result<void> override
        {
            if (!scenery_) return {};   // still being read
            if (!maps_)
            {
                auto maps = make_maps(*scenery_);
                if (!maps) return std::unexpected{ std::move(maps.error()) };
                maps_.emplace(std::move(*maps));
            }

            // A buffer for each frame: the GPU may still be reading the one before
            auto world = vkl::global::alloc->create_buffer({ .size   = sizeof(World),
                                                             .usage  = vk::BufferUsageFlagBits::eUniformBuffer,
                                                             .memory = vke::Memory::Upload,
                                                             .name   = "confetti world" });
            if (!world) return std::unexpected{ refused("the frame's numbers", vk::to_string(world.error())) };
            std::ranges::copy(std::as_bytes(std::span{ &frame_.world, 1 }), (*world)->mapped().begin());
            cmd.keep(*world);
            world_ = std::move(*world);
            return frame_.glass ? draw_behind(cmd, canvas) : Result<void>{};
        }

        auto paint(vkl::Cmd cmd, const vkqt::Canvas& canvas) -> Result<void> override
        {
            if (!scenery_) return {};

            const auto read = vkl::Layout::eShaderRead;
            const auto with = [&](const Pipeline& pipeline) {
                auto bound = vkpipe::use(cmd, *pipeline);
                bound.bind("world", world_).viewport(canvas.extent);
                return bound;
            };
            const auto map    = [&](const Texture& texture) { return texture->view(); };
            const auto pieces = [&](std::uint32_t first, std::uint32_t count) -> Result<void> {
                if (count == 0) return {};
                return with(pipelines_.piece).push(Draw{ .first = static_cast<std::int32_t>(first), .alone = 0 }).draw(quad_vertices, count);
            };
            constexpr std::uint32_t all = CubeWorld::kPieces;

            const vk::ImageView place   = map(maps_->places.at(static_cast<std::size_t>(frame_.place)));
            const vk::Sampler   sampler = *maps_->sampler;
            return with(pipelines_.ground).bind("place_map", place, read, sampler).draw(quad_vertices)
                .and_then([&] { return pieces(0, frame_.behind); })
                .and_then([&]() -> Result<void> {
                    if (frame_.glass)
                        return with(pipelines_.glass)
                            .bind("place_map", place, read, sampler)
                            .bind("behind_map", behind_->view(), read, sampler)
                            .draw(cube_vertices);
                    return with(pipelines_.cube)
                        .bind("color_map", map(maps_->color), read, sampler)
                        .bind("normal_map", map(maps_->normal), read, sampler)
                        .bind("arm_map", map(maps_->arm), read, sampler)
                        .bind("place_map", place, read, sampler)
                        .draw(cube_vertices);
                })
                .and_then([&] { return with(pipelines_.shadow).draw(quad_vertices, all); })
                .and_then([&] { return pieces(frame_.behind, all - frame_.behind); });
        }

    private:
        /** The confetti behind the cube, alone, for the glass to bend: half the pixels are enough. */
        auto draw_behind(vkl::Cmd cmd, const vkqt::Canvas& canvas) -> Result<void>
        {
            const vk::Extent2D extent{ std::max(canvas.extent.width / 2, 1U), std::max(canvas.extent.height / 2, 1U) };
            if (!behind_ || behind_->extent() != extent)
            {
                auto made = Behind::create(extent);
                if (!made) return std::unexpected{ std::move(made.error()) };
                behind_ = std::move(*made);   // the frames before keep the old one
            }
            cmd.keep(behind_);
            cmd.use(behind_->state(), vke::Use::ColorTarget);
            Result<void> drawn;
            {
                const auto pass = cmd.render({ .view = behind_->view(), .extent = extent, .clear = vk::ClearColorValue{ 0.0F, 0.0F, 0.0F, 0.0F } });
                if (frame_.behind > 0)
                    drawn = vkpipe::use(cmd, *pipelines_.alone).bind("world", world_).viewport(extent)
                                .push(Draw{ .first = 0, .alone = 1 }).draw(quad_vertices, frame_.behind);
            }
            cmd.use(behind_->state(), vke::Use::ShaderRead);
            return drawn;
        }

        Pipelines                      pipelines_;
        vkl::ref_ptr<vkl::GpuBuffer>   world_;    ///< This frame's
        vkl::ref_ptr<Behind>           behind_;
        std::optional<Maps>            maps_;
        Frame                          frame_;
        std::shared_ptr<const Scenery> scenery_;
    };
}

// The seed is fixed: the test's pictures are the same every time
ConfettiCube::ConfettiCube(QQuickItem* parent)
    : vkqt::Item{ parent }
    , world_{ 20261225 }
    , place_{ Place::Day }
    , reader_{ owl::async::thread<std::jthread>::create("scenery", [this] {
          QMetaObject::invokeMethod(this, [this, read = read_scenery()] {
              if (read) scenery_ = *read;
              else broken_ = QString::fromStdString(read.error());
              update();
              Q_EMIT readyChanged();
          }, Qt::QueuedConnection);
      }) }
{
}

void ConfettiCube::setNight(bool night)
{
    if (night == this->night()) return;
    place_ = night ? Place::Night : Place::Day;
    update();
    Q_EMIT nightChanged();
}

void ConfettiCube::setGlass(bool glass)
{
    if (glass == glass_) return;
    glass_ = glass;
    update();
    Q_EMIT glassChanged();
}

void ConfettiCube::advance(qreal seconds)
{
    world_.step(static_cast<float>(seconds));
    update();
}

void ConfettiCube::grab() { world_.grab(); }

void ConfettiCube::letGo() { world_.letGo(); }

void ConfettiCube::turnBy(qreal x, qreal y) { world_.turnBy({ x, y }); }

void ConfettiCube::pinchBy(qreal scale, qreal degrees)
{
    world_.pinchBy(scale, degrees);
    update();   // closer at once, with time standing still too
}

void ConfettiCube::geometryChange(const QRectF& now, const QRectF& before)
{
    world_.setView(now.size());
    vkqt::Item::geometryChange(now, before);
}

auto ConfettiCube::make_painter(const vkqt::Surface& surface) -> vkqt::Result<std::unique_ptr<vkqt::Painter>>
{
    auto pipelines = make_pipelines(surface);
    if (!pipelines) return std::unexpected{ std::move(pipelines.error()) };
    return std::make_unique<ConfettiPainter>(std::move(*pipelines));
}

void ConfettiCube::sync(vkqt::Painter& painter)
{
    if (!scenery_) return;
    const Environment& light = scenery_->places.at(static_cast<std::size_t>(place_));
    static_cast<ConfettiPainter&>(painter).set(frame_of(world_, light, size(), place_, glass_), scenery_);   // make_painter() gave it
}
