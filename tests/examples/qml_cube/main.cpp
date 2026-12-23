// A Qt Quick window with a cube turning on OpenGL ES 3.2, through vkg.
//
//   vkl_example_qml_cube           a window, until it is closed
//   vkl_example_qml_cube --check   the test: holds the cube still, moves the lamp and compares the pictures
#include "gles_cube.hpp"
#include "shaders.hpp"

#include <vkl/log.hpp>

#include <QColor>
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSurfaceFormat>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
{
    constexpr int exit_wrong_picture = 2;

    /** The window with the lamp at that angle. */
    [[nodiscard]] auto shot(QQuickWindow& window, GlesCube& cube, qreal lamp) -> QImage
    {
        cube.setLightAngle(lamp);
        return window.grabWindow();   // draws a frame of its own
    }

    /** One pixel of the item: x and y go from 0 to 1. */
    [[nodiscard]] auto pixel(const QImage& shot, const GlesCube& cube, qreal x, qreal y) -> QColor
    {
        return shot.pixelColor((cube.mapToScene({ x * cube.width(), y * cube.height() }) * shot.devicePixelRatio()).toPoint());
    }

    /** How unlike its neighbor each pixel in the middle of the cube is, on average: 0 for a plain color. */
    template <typename Value>
    [[nodiscard]] auto grain(const GlesCube& cube, Value value) -> double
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

    /** Once GLES has answered: exits with 0 if the window shows a rock that the lamp lights, and its shadow. */
    void check(QQuickWindow& window)
    {
        auto* cube = window.findChild<GlesCube*>();
        Q_ASSERT(cube != nullptr);   // Main.qml has one

        QObject::connect(cube, &GlesCube::driverChanged, &window, [&window, cube]
        {
            const QImage in_front = shot(window, *cube, 90);
            const QImage behind   = shot(window, *cube, 270);
            const QImage right    = shot(window, *cube, 40);
            const QImage left     = shot(window, *cube, 140);

            const bool gles = cube->driver().startsWith(QLatin1StringView{ "OpenGL ES" });
            const auto light = [cube](const QImage& picture, qreal x, qreal y) { return static_cast<double>(pixel(picture, *cube, x, y).lightnessF()); };
            // With the lamp behind, only the room's even light reaches this face: what varies is the stone itself
            const double stone    = grain(*cube, [&](qreal x, qreal y) { return light(behind, x, y); });
            const bool   textured = stone > 0.002;
            // Moving the lamp from one side to the other darkens a flat face evenly, whatever is painted on it.
            // On a bumpy one each point has its own answer
            const double bumps  = grain(*cube, [&](qreal x, qreal y) { return light(right, x, y) / light(left, x, y); });
            const bool   relief = bumps > 0.03;

            const double bright = light(in_front, 0.5, 0.5);
            const double dark   = light(behind, 0.5, 0.5);
            const bool   lit    = bright > dark * 1.5;
            // From behind, the shadow falls on the floor towards the viewer. The middle of the floor is the
            // nearest to the lamp, so only a shadow makes it darker than the sides
            const double middle   = pixel(behind, *cube, 0.5, 0.93).lightnessF();
            const double sides    = std::min(pixel(behind, *cube, 0.08, 0.93).lightnessF(), pixel(behind, *cube, 0.92, 0.93).lightnessF());
            const bool   shadowed = middle < sides * 0.85;

            vkl::println("{}\nGLES {}, cube {}", cube->driver().toStdString(), gles ? "yes" : "NO", textured ? "of stone" : "PLAIN OR MISSING");
            vkl::println("grain {:.4f}, relief {:.4f}: {}", stone, bumps, relief ? "bumpy" : "FLAT");
            vkl::println("lamp in front {:.2f}, behind {:.2f}: {}", bright, dark, lit ? "lit" : "NOT LIT");
            vkl::println("floor {:.2f} in the middle, {:.2f} at the sides: {}", middle, sides, shadowed ? "a shadow" : "NO SHADOW");
            QCoreApplication::exit(gles && textured && relief && lit && shadowed ? 0 : exit_wrong_picture);
        }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));   // queued: exec() is running, so exit() works
    }
}

auto main(int argc, char** argv) -> int
{
    if (const std::string error = translate_shaders(); !error.empty())
    {
        vkl::println(stderr, "{}", error);
        return 1;
    }

    // Qt Quick on GLES on a PC too, where it would take desktop OpenGL; on Android this is what it has
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QSurfaceFormat format;
    format.setRenderableType(QSurfaceFormat::OpenGLES);
    format.setVersion(3, 2);
    format.setSamples(4);
    QSurfaceFormat::setDefaultFormat(format);

    const QGuiApplication app{ argc, argv };
    const bool            checking = QCoreApplication::arguments().contains("--check");
    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.setInitialProperties({ { "moving", !checking } });
    engine.loadFromModule("VklCube", "Main");

    if (checking && !engine.rootObjects().isEmpty())
    {
        if (auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst())) check(*window);
    }
    return QCoreApplication::exec();
}
