// A Qt Quick window with a cube turning on OpenGL ES 3.2, through vkg.
//
//   vkl_example_qml_cube           a window, until it is closed
//   vkl_example_qml_cube --check   the test: holds the cube still, moves the lamp and compares the pictures
#include "gles_cube.hpp"
#include "shaders.hpp"

#include <vkl/log.hpp>

#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSurfaceFormat>
#include <cstdio>

namespace
{
    constexpr int exit_no_cube = 2;

    /** How light the middle of the cube is, with the lamp at that angle. */
    [[nodiscard]] auto lightness(QQuickWindow& window, GlesCube& cube, qreal lamp) -> double
    {
        cube.setLightAngle(lamp);
        const QImage  shot   = window.grabWindow();   // draws a frame of its own
        const QPointF middle = cube.mapToScene(cube.boundingRect().center()) * shot.devicePixelRatio();
        return shot.pixelColor(middle.toPoint()).lightnessF();
    }

    /** Once GLES has answered: exits with 0 if the window shows a cube that the lamp lights. */
    void check(QQuickWindow& window)
    {
        auto* cube = window.findChild<GlesCube*>();
        Q_ASSERT(cube != nullptr);   // Main.qml has one

        QObject::connect(cube, &GlesCube::driverChanged, &window, [&window, cube]
        {
            const double background = window.color().lightnessF();
            const double in_front   = lightness(window, *cube, 90);
            const double behind     = lightness(window, *cube, 270);
            const bool   gles       = cube->driver().startsWith(QLatin1StringView{ "OpenGL ES" });
            const bool   drawn      = behind > background + 0.02;
            const bool   lit        = in_front > behind * 1.5;
            vkl::println("{}\nGLES {}, cube {}, lamp in front {:.2f}, behind {:.2f}: {}", cube->driver().toStdString(), gles ? "yes" : "NO", drawn ? "drawn" : "MISSING",
                         in_front, behind, lit ? "lit" : "NOT LIT");
            QCoreApplication::exit(gles && drawn && lit ? 0 : exit_no_cube);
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
