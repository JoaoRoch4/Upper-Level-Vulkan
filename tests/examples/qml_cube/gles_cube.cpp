// The cube's drawing: a QSGRenderNode, which puts GLES commands among the
// scene graph's own (no texture in between). Runs on Qt's render thread, in
// Qt's context; only updatePaintNode() sees the item, with the GUI waiting.
#include "gles_cube.hpp"

#include <vkg/vkg.hpp>

#include <QMatrix4x4>
#include <QOpenGLContext>
#include <QQuickWindow>
#include <QSGRenderNode>
#include <QVector3D>
#include <algorithm>
#include <array>
#include <bit>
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

    struct Pipelines
    {
        Pipeline cube;
        Pipeline lamp;
    };

    // The shaders' push constants, byte for byte. Matrices column by column, as GLSL and QMatrix4x4 store them
    using Matrix = std::array<float, 16>;
    using Vector = std::array<float, 4>;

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

    // View space: the cube's center is the origin, x right, y up, z towards the viewer
    constexpr float eye_distance = 10.0F;
    const QVector3D towards_sky  = QVector3D{ -0.4F, 1.0F, 0.5F }.normalized();
    constexpr float lamp_orbit   = 2.2F;    // a corner of the cube is 1.73 from the center
    constexpr float glow_radius  = 0.55F;   // with the orbit, it stays inside the picture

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

    [[nodiscard]] auto make_pipelines() -> vkg::Result<Pipelines>
    {
        if (auto loaded = vkg::init(&proc); !loaded) return std::unexpected{ std::move(loaded.error()) };

        // A cube is convex: without its back faces no pixel is drawn twice, so it needs no depth
        // buffer (Qt Quick keeps its own there and asks nodes not to write to it).
        auto cube = make_pipeline("cube", { .cull = vkg::Cull::back, .blend = true });
        if (!cube) return std::unexpected{ std::move(cube.error()) };
        auto lamp = make_pipeline("lamp", { .blend = true });
        if (!lamp) return std::unexpected{ std::move(lamp.error()) };
        return Pipelines{ .cube = std::move(*cube), .lamp = std::move(*lamp) };
    }

    [[nodiscard]] auto pushed(const QMatrix4x4& matrix) -> Matrix
    {
        Matrix columns{};
        std::ranges::copy_n(matrix.constData(), 16, columns.begin());
        return columns;
    }

    [[nodiscard]] auto pushed(const QVector3D& xyz, float w) -> Vector { return { xyz.x(), xyz.y(), xyz.z(), w }; }

    /** From view space to the clip space the shaders write, with the picture placed in the item. */
    [[nodiscard]] auto clip_from_view(const QSizeF& size, const QMatrix4x4& qt_clip_from_item) -> QMatrix4x4
    {
        const auto width  = static_cast<float>(size.width());
        const auto height = static_cast<float>(size.height());
        const float side  = std::min(width, height);

        QMatrix4x4 lens;   // a square picture, x and y in -1..1 after the division by w
        lens.perspective(32.0F, 1.0F, 1.0F, 20.0F);
        lens.translate(0.0F, 0.0F, -eye_distance);

        // That picture in the item's coordinates: centered, y down, as large as fits. Still before the
        // division by w, so the offsets multiply w (last column).
        const QMatrix4x4 item_from_picture{ side / 2, 0,         0, width / 2,
                                            0,        -side / 2, 0, height / 2,
                                            0,        0,         0, 0,
                                            0,        0,         0, 1 };
        // The shaders speak Vulkan's clip space, and vkc's translation turns it back into GL's
        const QMatrix4x4 vulkan_from_gl{ 1, 0,  0,    0,
                                         0, -1, 0,    0,
                                         0, 0,  0.5F, 0.5F,
                                         0, 0,  0,    1 };
        return vulkan_from_gl * qt_clip_from_item * item_from_picture * lens;
    }

    /** The lamp's place in view space: a circle around the cube, leaning so that it goes behind over the top and lights that face too. */
    [[nodiscard]] auto lamp_at(float degrees) -> QVector3D
    {
        QMatrix4x4 orbit;
        orbit.rotate(35.0F, 1.0F, 0.0F, 0.4F);
        orbit.rotate(-degrees, 0.0F, 1.0F, 0.0F);   // 0: right, 90: in front, 270: behind
        return orbit.mapVector({ lamp_orbit, 0.0F, 0.0F });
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
            if (!pipelines_ && !failed_) start();
            if (!pipelines_ || frame_.size.isEmpty()) return;

            // Qt leaves its own state behind; the clip of an ancestor (clip: true) comes as a scissor
            const QRect clip = state->scissorRect();
            glScissor(clip.x(), clip.y(), clip.width(), clip.height());
            (state->scissorEnabled() ? glEnable : glDisable)(GL_SCISSOR_TEST);
            glDisable(GL_STENCIL_TEST);

            const auto       opacity   = static_cast<float>(inheritedOpacity());
            const QMatrix4x4 clip_view = clip_from_view(frame_.size, *state->projectionMatrix() * *matrix());
            const QVector3D  lamp      = lamp_at(frame_.light_angle);

            QMatrix4x4 turned;   // the cube as seen: tilted, then turned around a leaning axis
            turned.rotate(24.0F, 1.0F, 0.0F, 0.0F);
            turned.rotate(frame_.angle, QVector3D{ 0.35F, 1.0F, 0.2F });
            // The lighting happens in the cube's space, where its normals never change: lamp and eye go
            // there instead. Undoing a rotation is transposing it.
            const QMatrix4x4 cube_from_view = turned.transposed();

            // The glow only adds light, so it can be split: a part under the cube, the rest over it. The
            // share follows the depth, and the lamp goes behind the cube without a jump (and without a
            // depth buffer).
            const float in_front = std::clamp(lamp.z() + 0.5F, 0.0F, 1.0F);
            const auto  glow     = [&](float share)
            {
                return draw(pipelines_->lamp, 6, LampPush{ .clip_from_view = pushed(clip_view),
                                                           .lamp           = pushed(lamp, glow_radius),
                                                           .glow           = { share * opacity } });
            };
            const auto cube = [&]
            {
                return draw(pipelines_->cube, 36, CubePush{ .clip_from_cube = pushed(clip_view * turned),
                                                            .lamp = pushed(cube_from_view.mapVector(lamp), opacity),
                                                            .eye  = pushed(cube_from_view.mapVector({ 0, 0, eye_distance }), 0),
                                                            .up   = pushed(cube_from_view.mapVector(towards_sky), 0) });
            };
            const auto drawn = glow(1 - in_front).and_then(cube).and_then([&] { return glow(in_front); });
            if (!drawn) fail(drawn.error());
        }

        /** The context is going away (or the node is): GL objects go with it. */
        void releaseResources() override { pipelines_.reset(); }

        [[nodiscard]] auto changedStates() const -> StateFlags override
        {
            return DepthState | StencilState | ScissorState | ColorState | BlendState | CullState | ViewportState | RenderTargetState;
        }
        [[nodiscard]] auto flags() const -> RenderingFlags override { return BoundedRectRendering; }
        [[nodiscard]] auto rect() const -> QRectF override { return { QPointF{}, frame_.size }; }

    private:
        template <typename Push>
        [[nodiscard]] auto draw(const Pipeline& pipeline, std::uint32_t vertices, const Push& push) const -> vkg::Result<void>
        {
            return vkg::use(pipeline)
                .push(push)
                .viewport(static_cast<std::uint32_t>(frame_.framebuffer.width()), static_cast<std::uint32_t>(frame_.framebuffer.height()))
                .draw(vertices);
        }

        void start()
        {
            auto made = make_pipelines();
            if (!made) return fail(made.error());
            pipelines_.emplace(std::move(*made));
            // GLES's own function: GLubyte is an unsigned char, the text is ASCII
            driver_ = QString::fromLatin1(std::bit_cast<const char*>(glGetString(GL_VERSION)));
        }

        void fail(const vkg::Error& error)
        {
            failed_ = true;
            pipelines_.reset();
            driver_ = QString::fromStdString(error.report());
        }

        std::optional<Pipelines> pipelines_;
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
