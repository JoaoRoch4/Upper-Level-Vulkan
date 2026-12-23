// A Qt Quick window with a cube turning on OpenGL ES 3.2, through vkg.
//
//   vkl_example_qml_cube               a window, until it is closed
//   vkl_example_qml_cube --frames 60   the test: draws 60 frames, then looks at the picture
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

    /** Ends the program after `frames` frames: 0 if the middle of the window shows a cube on GLES. */
    void check_after(int frames, QQuickWindow* window)
    {
        QObject::connect(window, &QQuickWindow::frameSwapped, window, [window, frames, left = frames] mutable
        {
            if (--left != 0) return;
            const QImage shot   = window->grabWindow();
            const auto   middle = shot.pixelColor(shot.width() / 2, shot.height() * 2 / 5);
            const auto*  item   = window->findChild<GlesCube*>();
            const bool   gles   = item != nullptr && item->driver().startsWith(QLatin1StringView{ "OpenGL ES" });
            const bool   cube   = middle != window->color();
            vkl::println("{} frames: GLES {}, cube {}", frames, gles ? "yes" : "NO", cube ? "drawn" : "MISSING");
            QCoreApplication::exit(gles && cube ? 0 : exit_no_cube);
        });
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
    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("VklCube", "Main");

    const QStringList words = QCoreApplication::arguments();
    if (const qsizetype at = words.indexOf("--frames"); at >= 0 && at + 1 < words.size() && !engine.rootObjects().isEmpty())
    {
        check_after(words[at + 1].toInt(), qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst()));
    }
    return QCoreApplication::exec();
}
