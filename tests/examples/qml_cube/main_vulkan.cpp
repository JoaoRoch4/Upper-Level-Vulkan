// The rock cube, its lamp and its shadow drawn by Vulkan, through vkqt.
//
//   vkl_example_qml_cube_vulkan            Main.qml, the same window as the GLES one
//   vkl_example_qml_cube_vulkan --window   the same painter in a QVulkanWindow, without QML
//   ... --check                            the test: looks at the pictures; the validation layer must stay silent
#include "show.hpp"
#include "vulkan_cube.hpp"

#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/log.hpp>

#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace
{
    constexpr auto app_name = "vkl_example_qml_cube_vulkan";

    [[nodiscard]] auto brightness(const QImage& picture, const QPointF& at) -> double { return picture.pixelColor(at.toPoint()).lightnessF(); }

    /** Waits (5 s at most) until the middle of the cube is as bright as it should be with the lamp in front. */
    [[nodiscard]] auto appears(QQuickWindow& window, VulkanCube& cube, double expected) -> bool
    {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 5000)
        {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            const QImage picture = window.isExposed() ? shot(window, cube, 90) : QImage{};
            if (!picture.isNull() && std::abs(brightness(picture, place(window, cube).center()) - expected) < 0.03) return true;
        }
        return false;
    }

    /** Draws that many frames on the screen, one after the other as in an animation: grabbing one would wait for the GPU. */
    [[nodiscard]] auto present(QQuickWindow& window, int frames) -> bool
    {
        int        shown      = 0;
        const auto connection = QObject::connect(&window, &QQuickWindow::frameSwapped, [&] { ++shown; });
        QElapsedTimer clock;
        clock.start();
        while (shown < frames && clock.elapsed() < 5000)
        {
            window.update();
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        QObject::disconnect(connection);
        return shown >= frames;
    }

    /**
     * What an item of the scene graph is for: Qt fades, hides and resizes the picture,
     * and draws it into a layer, with nothing of it in the painter.
     */
    [[nodiscard]] auto behaves(QQuickWindow& window, VulkanCube& cube) -> bool
    {
        const QPointF middle = place(window, cube).center();
        const double  whole  = brightness(shot(window, cube, 90), middle);
        const double  empty  = QColor{ window.color() }.lightnessF();

        cube.setOpacity(0.5);
        const double half = brightness(window.grabWindow(), middle);
        cube.setOpacity(1);
        const bool fades = std::abs(half - (whole + empty) / 2) < 0.03;

        cube.setVisible(false);
        const double hidden = brightness(window.grabWindow(), middle);
        cube.setVisible(true);
        const bool hides = std::abs(hidden - empty) < 0.01;

        auto* const layer = cube.property("layer").value<QObject*>();   // layer.enabled: true
        layer->setProperty("enabled", true);
        const double in_layer = brightness(shot(window, cube, 90), middle);
        const double darker   = brightness(shot(window, cube, 270), middle);   // the layer must notice the new picture
        const bool   layered  = std::abs(in_layer - whole) < 0.03 && darker < whole * 0.7;
        layer->setProperty("enabled", false);

        // Other images, while the frames before still use the old ones. The cube stays in the middle
        bool resizes = true;
        for (const QSize size : { QSize{ 640, 480 }, QSize{ 300, 340 }, QSize{ 480, 420 } })
        {
            window.resize(size);
            QCoreApplication::processEvents();
            resizes = resizes && std::abs(brightness(shot(window, cube, 90), place(window, cube).center()) - whole) < 0.15;
        }

        // An item goes while the window lives, right after a frame that shows it
        bool goes = false;
        {
            VulkanCube extra{ window.contentItem() };
            extra.setSize(cube.size());
            goes = present(window, 3);
        }
        goes = present(window, 3) && goes;

        // A hidden window may lose its scene graph, painter included; shown again, it starts over
        window.hide();
        QCoreApplication::processEvents();
        window.show();
        const bool returns = appears(window, cube, whole);

        // Two windows share the device and its queue. This one dies first, with the other's frames in flight
        bool two = false;
        {
            QQuickWindow other;
            VulkanCube   twin{ other.contentItem() };
            twin.setSize(cube.size());
            other.resize(window.size());
            other.show();
            two = appears(other, twin, whole) && appears(window, cube, whole);
        }

        const auto word = [](bool good) { return good ? "ok" : "WRONG"; };
        vkl::println("opacity {}, visible {}, layer {}, resize {}, item gone {}, shown again {}, two windows {}", word(fades), word(hides),
                     word(layered), word(resizes), word(goes), word(returns), word(two));
        return fades && hides && layered && resizes && goes && returns && two;
    }

    /**
     * Errors that are Qt's own, so far: QVulkanWindow (6.12.1) has a present semaphore for each frame in flight,
     * where the spec wants one for each swapchain image. It signals and waits for them itself, so nothing here
     * can help. The layer's last few messages are all that is remembered: ask after every frame. Any other
     * error, or one of these that went by unseen, fails the test.
     */
    [[nodiscard]] auto errors_of_qt() -> std::uint32_t
    {
        static std::uint32_t count = 0;
        count += static_cast<std::uint32_t>(std::ranges::count_if(vkl::debug::take_recent(), [](const std::string& message) {
            return message.contains("VUID-vkQueueSubmit-pSignalSemaphores-00067") && message.contains("in use by VkSwapchainKHR");
        }));
        return count;
    }

    /** A picture of the window with the lamp at that angle: grab() draws one more frame and gives it back right there. */
    [[nodiscard]] auto shot(CubeWindow& window, qreal lamp) -> QImage
    {
        window.set({ .light_angle = static_cast<float>(lamp) });
        QImage picture = window.grab();
        static_cast<void>(errors_of_qt());
        return picture;
    }

    [[nodiscard]] auto show_window(bool checking) -> int
    {
        auto instance = vkqt::Instance::create(vkl::GpuFactory{}.app_name(app_name));
        if (!instance)
        {
            vkl::println(stderr, "{}", vke::to_string(instance.error()));
            return 1;
        }
        CubeWindow window{ **instance };
        window.resize(480, 420);
        window.show();

        QTimer        turning;
        QElapsedTimer clock;
        clock.start();
        QObject::connect(&turning, &QTimer::timeout, &window, [&] {
            const auto seconds = static_cast<float>(clock.elapsed()) / 1000;
            window.set({ .angle = std::fmod(seconds * 45, 360.0F), .light_angle = 360 - std::fmod(seconds * 90, 360.0F) });   // Main.qml's pace
        });
        if (!checking)
        {
            turning.start(16);
            return QCoreApplication::exec();
        }

        QObject::connect(&window, &CubeWindow::driverChanged, &window, [&] {
            vkl::println("{}", window.driver().toStdString());
            const Shots shots = take_shots([&](qreal lamp) { return shot(window, lamp); });
            const bool  seen  = window.driver().contains("Vulkan") && judge(shots, QRectF{ shots.in_front.rect() });
            window.resize(640, 480);
            QCoreApplication::processEvents();
            const QImage bigger  = shot(window, 90);
            const bool   resizes = bigger.width() > shots.in_front.width();

            // Hidden, it gives the device up; shown again, Qt makes another and the vkl moves in once more
            window.hide();
            QCoreApplication::processEvents();
            const bool gone = !vkl::global::gpu;
            window.show();
            clock.restart();
            while (!window.isValid() && clock.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            const bool returns = gone && vkl::global::gpu && shot(window, 90) == bigger;
            vkl::println("resize {}, shown again {}", resizes ? "ok" : "WRONG", returns ? "ok" : "WRONG");
            QCoreApplication::exit(seen && resizes && returns ? 0 : exit_wrong_picture);
        }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
        return QCoreApplication::exec();
    }

    [[nodiscard]] auto show_quick() -> int
    {
        const auto quick = vkqt::Quick::start(vkl::GpuFactory{}.app_name(app_name));
        if (!quick)
        {
            vkl::println(stderr, "{}", vke::to_string(quick.error()));
            return 1;
        }
        return show<VulkanCube>(QLatin1StringView{ "Vulkan" }, behaves);
    }
}

auto main(int argc, char** argv) -> int
{
    const QGuiApplication app{ argc, argv };
    const bool            checking = QCoreApplication::arguments().contains("--check");
    const bool            plain    = QCoreApplication::arguments().contains("--window");
    const int             result   = plain ? show_window(checking) : show_quick();

    // Counted to the very end: the windows, the device and the instance are gone by now
    const std::uint32_t errors = vkl::debug::stats().errors - (plain ? errors_of_qt() : 0);
    if (errors > 0) vkl::println("the validation layer reported {} errors", errors);
    return result == 0 && errors > 0 ? 1 : result;
}
