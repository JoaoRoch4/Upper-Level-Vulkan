// The cube's drawing: a QSGRenderNode, which puts GLES commands among the
// scene graph's own (no texture in between). Runs on Qt's render thread, in
// Qt's context; only updatePaintNode() sees the item, with the GUI waiting.
#include "gles_cube.hpp"
#include "pictures.hpp"
#include "scene.hpp"

#include <vkg/vkg.hpp>

#include <QMatrix4x4>
#include <QOpenGLContext>
#include <QQuickWindow>
#include <QSGRenderNode>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using Pipeline = vkg::pipeline<vkg::kind::graphics>;

    /** The rock's maps on the GPU. */
    struct Rock
    {
        vkg::Texture color;
        vkg::Texture normal;
        vkg::Texture arm;
    };

    /** The GL objects: they live as long as the context. */
    struct Stage
    {
        Pipeline room;
        Pipeline cube;
        Pipeline lamp;
        Rock     rock;
    };

    /** What the item hands over for one frame. */
    struct Frame
    {
        QSizeF size;         // the item's
        QSize  framebuffer;  // the window's, in pixels
        Pose   pose;
    };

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

    [[nodiscard]] auto texture(const Pyramid& pyramid) -> vkg::Result<vkg::Texture>
    {
        std::vector<vkg::Level> levels;
        levels.reserve(pyramid.size());
        for (const Picture& picture : pyramid)
            levels.push_back({ .width = picture.width, .height = picture.height, .bytes = std::as_bytes(std::span{ picture.texels }) });
        return vkg::Texture::create({ .width = pyramid.front().width, .height = pyramid.front().height, .levels = levels });
    }

    [[nodiscard]] auto make_rock() -> vkg::Result<Rock>
    {
        const auto pictures = Pictures::load();
        if (!pictures) return std::unexpected{ vkg::Error{ .kind = vkg::ErrorKind::Io, .message = pictures.error() } };
        auto color = texture(pictures->color);
        if (!color) return std::unexpected{ std::move(color.error()) };
        auto normal = texture(pictures->normal);
        if (!normal) return std::unexpected{ std::move(normal.error()) };
        auto arm = texture(pictures->arm);
        if (!arm) return std::unexpected{ std::move(arm.error()) };
        return Rock{ .color = std::move(*color), .normal = std::move(*normal), .arm = std::move(*arm) };
    }

    [[nodiscard]] auto make_stage() -> vkg::Result<Stage>
    {
        if (auto loaded = vkg::init(&proc); !loaded) return std::unexpected{ std::move(loaded.error()) };

        // No depth buffer: Qt Quick keeps its own there and asks nodes not to write to it. Scene's order does the job
        auto room = make_pipeline("room", { .blend = true });
        if (!room) return std::unexpected{ std::move(room.error()) };
        auto cube = make_pipeline("cube", { .cull = vkg::Cull::back, .blend = true });
        if (!cube) return std::unexpected{ std::move(cube.error()) };
        auto lamp = make_pipeline("lamp", { .blend = true });
        if (!lamp) return std::unexpected{ std::move(lamp.error()) };
        auto rock = make_rock();
        if (!rock) return std::unexpected{ std::move(rock.error()) };
        return Stage{ .room = std::move(*room), .cube = std::move(*cube), .lamp = std::move(*lamp), .rock = std::move(*rock) };
    }

    /** From the picture (see compose()) to the clip space the shaders write, through Qt's own matrices. */
    [[nodiscard]] auto clip_from_picture(const QSizeF& size, const QMatrix4x4& qt_clip_from_item) -> QMatrix4x4
    {
        const auto width  = static_cast<float>(size.width());
        const auto height = static_cast<float>(size.height());
        const float side   = std::min(width, height);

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

    class CubeNode final : public QSGRenderNode
    {
    public:
        ~CubeNode() override { releaseResources(); }

        void set(const Frame& frame) { frame_ = frame; }
        /** Empty until the first render(). */
        [[nodiscard]] auto driver() const -> const QString& { return driver_; }

        void render(const RenderState* state) override
        {
            if (!stage_ && !failed_) start();
            if (!stage_ || frame_.size.isEmpty()) return;

            // Qt leaves its own state behind; the clip of an ancestor (clip: true) comes as a scissor
            const QRect clip = state->scissorRect();
            glScissor(clip.x(), clip.y(), clip.width(), clip.height());
            (state->scissorEnabled() ? glEnable : glDisable)(GL_SCISSOR_TEST);
            glDisable(GL_STENCIL_TEST);

            const Scene scene = compose(frame_.size, clip_from_picture(frame_.size, *state->projectionMatrix() * *matrix()),
                                        frame_.pose, static_cast<float>(inheritedOpacity()));
            const auto  drawn = draw(stage_->room, 6, scene.room)
                                   .and_then([&] { return draw(stage_->lamp, 6, scene.glow_under); })
                                   .and_then([&] { return draw(stage_->cube, 36, scene.cube, &stage_->rock); })
                                   .and_then([&] { return draw(stage_->lamp, 6, scene.glow_over); });
            if (!drawn) fail(drawn.error());
        }

        /** The context is going away (or the node is): GL objects go with it. */
        void releaseResources() override { stage_.reset(); }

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
            auto made = make_stage();
            if (!made) return fail(made.error());
            stage_.emplace(std::move(*made));
            // GLES's own function: GLubyte is an unsigned char, the text is ASCII
            driver_ = QString::fromLatin1(std::bit_cast<const char*>(glGetString(GL_VERSION)));
        }

        void fail(const vkg::Error& error)
        {
            failed_ = true;
            stage_.reset();
            driver_ = QString::fromStdString(error.report());
        }

        std::optional<Stage> stage_;
        QString              driver_;
        Frame                frame_;
        bool                 failed_ = false;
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
                .pose        = { .angle = static_cast<float>(angle_), .light_angle = static_cast<float>(light_angle_) } });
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
