// OwlView's demo in Vulkan: a stone cube under falling confetti, lit by an HDRI.
//
//   vkl_example_confetti_cube           drag, pinch or scroll; the right button changes day and night
//   vkl_example_confetti_cube --check   the test: moves it, looks at the pictures, and the validation
//                                       layer must stay silent ($VKL_CUBE_SHOTS=<folder> keeps them)
#include "confetti_cube.hpp"

#include <vkl/debug.hpp>
#include <vkl/log.hpp>

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <cmath>
#include <cstdio>

namespace
{
    constexpr int exit_wrong_picture = 2;

    /** How far apart two pictures are, 0 to 1, in a square of 40 around that part of them. */
    [[nodiscard]] auto apart(const QImage& a, const QImage& b, const QPointF& at) -> double
    {
        constexpr int side = 20;
        const QPoint  middle{ qRound(at.x() * a.width()), qRound(at.y() * a.height()) };
        double        sum = 0;
        for (int dy = -side; dy < side; ++dy)
        {
            for (int dx = -side; dx < side; ++dx)
            {
                const QColor one   = a.pixelColor(middle + QPoint{ dx, dy });
                const QColor other = b.pixelColor(middle + QPoint{ dx, dy });
                sum += std::abs(one.redF() - other.redF()) + std::abs(one.greenF() - other.greenF()) + std::abs(one.blueF() - other.blueF());
            }
        }
        return sum / (12.0 * side * side);
    }

    [[nodiscard]] auto shot(QQuickWindow& window, const QString& name) -> QImage
    {
        QImage        picture = window.grabWindow();
        const QString folder  = qEnvironmentVariable("VKL_CUBE_SHOTS");
        if (!folder.isEmpty() && !picture.save(folder + "/confetti-" + name + ".png")) vkl::println("couldn't keep {}", name.toStdString());
        return picture;
    }

    void pass(ConfettiCube& cube, double seconds)
    {
        constexpr double tick = 1.0 / 60;
        for (double gone = 0; gone < seconds; gone += tick) cube.advance(tick);
    }

    [[nodiscard]] auto check(QQuickWindow& window, ConfettiCube& cube) -> bool
    {
        constexpr QPointF middle{ 0.5, 0.5 };
        constexpr QPointF corner{ 0.08, 0.88 };   // never the cube

        const QImage bare = shot(window, "bare");   // of glass
        pass(cube, 8);   // the confetti falls and lands
        const QImage day = shot(window, "day");
        cube.setGlass(false);
        const QImage stone = shot(window, "stone");
        cube.setNight(true);
        const QImage night = shot(window, "night");
        cube.pinchBy(1.5, 0);
        const QImage close = shot(window, "close");
        cube.setGlass(true);
        const QImage glass = shot(window, "glass");
        cube.grab();
        cube.turnBy(90, 40);
        pass(cube, 0.3);
        const QImage turned = shot(window, "turned");

        const bool moves   = apart(bare, day, middle) > 0.01;
        const bool places  = apart(stone, night, corner) > 0.03;
        const bool nearer  = apart(night, close, { 0.5, 0.75 }) > 0.03 && apart(night, close, corner) < 0.03;
        const bool materials = apart(day, stone, middle) > 0.05 && apart(day, stone, corner) < 0.005 && apart(close, glass, middle) > 0.05;
        const bool turning = apart(glass, turned, middle) > 0.01;
        const auto word    = [](bool good) { return good ? "ok" : "WRONG"; };
        vkl::println("{}", cube.driver().toStdString());
        vkl::println("confetti {}, glass and stone {}, day and night {}, closer {}, turned {}", word(moves), word(materials), word(places), word(nearer), word(turning));
        return cube.driver().contains("Vulkan") && moves && materials && places && nearer && turning;
    }

    [[nodiscard]] auto show() -> int
    {
        const auto quick = vkqt::Quick::start(vkl::GpuFactory{}.app_name("vkl_example_confetti_cube"));
        if (!quick)
        {
            vkl::println(stderr, "{}", vke::to_string(quick.error()));
            return 1;
        }
        const bool            checking = QCoreApplication::arguments().contains("--check");
        QQmlApplicationEngine engine;
        QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, qApp, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
        engine.setInitialProperties({ { "moving", !checking } });
        engine.loadFromModule("VklConfetti", "Main");
        if (!checking || engine.rootObjects().isEmpty()) return QCoreApplication::exec();

        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        auto* cube   = window->findChild<ConfettiCube*>();
        Q_ASSERT(cube != nullptr);   // Main.qml has one
        QElapsedTimer clock;
        clock.start();
        while ((!cube->ready() || cube->driver().isEmpty()) && cube->broken().isEmpty() && clock.elapsed() < 30000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (!cube->ready())
        {
            vkl::println(stderr, "not ready: {}", cube->broken().toStdString());
            return 1;
        }
        return check(*window, *cube) ? 0 : exit_wrong_picture;
    }
}

auto main(int argc, char** argv) -> int
{
    const QGuiApplication app{ argc, argv };
    const int             result = show();
    const std::uint32_t   errors = vkl::debug::stats().errors;   // counted to the end: the window and the device are gone
    if (errors > 0) vkl::println("the validation layer reported {} errors", errors);
    return result == 0 && errors > 0 ? 1 : result;
}
