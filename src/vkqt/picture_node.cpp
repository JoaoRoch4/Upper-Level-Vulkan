#include "picture_node.hpp"
#include <vkl/gpu_global.hpp>
#include <QSGTexture>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace vkqt::detail
{
    using vkl::ImageUsage;
    using vkl::Layout;

    PictureNode::PictureNode(QQuickWindow& window, std::unique_ptr<Painter> painter)
        : window_{ window }
        , keeps_{}
        , painter_{ std::move(painter) }
        , many_{}
        , picture_{}
        , canvas_{}
        , due_{ false }
        , reported_{ false }
    {
        setOwnsTexture(true);
        setFiltering(QSGTexture::Linear);
        // Direct: inside Qt's frame, on the thread that records it
        connect(&window_, &QQuickWindow::beforeRendering, this, &PictureNode::frame, Qt::DirectConnection);
    }

    /** The last frames may still be drawing with the painter's pipelines, or sampling the picture. */
    PictureNode::~PictureNode()
    {
        [[maybe_unused]] const vk::Result idle = vkl::global::gpu->wait_idle();   // only a lost device refuses: nothing runs there
    }

    auto PictureNode::prepare(const QRectF& rect, qreal pixel_ratio) -> Result<void>
    {
        const std::uint32_t limit = vkl::global::gpu->gpu().getProperties().limits.maxImageDimension2D;
        const auto pixels = [&](qreal length) {
            return std::clamp(static_cast<std::uint32_t>(std::lround(length * pixel_ratio)), 1U, limit);
        };
        const vk::Extent2D extent{ pixels(rect.width()), pixels(rect.height()) };
        if (!picture_ || extent != canvas_.extent)
            if (auto resized = resize(extent); !resized) return resized;

        canvas_ = { .extent = extent, .pixel_ratio = static_cast<float>(pixel_ratio) };
        due_    = true;
        setRect(rect);
        markDirty(QSGNode::DirtyMaterial);   // the same texture, but with a new picture: layers above must redraw too
        return {};
    }

    /** The old images stay with the frames that use them (keeps_); only the references change here. */
    auto PictureNode::resize(vk::Extent2D extent) -> Result<void>
    {
        // RGBA8: the one format fromNative() takes an image as
        constexpr vk::Format format = vk::Format::eR8G8B8A8Unorm;
        auto many = Attachment::create({ .extent = extent, .format = format, .usage = ImageUsage::eColorAttachment,
                                         .samples = samples, .name = "vkqt samples" });
        if (!many) return std::unexpected{ std::move(many.error()) };
        auto picture = Attachment::create({ .extent = extent, .format = format,
                                            .usage = ImageUsage::eColorAttachment | ImageUsage::eSampled,
                                            .name  = "vkqt picture" });
        if (!picture) return std::unexpected{ std::move(picture.error()) };

        // Qt makes a view of its own and never owns the image. It samples in the layout named here
        QSGTexture* texture = QNativeInterface::QSGVulkanTexture::fromNative(
            vkl::c((*picture)->state().image()), vkl::c<VkImageLayout>(Layout::eShaderRead), &window_,
            QSize{ static_cast<int>(extent.width), static_cast<int>(extent.height) }, QQuickWindow::TextureHasAlphaChannel);
        if (texture == nullptr)
            return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = "Qt refused the picture's VkImage" } };

        setTexture(texture);   // and deletes the one before
        many_    = std::move(*many);
        picture_ = std::move(*picture);
        return {};
    }

    void PictureNode::frame()
    {
        if (!picture_) return;

        // Qt waited for this slot's fence before it began the frame: what the slot held is free
        const QQuickWindow::GraphicsStateInfo& state = window_.graphicsStateInfo();
        if (keeps_.empty()) keeps_.resize(static_cast<std::size_t>(state.framesInFlight));
        vkl::KeepList& keep = keeps_[static_cast<std::size_t>(state.currentFrameSlot)];
        keep.clear();
        keep.add(picture_);   // Qt samples it in every frame, drawn again or not
        if (!std::exchange(due_, false)) return;
        keep.add(many_);

        window_.beginExternalCommands();
        // Qt answers with a pointer to its VkCommandBuffer
        const auto* native = static_cast<const VkCommandBuffer*>(
            window_.rendererInterface()->getResource(&window_, QSGRendererInterface::CommandListResource));
        const vkl::Cmd cmd{ *native, &keep };
        const auto done = record(cmd, *painter_, *many_, picture_->state(), picture_->view(), canvas_);
        cmd.use(picture_->state(), vke::Use::ShaderRead);
        window_.endExternalCommands();

        if (!done)
            Q_EMIT failed(report(done.error()));
        else if (!std::exchange(reported_, true))
            Q_EMIT drawn(describe(*vkl::global::gpu));
    }
}
