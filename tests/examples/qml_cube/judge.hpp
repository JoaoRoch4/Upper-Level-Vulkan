#pragma once
// The test of both windows: looks at pictures of the cube and says whether a
// lamp lights a rock and casts its shadow, whoever drew it.

#include <QImage>
#include <QRectF>

/** The same cube, held still, with the lamp in four places. */
struct Shots
{
    QImage in_front;
    QImage behind;
    QImage right;
    QImage left;
};

/** 'shoot' gives a picture of the window with the lamp at that many degrees. */
template <typename Shoot>
[[nodiscard]] auto take_shots(Shoot shoot) -> Shots
{
    Shots shots;
    shots.in_front = shoot(90);
    shots.behind   = shoot(270);
    shots.right    = shoot(40);
    shots.left     = shoot(140);
    return shots;
}

/** 'cube': the item's place in the pictures, in pixels. Prints what it measured. $VKL_CUBE_SHOTS: a folder to save them in. */
[[nodiscard]] auto judge(const Shots& shots, const QRectF& cube) -> bool;
