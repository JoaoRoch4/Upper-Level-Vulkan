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

    /** Once GLES has answered: exits with 0 if the window shows a cube that the lamp lights, and its shadow. */
    void check(QQuickWindow& window)
    {
        auto* cube = window.findChild<GlesCube*>();
        Q_ASSERT(cube != nullptr);   // Main.qml has one

        QObject::connect(cube, &GlesCube::driverChanged, &window, [&window, cube]
        {
            const QImage in_front = shot(window, *cube, 90);
            const QImage behind   = shot(window, *cube, 270);

            const bool gles = cube->driver().startsWith(QLatin1StringView{ "OpenGL ES" });
            // The face in the middle is blue; without the cube the wall would be there, and the lamp makes it yellowish
            const QColor face  = pixel(in_front, *cube, 0.5, 0.5);
            const bool   drawn = face.blueF() > face.redF();
            const double dark  = pixel(behind, *cube, 0.5, 0.5).lightnessF();
            const bool   lit   = face.lightnessF() > dark * 1.5;
            // From behind, the shadow falls on the floor towards the viewer. The middle of the floor is the
            // nearest to the lamp, so only a shadow makes it darker than the sides
            const double middle   = pixel(behind, *cube, 0.5, 0.93).lightnessF();
            const double sides    = std::min(pixel(behind, *cube, 0.08, 0.93).lightnessF(), pixel(behind, *cube, 0.92, 0.93).lightnessF());
            const bool   shadowed = middle < sides * 0.85;

            vkl::println("{}\nGLES {}, cube {}", cube->driver().toStdString(), gles ? "yes" : "NO", drawn ? "drawn" : "MISSING");
            vkl::println("lamp in front {:.2f}, behind {:.2f}: {}", face.lightnessF(), dark, lit ? "lit" : "NOT LIT");
            vkl::println("floor {:.2f} in the middle, {:.2f} at the sides: {}", middle, sides, shadowed ? "a shadow" : "NO SHADOW");
            QCoreApplication::exit(gles && drawn && lit && shadowed ? 0 : exit_wrong_picture);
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
