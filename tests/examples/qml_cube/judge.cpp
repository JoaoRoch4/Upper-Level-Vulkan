#include "judge.hpp"

#include <vkl/log.hpp>

#include <QColor>
#include <QDir>
#include <algorithm>
#include <cmath>

namespace
{
    /** One point of the item: x and y go from 0 to 1. */
    [[nodiscard]] auto pixel(const QImage& shot, const QRectF& cube, qreal x, qreal y) -> QColor
    {
        return shot.pixelColor(QPointF{ cube.x() + x * cube.width(), cube.y() + y * cube.height() }.toPoint());
    }

    [[nodiscard]] auto light(const QImage& shot, const QRectF& cube, qreal x, qreal y) -> double
    {
        return pixel(shot, cube, x, y).lightnessF();
    }

    /** Red for each blue. The floor under the division: a missing cube is black. */
    [[nodiscard]] auto tint(const QImage& shot, const QRectF& cube, qreal x, qreal y) -> double
    {
        const QColor color = pixel(shot, cube, x, y);
        return color.redF() / std::max(color.blueF(), 0.001F);
    }

    /** How unlike its neighbor each pixel in the middle of the cube is, on average: 0 for a plain color. */
    template <typename Value>
    [[nodiscard]] auto grain(const QRectF& cube, Value value) -> double
    {
        constexpr int   side = 60;
        constexpr qreal half = side / 2.0;
        double          sum  = 0;
        for (int row = 0; row < side; ++row)
        {
            for (int column = 0; column < side; ++column)
            {
                const qreal x = 0.5 + (column - half) / cube.width();
                const qreal y = 0.5 + (row - half) / cube.height();
                sum += std::abs(value(x + 1 / cube.width(), y) - value(x, y));
            }
        }
        return sum / (side * side);
    }
}

auto judge(const Shots& shots, const QRectF& cube) -> bool
{
    if (const QString folder = qEnvironmentVariable("VKL_CUBE_SHOTS"); !folder.isEmpty())
    {
        const QDir to{ folder };
        const bool saved = shots.in_front.save(to.filePath("in_front.png")) && shots.behind.save(to.filePath("behind.png"))
                        && shots.right.save(to.filePath("right.png")) && shots.left.save(to.filePath("left.png"));
        if (!saved) vkl::println("can't save the pictures in {}", folder.toStdString());
    }

    // Bumps and cracks change how much light a point sends back, in one lamp's color. Only the stone's
    // own colors change the tint from a point to the next: 0.018 with them, 0.004 to 0.005 with a plain paint
    const double stone    = grain(cube, [&](qreal x, qreal y) { return tint(shots.in_front, cube, x, y); });
    const bool   textured = stone > 0.009;
    // Moving the lamp from one side to the other darkens a flat face evenly, whatever is painted on it.
    // On a bumpy one each point has its own answer
    const double bumps  = grain(cube, [&](qreal x, qreal y) { return light(shots.right, cube, x, y) / std::max(light(shots.left, cube, x, y), 0.001); });
    const bool   relief = bumps > 0.03;

    const double bright = light(shots.in_front, cube, 0.5, 0.5);
    const double dark   = light(shots.behind, cube, 0.5, 0.5);
    const bool   lit    = bright > dark * 1.5;
    // From behind, the shadow falls on the floor towards the viewer. The middle of the floor is the
    // nearest to the lamp, so only a shadow makes it darker than the sides
    const double middle   = light(shots.behind, cube, 0.5, 0.93);
    const double sides    = std::min(light(shots.behind, cube, 0.08, 0.93), light(shots.behind, cube, 0.92, 0.93));
    const bool   shadowed = middle < sides * 0.85;

    vkl::println("grain {:.4f}, relief {:.4f}: {}, {}", stone, bumps, textured ? "of stone" : "PLAIN OR MISSING", relief ? "bumpy" : "FLAT");
    vkl::println("lamp in front {:.2f}, behind {:.2f}: {}", bright, dark, lit ? "lit" : "NOT LIT");
    vkl::println("floor {:.2f} in the middle, {:.2f} at the sides: {}", middle, sides, shadowed ? "a shadow" : "NO SHADOW");
    return textured && relief && lit && shadowed;
}
