#include "scene.hpp"

#include <QQuaternion>
#include <QVector3D>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace
{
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

    [[nodiscard]] auto pushed(const QMatrix4x4& matrix) -> Matrix
    {
        Matrix columns{};
        std::ranges::copy_n(matrix.constData(), 16, columns.begin());
        return columns;
    }

    [[nodiscard]] auto pushed(const QVector3D& xyz, float w) -> Vector { return { xyz.x(), xyz.y(), xyz.z(), w }; }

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

    /** Half the item in the picture's units: 1 on its shorter side. */
    [[nodiscard]] auto reach(const QSizeF& size) -> QSizeF { return size / std::min(size.width(), size.height()); }
}

auto filling(const QSizeF& size) -> QMatrix4x4
{
    const QSizeF half = reach(size);
    QMatrix4x4   clip;
    clip.scale(1 / static_cast<float>(half.width()), -1 / static_cast<float>(half.height()));   // Vulkan's y goes down
    clip.setRow(2, { 0, 0, 0, 0.5F });   // flat, in the middle of the depth range: the order of drawing does the rest
    return clip;
}

auto compose(const QSizeF& size, const QMatrix4x4& clip_from_picture, const Pose& pose, float opacity) -> Scene
{
    const QMatrix4x4 clip_from_view = clip_from_picture * picture_from_view();
    const auto       tipped         = QQuaternion::fromAxisAndAngle(1.0F, 0.0F, 0.0F, eye_above);   // the view's room
    const QVector3D  eye            = tipped.conjugated().rotatedVector({ 0.0F, 0.0F, eye_distance });
    const QVector3D  lamp           = lamp_at(pose.light_angle);
    const QVector3D  lamp_seen      = tipped.rotatedVector(lamp);

    // The cube leans, then turns around an axis that leans too
    const QQuaternion turned = QQuaternion::fromAxisAndAngle(1.0F, 0.0F, 0.0F, 10.0F)
                             * QQuaternion::fromAxisAndAngle(QVector3D{ 0.35F, 1.0F, 0.2F }, pose.angle);
    // Its lighting happens in its own space, where its normals never change: lamp and eye go there
    // instead. A rotation is undone by its conjugate.
    const QQuaternion cube_from_room = turned.conjugated();
    QMatrix4x4        clip_from_cube = clip_from_view;
    clip_from_cube.rotate(tipped * turned);

    // The glow only adds light, so it can be split. The share over the cube follows the depth, and the
    // lamp goes behind it without a jump.
    const float in_front = std::clamp(lamp_seen.z() + 0.5F, 0.0F, 1.0F);
    const auto  glow     = [&](float share) {
        return LampPush{ .clip_from_view = pushed(clip_from_view), .lamp = pushed(lamp_seen, glow_radius), .glow = { share * opacity } };
    };

    const QSizeF half = reach(size);
    return {
        .room       = { .clip_from_picture = pushed(clip_from_picture),
                        .eye               = pushed(eye, opacity),
                        .lamp              = pushed(lamp, 0),
                        .cube              = pushed(cube_from_room.vector(), cube_from_room.scalar()),
                        .picture           = { static_cast<float>(half.width()), static_cast<float>(half.height()),
                                               std::tan(qDegreesToRadians(lens_angle / 2)) } },
        .glow_under = glow(1 - in_front),
        .cube       = { .clip_from_cube = pushed(clip_from_cube),
                        .lamp           = pushed(cube_from_room.rotatedVector(lamp), opacity),
                        .eye            = pushed(cube_from_room.rotatedVector(eye), 0),
                        .up             = pushed(cube_from_room.rotatedVector(towards_sky), 0) },
        .glow_over  = glow(in_front),
    };
}
