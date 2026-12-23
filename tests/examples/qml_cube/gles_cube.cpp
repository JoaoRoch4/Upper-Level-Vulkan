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
#include <type_traits>
#include <utility>

namespace
{
    using CubePipeline = vkg::pipeline<vkg::kind::graphics>;

    /** The shaders' push constants, byte for byte. */
    struct Push
    {
        std::array<float, 16> clip_from_cube;   // column by column, as GLSL and QMatrix4x4 store it
        std::array<float, 4>  light;
    };
    static_assert(sizeof(Push) == 80 && std::is_trivially_copyable_v<Push>);

    /** What the item hands over for one frame. */
    struct Frame
    {
        QSizeF size;         // the item's
        QSize  framebuffer;  // the window's, in pixels
        float  angle = 0;
    };

    /** The context is Qt's, so Qt names its functions. */
    auto proc(const char* name) -> vkg::Proc
    {
        QOpenGLContext* const context = QOpenGLContext::currentContext();
        return context != nullptr ? context->getProcAddress(name) : nullptr;
    }

    [[nodiscard]] auto make_pipeline() -> vkg::Result<CubePipeline>
    {
        if (auto loaded = vkg::init(&proc); !loaded) return std::unexpected{ std::move(loaded.error()) };

        const std::filesystem::path folder{ VKL_CUBE_GLES };
        auto vertex = vkg::shader<vkg::Stage::vertex>::load(folder / "cube.vert.glsl.gles");
        if (!vertex) return std::unexpected{ std::move(vertex.error()) };
        auto fragment = vkg::shader<vkg::Stage::fragment>::load(folder / "cube.frag.glsl.gles");
        if (!fragment) return std::unexpected{ std::move(fragment.error()) };

        // A cube is convex: without its back faces no pixel is drawn twice, so it needs no depth
        // buffer (Qt Quick keeps its own there and asks nodes not to write to it).
        return CubePipeline::create({ .vertex   = std::move(*vertex),
                                      .fragment = std::move(*fragment),
                                      .state    = { .cull = vkg::Cull::back, .blend = true },
                                      .name     = "cube" });
    }

    [[nodiscard]] auto make_push(const Frame& frame, const QMatrix4x4& qt_clip_from_item, qreal opacity) -> Push
    {
        QMatrix4x4 turned;                          // the cube as seen: tilted, then turned around a leaning axis
        turned.rotate(24.0F, 1.0F, 0.0F, 0.0F);
        turned.rotate(frame.angle, QVector3D{ 0.35F, 1.0F, 0.2F });

        const auto width  = static_cast<float>(frame.size.width());
        const auto height = static_cast<float>(frame.size.height());
        const float side  = std::min(width, height);

        QMatrix4x4 lens;                            // a square picture, x and y in -1..1 after the division by w
        lens.perspective(32.0F, 1.0F, 1.0F, 20.0F);
        lens.translate(0.0F, 0.0F, -7.0F);

        // That picture in the item's coordinates: centered, y down, as large as fits. Still before the
        // division by w, so the offsets multiply w (last column).
        const QMatrix4x4 item_from_picture{ side / 2, 0,         0, width / 2,
                                            0,        -side / 2, 0, height / 2,
                                            0,        0,         0, 0,
                                            0,        0,         0, 1 };
        // The shader speaks Vulkan's clip space, and vkc's translation turns it back into GL's
        const QMatrix4x4 vulkan_from_gl{ 1, 0,  0,    0,
                                         0, -1, 0,    0,
                                         0, 0,  0.5F, 0.5F,
                                         0, 0,  0,    1 };

        const QMatrix4x4 all   = vulkan_from_gl * qt_clip_from_item * item_from_picture * lens * turned;
        const QVector3D  light = turned.transposed().mapVector(QVector3D{ -0.4F, 0.7F, 0.9F }.normalized());

        Push push{ .clip_from_cube = {}, .light = { light.x(), light.y(), light.z(), static_cast<float>(opacity) } };
        std::ranges::copy_n(all.constData(), 16, push.clip_from_cube.begin());
        return push;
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
            if (!pipeline_ && !failed_) start();
            if (!pipeline_ || frame_.size.isEmpty()) return;

            // Qt leaves its own state behind; the clip of an ancestor (clip: true) comes as a scissor
            const QRect clip = state->scissorRect();
            glScissor(clip.x(), clip.y(), clip.width(), clip.height());
            (state->scissorEnabled() ? glEnable : glDisable)(GL_SCISSOR_TEST);
            glDisable(GL_STENCIL_TEST);

            const Push push = make_push(frame_, *state->projectionMatrix() * *matrix(), inheritedOpacity());
            const auto drawn = vkg::use(*pipeline_)
                                   .push(push)
                                   .viewport(static_cast<std::uint32_t>(frame_.framebuffer.width()),
                                             static_cast<std::uint32_t>(frame_.framebuffer.height()))
                                   .draw(36);
            if (!drawn) fail(drawn.error());
        }

        /** The context is going away (or the node is): GL objects go with it. */
        void releaseResources() override { pipeline_.reset(); }

        [[nodiscard]] auto changedStates() const -> StateFlags override
        {
            return DepthState | StencilState | ScissorState | ColorState | BlendState | CullState | ViewportState | RenderTargetState;
        }
        [[nodiscard]] auto flags() const -> RenderingFlags override { return BoundedRectRendering; }
        [[nodiscard]] auto rect() const -> QRectF override { return { QPointF{}, frame_.size }; }

    private:
        void start()
        {
            auto made = make_pipeline();
            if (!made) return fail(made.error());
            pipeline_.emplace(std::move(*made));
            // GLES's own function: GLubyte is an unsigned char, the text is ASCII
            driver_ = QString::fromLatin1(std::bit_cast<const char*>(glGetString(GL_VERSION)));
        }

        void fail(const vkg::Error& error)
        {
            failed_ = true;
            pipeline_.reset();
            driver_ = QString::fromStdString(error.report());
        }

        std::optional<CubePipeline> pipeline_;
        QString                     driver_;
        Frame                       frame_;
        bool                        failed_ = false;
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
                .angle       = static_cast<float>(angle_) });
    node->markDirty(QSGNode::DirtyMaterial);

    // This is the render thread: the property changes later, on the item's own
    if (!node->driver().isEmpty() && node->driver() != driver_)
    {
        QMetaObject::invokeMethod(this, [this, driver = node->driver()] { setDriver(driver); }, Qt::QueuedConnection);
    }
    return node;
}
