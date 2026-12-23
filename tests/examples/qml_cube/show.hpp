#pragma once
// What the two programs share around their own cube item: Main.qml in a window,
// until it is closed, or with --check until the test has seen it.

#include "judge.hpp"

#include <vkl/log.hpp>

#include <QCoreApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QString>
#include <Qt>

inline constexpr int exit_wrong_picture = 2;

/** The window with the lamp at that angle: grabWindow() draws a frame of its own. */
template <typename CubeItem>
[[nodiscard]] auto shot(QQuickWindow& window, CubeItem& cube, qreal lamp) -> QImage
{
    cube.setLightAngle(lamp);
    return window.grabWindow();
}

/** The item's place in a grabbed picture. */
template <typename CubeItem>
[[nodiscard]] auto place(const QQuickWindow& window, const CubeItem& cube) -> QRectF
{
    const qreal  ratio = window.effectiveDevicePixelRatio();
    const QRectF rect  = cube.mapRectToScene(cube.boundingRect());
    return { rect.topLeft() * ratio, rect.size() * ratio };
}

/**
 * 'driver': a word the item's driver text must have, to know who really drew.
 * 'more': bool(QQuickWindow&, CubeItem&), what else the program wants to see in its test.
 */
template <typename CubeItem, typename More>
[[nodiscard]] auto show(QLatin1StringView driver, More more) -> int
{
    const bool            checking = QCoreApplication::arguments().contains("--check");
    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, qApp, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.setInitialProperties({ { "moving", !checking } });
    engine.loadFromModule("VklCube", "Main");
    if (!checking || engine.rootObjects().isEmpty()) return QCoreApplication::exec();

    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    auto* cube   = window->findChild<CubeItem*>();
    Q_ASSERT(cube != nullptr);   // Main.qml has one

    // The item says who draws once it has drawn. Queued: exec() is running, so exit() works
    QObject::connect(cube, &CubeItem::driverChanged, window, [=] {
        const bool right_one = cube->driver().contains(driver);
        vkl::println("{}{}", cube->driver().toStdString(), right_one ? "" : ": NOT THE DRIVER ASKED FOR");
        const Shots shots = take_shots([&](qreal lamp) { return shot(*window, *cube, lamp); });
        const bool  seen  = judge(shots, place(*window, *cube));
        QCoreApplication::exit(right_one && seen && more(*window, *cube) ? 0 : exit_wrong_picture);
    }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    return QCoreApplication::exec();
}
