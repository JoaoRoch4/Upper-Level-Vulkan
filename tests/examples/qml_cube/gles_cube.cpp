// The cube's drawing: a QSGRenderNode, which puts GLES commands among the
// scene graph's own (no texture in between). Runs on Qt's render thread, in
// Qt's context; only updatePaintNode() sees the item, with the GUI waiting.
#include "gles_cube.hpp"
#include "rock.hpp"

#include <vkg/vkg.hpp>

#include <QMatrix4x4>
#include <QOpenGLContext>
#include <QQuaternion>
#include <QQuickWindow>
#include <QSGRenderNode>
#include <QVector3D>
#include <QtMath>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace
{
    using Pipeline = vkg::pipeline<vkg::kind::graphics>;

    /** The GL objects: they live as long as the context. */
    struct Scene
    {
        Pipeline room;
        Pipeline cube;
        Pipeline lamp;
        Rock     rock;
    };

    // The shaders' push constants, byte for byte. Matrices column by column, as GLSL and QMatrix4x4 store them
    using Matrix = std::array<float, 16>;
    using Vector = std::array<float, 4>;

    struct RoomPush
    {
        Matrix clip_from_picture;
        Vector eye;    // in the room; last: the item's opacity
        Vector lamp;   // in the room
        Vector cube;   // a quaternion: x, y, z, w
        Vector picture;
    };

    struct CubePush
    {
        Matrix clip_from_cube;
        Vector lamp;   // in the cube's space; last: the item's opacity
        Vector eye;
        Vector up;
    };

    struct LampPush
    {
        Matrix clip_from_view;
        Vector lamp;   // in view space; last: the glow's radius
        Vector glow;
    };
    static_assert(sizeof(RoomPush) == 128 && std::is_trivially_copyable_v<RoomPush>);
    static_assert(sizeof(CubePush) == 112 && std::is_trivially_copyable_v<CubePush>);
    static_assert(sizeof(LampPush) == 96 && std::is_trivially_copyable_v<LampPush>);

    /** What the item hands over for one frame. */
    struct Frame
    {
        QSizeF size;         // the item's
        QSize  framebuffer;  // the window's, in pixels
        float  angle       = 0;
        float  light_angle = 0;
    };

    // The room's space: the cube's center is the origin, x right, y up, z out of the wall. View space is the
    // same with the room tipped forward, because the viewer looks at it from a little above. The cube goes
    // from -1 to 1: a corner is 1.73 from its center.
    constexpr float eye_distance = 13.5F;
    constexpr float eye_above    = 14.0F;   // degrees
    constexpr float lens_angle   = 32.0F;   // degrees, from one border of the picture to the other
    const QVector3D towards_sky  = QVector3D{ -0.4F, 1.0F, 0.5F }.normalized();
    const QVector3D orbit_center{ 0.0F, 2.3F, 0.6F };   // high: the shadow reaches the floor, and the lamp passes over the cube
    constexpr float lamp_orbit   = 3.0F;
    constexpr float glow_radius  = 0.75F;   // with the orbit, it stays inside the picture

    /** The context is Qt's, so Qt names its functions. */
    auto proc(const char* name) -> vkg::Proc
    {
        QOpenGLContext* const context = QOpenGLContext::currentContext();
        return context != nullptr ? context->getProcAddress(name) : nullptr;
    }

    /** The pipeline of name.vert.glsl and name.frag.glsl. */
    [[nodiscard]] auto make_pipeline(const std::string& name, vkg::DrawState state) -> vkg::Result<Pipeline>
    {
        const std::filesystem::path folder{ VKL_CUBE_GLES };
        auto vertex = vkg::shader<vkg::Stage::vertex>::load(folder / (name + ".vert.glsl.gles"));
        if (!vertex) return std::unexpected{ std::move(vertex.error()) };
        auto fragment = vkg::shader<vkg::Stage::fragment>::load(folder / (name + ".frag.glsl.gles"));
        if (!fragment) return std::unexpected{ std::move(fragment.error()) };
        return Pipeline::create({ .vertex = std::move(*vertex), .fragment = std::move(*fragment), .state = state, .name = name });
    }

    [[nodiscard]] auto make_scene() -> vkg::Result<Scene>
    {
        if (auto loaded = vkg::init(&proc); !loaded) return std::unexpected{ std::move(loaded.error()) };

        // No depth buffer: Qt Quick keeps its own there and asks nodes not to write to it. The order does
        // the job: the room is behind everything, and a cube without its back faces never covers itself.
        auto room = make_pipeline("room", { .blend = true });
        if (!room) return std::unexpected{ std::move(room.error()) };
        auto cube = make_pipeline("cube", { .cull = vkg::Cull::back, .blend = true });
        if (!cube) return std::unexpected{ std::move(cube.error()) };
        auto lamp = make_pipeline("lamp", { .blend = true });
        if (!lamp) return std::unexpected{ std::move(lamp.error()) };
        auto rock = Rock::load();
        if (!rock) return std::unexpected{ std::move(rock.error()) };
        return Scene{ .room = std::move(*room), .cube = std::move(*cube), .lamp = std::move(*lamp), .rock = std::move(*rock) };
    }

    [[nodiscard]] auto pushed(const QMatrix4x4& matrix) -> Matrix
    {
        Matrix columns{};
        std::ranges::copy_n(matrix.constData(), 16, columns.begin());
        return columns;
    }

    [[nodiscard]] auto pushed(const QVector3D& xyz, float w) -> Vector { return { xyz.x(), xyz.y(), xyz.z(), w }; }

    /** The square of the item that the picture takes, -1..1 in its own units. */
    [[nodiscard]] auto picture_side(const QSizeF& size) -> float { return static_cast<float>(std::min(size.width(), size.height())); }

    /** From the picture (x and y in -1..1, y up, before the division by w) to the clip space the shaders write. */
    [[nodiscard]] auto clip_from_picture(const QSizeF& size, const QMatrix4x4& qt_clip_from_item) -> QMatrix4x4
    {
        const auto width  = static_cast<float>(size.width());
        const auto height = static_cast<float>(size.height());
        const float side   = picture_side(size);

        // In the item's coordinates: centered, y down, as large as fits. The offsets multiply w (last column)
        const QMatrix4x4 item_from_picture{ side / 2, 0,         0, width / 2,
                                            0,        -side / 2, 0, height / 2,
                                            0,        0,         0, 0,
                                            0,        0,         0, 1 };
        // The shaders speak Vulkan's clip space, and vkc's translation turns it back into GL's
        const QMatrix4x4 vulkan_from_gl{ 1, 0,  0,    0,
                                         0, -1, 0,    0,
                                         0, 0,  0.5F, 0.5F,
                                         0, 0,  0,    1 };
        return vulkan_from_gl * qt_clip_from_item * item_from_picture;
    }

    [[nodiscard]] auto picture_from_view() -> QMatrix4x4
    {
        QMatrix4x4 lens;
        lens.perspective(lens_angle, 1.0F, 1.0F, 30.0F);
        lens.translate(0.0F, 0.0F, -eye_distance);
        return lens;
    }

    /** The lamp's place in the room: a circle above the cube, higher behind it than in front. */
    [[nodiscard]] auto lamp_at(float degrees) -> QVector3D
    {
        QMatrix4x4 orbit;
        orbit.translate(orbit_center);
        orbit.rotate(5.0F, 1.0F, 0.0F, 0.0F);
        orbit.rotate(-degrees, 0.0F, 1.0F, 0.0F);   // 0: right, 90: in front, 270: behind
        return orbit.map(QVector3D{ lamp_orbit, 0.0F, 0.0F });
    }

    class CubeNode final : public QSGRenderNode
    {
    public:
        ~CubeNode() override { releaseResources(); }

        void set(const Frame& frame) { frame_ = frame; }
        /** Empty until the first render(). */
        [[nodiscard]] auto driver() const -> const QString& { return driver_; }

        void render(const RenderState* state) override
        {
            if (!scene_ && !failed_) start();
            if (!scene_ || frame_.size.isEmpty()) return;

            // Qt leaves its own state behind; the clip of an ancestor (clip: true) comes as a scissor
            const QRect clip = state->scissorRect();
            glScissor(clip.x(), clip.y(), clip.width(), clip.height());
            (state->scissorEnabled() ? glEnable : glDisable)(GL_SCISSOR_TEST);
            glDisable(GL_STENCIL_TEST);

            const auto       opacity   = static_cast<float>(inheritedOpacity());
            const QMatrix4x4 clip_picture = clip_from_picture(frame_.size, *state->projectionMatrix() * *matrix());
            const QMatrix4x4 clip_view    = clip_picture * picture_from_view();
            const auto       tipped       = QQuaternion::fromAxisAndAngle(1.0F, 0.0F, 0.0F, eye_above);   // the view's room
            const QVector3D  eye          = tipped.conjugated().rotatedVector({ 0.0F, 0.0F, eye_distance });
            const QVector3D  lamp         = lamp_at(frame_.light_angle);
            const QVector3D  lamp_seen    = tipped.rotatedVector(lamp);

            // The cube leans, then turns around an axis that leans too
            const QQuaternion turned = QQuaternion::fromAxisAndAngle(1.0F, 0.0F, 0.0F, 10.0F)
                                     * QQuaternion::fromAxisAndAngle(QVector3D{ 0.35F, 1.0F, 0.2F }, frame_.angle);
            // Its lighting happens in its own space, where its normals never change: lamp and eye go there
            // instead. A rotation is undone by its conjugate.
            const QQuaternion cube_from_room = turned.conjugated();
            QMatrix4x4        clip_cube      = clip_view;
            clip_cube.rotate(tipped * turned);

            // The glow only adds light, so it can be split: a part under the cube, the rest over it. The
            // share follows the depth, and the lamp goes behind the cube without a jump (and without a
            // depth buffer).
            const float in_front = std::clamp(lamp_seen.z() + 0.5F, 0.0F, 1.0F);
            const auto  glow     = [&](float share)
            {
                return draw(scene_->lamp, 6, LampPush{ .clip_from_view = pushed(clip_view),
                                                           .lamp           = pushed(lamp_seen, glow_radius),
                                                           .glow           = { share * opacity } });
            };
            const auto room = [&]
            {
                const float side = picture_side(frame_.size);
                return draw(scene_->room, 6, RoomPush{ .clip_from_picture = pushed(clip_picture),
                                                           .eye     = pushed(eye, opacity),
                                                           .lamp    = pushed(lamp, 0),
                                                           .cube    = pushed(cube_from_room.vector(), cube_from_room.scalar()),
                                                           .picture = { static_cast<float>(frame_.size.width()) / side,
                                                                        static_cast<float>(frame_.size.height()) / side,
                                                                        std::tan(qDegreesToRadians(lens_angle / 2)) } });
            };
            const auto cube = [&]
            {
                return draw(scene_->cube, 36, CubePush{ .clip_from_cube = pushed(clip_cube),
                                                            .lamp = pushed(cube_from_room.rotatedVector(lamp), opacity),
                                                            .eye  = pushed(cube_from_room.rotatedVector(eye), 0),
                                                            .up   = pushed(cube_from_room.rotatedVector(towards_sky), 0) }, &scene_->rock);
            };
            // Back to front, which here is always this order
            const auto drawn = room().and_then([&] { return glow(1 - in_front); }).and_then(cube).and_then([&] { return glow(in_front); });
            if (!drawn) fail(drawn.error());
        }

        /** The context is going away (or the node is): GL objects go with it. */
        void releaseResources() override { scene_.reset(); }

        [[nodiscard]] auto changedStates() const -> StateFlags override
        {
            return DepthState | StencilState | ScissorState | ColorState | BlendState | CullState | ViewportState | RenderTargetState;
        }
        [[nodiscard]] auto flags() const -> RenderingFlags override { return BoundedRectRendering; }
        [[nodiscard]] auto rect() const -> QRectF override { return { QPointF{}, frame_.size }; }

    private:
        template <typename Push>
        [[nodiscard]] auto draw(const Pipeline& pipeline, std::uint32_t vertices, const Push& push, const Rock* rock = nullptr) const -> vkg::Result<void>
        {
            auto bound = vkg::use(pipeline);
            if (rock != nullptr) bound.bind("color_map", rock->color).bind("normal_map", rock->normal).bind("arm_map", rock->arm);
            return bound
                .push(push)
                .viewport(static_cast<std::uint32_t>(frame_.framebuffer.width()), static_cast<std::uint32_t>(frame_.framebuffer.height()))
                .draw(vertices);
        }

        void start()
        {
            auto made = make_scene();
            if (!made) return fail(made.error());
            scene_.emplace(std::move(*made));
            // GLES's own function: GLubyte is an unsigned char, the text is ASCII
            driver_ = QString::fromLatin1(std::bit_cast<const char*>(glGetString(GL_VERSION)));
        }

        void fail(const vkg::Error& error)
        {
            failed_ = true;
            scene_.reset();
            driver_ = QString::fromStdString(error.report());
        }

        std::optional<Scene>     scene_;
        QString                  driver_;
        Frame                    frame_;
        bool                     failed_ = false;
    };
}

