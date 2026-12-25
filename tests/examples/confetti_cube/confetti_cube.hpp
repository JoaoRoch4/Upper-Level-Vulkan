#pragma once

#include "cubeworld.h"
#include "environment.h"

#include <owl/async/thread.h>
#include <vkqt/vkqt.hpp>

#include <QPointF>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>
#include <array>
#include <cstdint>
#include <memory>
#include <thread>

struct Pictures;

/** Two places from the user's HDRIs, one by day and one by night. */
enum class Place : std::uint8_t { Day, Night };

/**
 * OwlView's OpenGL ES demo, drawn by Vulkan (the user, 2026-12-25: "E faz no Vulkan também"):
 * a stone cube the pointer turns, under falling confetti, in the light of a real place.
 * The world, the light and the shaders are the app's; this is only another hand that draws them.
 */
class ConfettiCube : public vkqt::Item
{
    Q_OBJECT
    QML_ELEMENT
    /** The place at night, else by day. */
    Q_PROPERTY(bool night READ night WRITE setNight NOTIFY nightChanged FINAL)
    /** The cube is of glass, else of stone. */
    Q_PROPERTY(bool glass READ glass WRITE setGlass NOTIFY glassChanged FINAL)
    /** The pictures were read: until then nothing is drawn. */
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged FINAL)
    /** What couldn't be read; empty while all is well. */
    Q_PROPERTY(QString broken READ broken NOTIFY readyChanged FINAL)

public:
    /** All a painter needs from the disk, read once on a thread of its own. */
    struct Scenery
    {
        std::shared_ptr<const Pictures>                               stone;
        std::array<owl::presentation::demo::Environment, 2>           places;   ///< By Place
    };

    explicit ConfettiCube(QQuickItem* parent = nullptr);

    [[nodiscard]] auto night() const -> bool { return place_ == Place::Night; }
    void setNight(bool night);
    [[nodiscard]] auto glass() const -> bool { return glass_; }
    void setGlass(bool glass);
    [[nodiscard]] auto ready() const -> bool { return scenery_ != nullptr; }
    [[nodiscard]] auto broken() const -> QString { return broken_; }

    Q_INVOKABLE void advance(qreal seconds);
    Q_INVOKABLE void grab();
    Q_INVOKABLE void letGo();
    Q_INVOKABLE void turnBy(qreal x, qreal y);
    Q_INVOKABLE void pinchBy(qreal scale, qreal degrees);

Q_SIGNALS:
    void nightChanged();
    void glassChanged();
    void readyChanged();

protected:
    auto make_painter(const vkqt::Surface& surface) -> vkqt::Result<std::unique_ptr<vkqt::Painter>> override;
    void sync(vkqt::Painter& painter) override;
    void geometryChange(const QRectF& now, const QRectF& before) override;

private:
    owl::presentation::demo::CubeWorld world_;
    Place                              place_;
    bool                               glass_ = true;
    std::shared_ptr<const Scenery>     scenery_;
    QString                            broken_;
    owl::async::thread<std::jthread>   reader_;   // last: joined before what it reports to goes
};
