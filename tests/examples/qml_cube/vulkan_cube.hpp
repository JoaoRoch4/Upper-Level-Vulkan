#pragma once

#include "scene.hpp"

#include <vkqt/vkqt.hpp>

#include <QtQmlIntegration/qqmlintegration.h>

/** The cube drawn by Vulkan in a Qt Quick window: GlesCube's twin over vkqt::Item. */
class VulkanCube : public vkqt::Item
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Cube)
    /** Degrees around the cube's axis. */
    Q_PROPERTY(qreal angle READ angle WRITE setAngle NOTIFY angleChanged FINAL)
    /** Degrees of the lamp around the cube: 0 is right, 90 in front, 180 left, 270 behind. */
    Q_PROPERTY(qreal lightAngle READ lightAngle WRITE setLightAngle NOTIFY lightAngleChanged FINAL)

public:
    explicit VulkanCube(QQuickItem* parent = nullptr);

    [[nodiscard]] auto angle() const -> qreal { return angle_; }
    void setAngle(qreal degrees);
    [[nodiscard]] auto lightAngle() const -> qreal { return light_angle_; }
    void setLightAngle(qreal degrees);

Q_SIGNALS:
    void angleChanged();
    void lightAngleChanged();

protected:
    auto make_painter(const vkqt::Surface& surface) -> vkqt::Result<std::unique_ptr<vkqt::Painter>> override;
    void sync(vkqt::Painter& painter) override;

private:
    qreal angle_       = 0;
    qreal light_angle_ = 0;
};

/** The same painter with no QML at all: a window of its own. */
class CubeWindow : public vkqt::Window
{
    Q_OBJECT

public:
    explicit CubeWindow(vkqt::Instance& instance);

    void set(const Pose& pose);

protected:
    auto make_painter(const vkqt::Surface& surface) -> vkqt::Result<std::unique_ptr<vkqt::Painter>> override;
    void sync(vkqt::Painter& painter) override;

private:
    Pose pose_;
};
