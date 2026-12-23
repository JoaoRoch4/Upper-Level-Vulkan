#pragma once
#include "frame.hpp"
#include <vkl/cmd.hpp>
#include <QObject>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <memory>
#include <vector>

namespace vkqt::detail
{
    /**
     * An Item's side of the scene graph: the painter, its picture and the
     * texture Qt shows it through. Lives on the render thread.
     *
     * The picture is drawn in Qt's own command buffer, before Qt opens its
     * render pass, so there is no submission and no semaphore: the barrier
     * at the end of the drawing is all that Qt's sampling waits for.
     */
    class PictureNode final : public QObject, public QSGSimpleTextureNode
    {
        Q_OBJECT

    public:
        PictureNode(QQuickWindow& window, std::unique_ptr<Painter> painter);
        ~PictureNode() override;

        [[nodiscard]] auto painter() noexcept OWL_LIFETIMEBOUND -> Painter& { return *painter_; }

        /** During the sync: a new picture is due, 'rect' big in the item's units. */
        [[nodiscard]] auto prepare(const QRectF& rect, qreal pixel_ratio) -> Result<void>;

    Q_SIGNALS:
        void drawn(const QString& driver);   ///< The first picture is recorded
        void failed(const QString& why);

    private:
        void frame();   // QQuickWindow::beforeRendering, every frame
        [[nodiscard]] auto resize(vk::Extent2D extent) -> Result<void>;

        QQuickWindow&              window_;
        std::vector<vkl::KeepList> keeps_;     // one for each frame Qt may have in flight
        std::unique_ptr<Painter>   painter_;
        vkl::ref_ptr<Attachment>   many_;      // the samples
        vkl::ref_ptr<Attachment>   picture_;   // their average, what Qt samples
        Canvas                     canvas_;
        bool                       due_;
        bool                       reported_;
    };
}
