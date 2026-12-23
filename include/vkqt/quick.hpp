#pragma once
#include "instance.hpp"
#include "painter.hpp"
#include <QObject>
#include <QQuickGraphicsDevice>
#include <QQuickItem>
#include <QString>
#include <expected>
#include <memory>

namespace vkqt
{
    /**
     * Qt Quick on the vkl's device: every window of the app draws on it, so
     * a VkImage made by the vkl goes on screen without a copy.
     *
     *   const QGuiApplication app{ argc, argv };
     *   const auto quick = vkqt::Quick::start(vkl::GpuFactory{}.app_name("player"));   // vkl::global::gpu is up
     *   QQmlApplicationEngine engine;                                                  // after it: windows go first
     *   engine.loadFromModule("Player", "Main");
     *
     * Vulkan lets one thread at a time use a queue, and Qt takes no lock for
     * it. So Qt draws on the GUI thread here (its "basic" render loop, unless
     * QSG_RENDER_LOOP says otherwise), where a CmdBuffer or a TextureFactory
     * never meets it. A vkl::GpuThread would: don't run one next to a window.
     */
    class Quick final : public QObject
    {
        Q_OBJECT

    public:
        class Key { Key() = default; friend class Quick; };

        /** Before the first window, and with nothing in vkl::global yet. */
        [[nodiscard]] static auto start(vkl::GpuFactory factory = {}) -> std::expected<std::unique_ptr<Quick>, vke::GpuError>;

        Quick(Key, std::unique_ptr<Instance> instance);
        ~Quick() override;   ///< vkl::global::shutdown()

    protected:
        /** Each QQuickWindow gets the device as soon as it exists, before it can draw. */
        auto eventFilter(QObject* watched, QEvent* event) -> bool override;

    private:
        std::unique_ptr<Instance> instance_;
        QQuickGraphicsDevice      device_;
    };

    /**
     * A Qt Quick item drawn by the vkl. The Painter's picture is a texture of
     * the scene graph like any other: position, scale, rotation, opacity, clip
     * and layer effects all apply.
     *
     * Call update() when the picture changes: sync() then runs with the GUI
     * thread waiting, and the Painter draws once. An item that didn't change
     * shows the picture it has.
     */
    class Item : public QQuickItem
    {
        Q_OBJECT
        /** The GPU and its Vulkan version once the first frame is recorded, or why nothing is drawn. */
        Q_PROPERTY(QString driver READ driver NOTIFY driverChanged FINAL)

    public:
        explicit Item(QQuickItem* parent = nullptr);

        [[nodiscard]] auto driver() const -> QString { return driver_; }

    Q_SIGNALS:
        void driverChanged();

    protected:
        /** The first time the item is drawn: pipelines, textures. May submit and wait (TextureFactory does). */
        [[nodiscard]] virtual auto make_painter(const Surface& surface) -> Result<std::unique_ptr<Painter>> = 0;
        /** Before each new picture: hand the item's state to the painter make_painter() returned. */
        virtual void sync(Painter& painter) = 0;

        auto updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) -> QSGNode* final;
        void geometryChange(const QRectF& now, const QRectF& before) override;
        void itemChange(ItemChange change, const ItemChangeData& data) override;

    private:
        void setDriver(const QString& driver);
        void giveUp(const QString& why);

        QString driver_;
        bool    failed_;
    };
}