GlesCube::GlesCube(QQuickItem* parent) : QQuickItem{ parent }
{
    setFlag(ItemHasContents);
}

void GlesCube::setAngle(qreal degrees)
{
    if (qFuzzyCompare(angle_ + 1, degrees + 1)) return;   // + 1: the comparison is meaningless around zero
    angle_ = degrees;
    update();
    emit angleChanged();
}

void GlesCube::setLightAngle(qreal degrees)
{
    if (qFuzzyCompare(light_angle_ + 1, degrees + 1)) return;
    light_angle_ = degrees;
    update();
    emit lightAngleChanged();
}

void GlesCube::setDriver(const QString& driver)
{
    if (driver_ == driver) return;
    driver_ = driver;
    emit driverChanged();
}

void GlesCube::geometryChange(const QRectF& now, const QRectF& before)
{
    QQuickItem::geometryChange(now, before);
    update();
}

auto GlesCube::updatePaintNode(QSGNode* old, UpdatePaintNodeData* /*data*/) -> QSGNode*
{
    auto* node = static_cast<CubeNode*>(old);   // always the one returned here before
    if (node == nullptr) node = std::make_unique<CubeNode>().release();   // the scene graph owns it from here on

    node->set({ .size        = size(),
                .framebuffer = (QSizeF{ window()->size() } * window()->effectiveDevicePixelRatio()).toSize(),
                .angle       = static_cast<float>(angle_),
                .light_angle = static_cast<float>(light_angle_) });
    node->markDirty(QSGNode::DirtyMaterial);

    // This is the render thread: the item's own hears about it later
    if (node->driver().isEmpty())
    {
        // The first render() comes after this. Without one more frame, a cube that never moves would never say
        QMetaObject::invokeMethod(this, &QQuickItem::update, Qt::QueuedConnection);
    }
    else if (node->driver() != driver_)
    {
        QMetaObject::invokeMethod(this, [this, driver = node->driver()] { setDriver(driver); }, Qt::QueuedConnection);
    }
    return node;
}
