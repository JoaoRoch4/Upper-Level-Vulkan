#pragma once

#include <QQuickItem>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

/**
 * A cube drawn by OpenGL ES inside a Qt Quick window, lit by a lamp that goes
 * around it. QML turns both (angle, lightAngle) and places it like any item;
 * the drawing is a scene graph node over vkg.
 * Position, scale, rotation, opacity and an ancestor's clip all apply. Not
 * layer.enabled: vkg draws with the window's viewport, and a layer has its own.
 */
class GlesCube : public QQuickItem
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Cube)   // VulkanCube's name in its own program: Main.qml serves both
    /** Degrees around the cube's axis. */
    Q_PROPERTY(qreal angle READ angle WRITE setAngle NOTIFY angleChanged FINAL)
    /** Degrees of the lamp around the cube: 0 is right, 90 in front, 180 left, 270 behind. */
    Q_PROPERTY(qreal lightAngle READ lightAngle WRITE setLightAngle NOTIFY lightAngleChanged FINAL)
    /** What GLES says it runs on once the first frame is drawn, or why nothing is. */
    Q_PROPERTY(QString driver READ driver NOTIFY driverChanged FINAL)

public:
    explicit GlesCube(QQuickItem* parent = nullptr);

    [[nodiscard]] auto angle() const -> qreal { return angle_; }
    void setAngle(qreal degrees);
    [[nodiscard]] auto lightAngle() const -> qreal { return light_angle_; }
    void setLightAngle(qreal degrees);
    [[nodiscard]] auto driver() const -> QString { return driver_; }

signals:
    void angleChanged();
    void lightAngleChanged();
    void driverChanged();

protected:
    auto updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) -> QSGNode* override;
    void geometryChange(const QRectF& now, const QRectF& before) override;

private:
    void setDriver(const QString& driver);

    qreal   angle_       = 0;
    qreal   light_angle_ = 0;
    QString driver_;
};
