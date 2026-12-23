// A Qt Quick window with a cube turning on OpenGL ES 3.2, through vkg.
//
//   vkl_example_qml_cube           a window, until it is closed
//   vkl_example_qml_cube --check   the test: holds the cube still, moves the lamp and looks at the pictures
#include "gles_cube.hpp"
#include "shaders.hpp"
#include "show.hpp"

#include <vkl/log.hpp>

#include <QGuiApplication>
#include <QSGRendererInterface>
#include <QSurfaceFormat>
#include <cstdio>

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
    return show<GlesCube>(QLatin1StringView{ "OpenGL ES" }, [](QQuickWindow&, GlesCube&) { return true; });
}
