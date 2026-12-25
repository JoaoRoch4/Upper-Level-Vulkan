// SPDX-License-Identifier: BSD-3-Clause
// OwlView's src/presentation/demo, unchanged below this line: change it there first.

#ifndef CUBEWORLD_H
#define CUBEWORLD_H

#include <QMatrix4x4>
#include <QPointF>
#include <QQuaternion>
#include <QRandomGenerator>
#include <QSizeF>
#include <QVector3D>
#include <QVector4D>
#include <QtTypes>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace owl::presentation::demo {

/**
 * The demo's world (the user, 2026-12-24: "você abre um cubo que dá para
 * girar com o touch, com a pinça ele vai para mais perto ou para mais
 * longe. Aí você pode colocar um confete também caindo no cubo"): a rounded
 * cube the fingers turn, and confetti that lands on it, turns with it and
 * slides off once it leans. No GL here: CubeView draws it.
 *
 * The cube is at the origin, 2 units wide; y is up and the eye looks a
 * little down at it. Moved by step() alone, however often it is called.
 */
class CubeWorld {
 public:
  /** As many as the shaders' block holds (cube_world.glsl). */
  static constexpr std::size_t kPieces = 240;
  /** Half the cube, and how round its edges are; the shader's too. */
  static constexpr float kHalf = 1.0F;
  static constexpr float kRound = 0.16F;
  static constexpr float kNearest = 4.2F;
  static constexpr float kFurthest = 20.0F;

  /** A piece of confetti. */
  struct Piece {
    QVector3D at;
    QVector3D going; /**< Units a second. */
    QQuaternion turn;
    QVector3D spin; /**< Radians a second, in the air. */
    QVector3D color;
    float size = 0;     /**< Half its longer side. */
    float lift = 0;     /**< Its own height over the cube: no two flicker. */
    float phase = 0;    /**< Where its flutter is. */
    float age = 0;      /**< Seconds since it appeared. */
    float stay = 0;     /**< How long it lies on the cube before it goes. */
    float lain = 0;     /**< How long it has. */
    bool round = false; /**< A dot, else a strip. */
    bool lying = false; /**< Touching the cube in the last step. */
    /** 0 to 1: it grows in and shrinks out. */
    float shown() const;
  };

  explicit CubeWorld(quint32 seed);

  /** The view's size, in dp: how much of the world a finger's dp is. */
  void setView(QSizeF size);

  /** A finger down: the cube stops, and turns with it. */
  void grab();
  /** The finger moved by this many dp. */
  void turnBy(QPointF moved);
  /** The last finger up: the cube goes on as it was turning. */
  void letGo();
  /** Two fingers: scale times as far apart, turned by degrees, clockwise. */
  void pinchBy(qreal scale, qreal degrees);

  /** seconds go by; a long pause (the app was away) counts as a short one. */
  void step(float seconds);

  const QQuaternion& turned() const { return turned_; }
  /** How fast the cube turns, in radians a second. */
  QVector3D spin() const { return spin_; }
  float distance() const { return distance_; }
  std::span<const Piece> pieces() const { return pieces_; }

  /** The pieces' order of drawing: there is no depth buffer (CubeView). */
  struct Order {
    std::array<std::uint16_t, kPieces> pieces; /**< The furthest first. */
    /** So many of them go before the cube, which may hide them. */
    std::size_t behind = 0;
  };
  Order order() const;

  QVector3D eye() const;
  /** From the world to GL's clip space. */
  QMatrix4x4 clipFromWorld() const;

  /** How far at, in the cube's space, is from its skin; negative inside. */
  static float outside(QVector3D at);
  /** The way out from there. */
  static QVector3D outward(QVector3D at);

 private:
  void tick(float seconds);
  void fall(Piece& piece, float seconds) const;
  void touch(Piece& piece, float seconds) const;
  /** A new life for piece, over the view. */
  void drop(Piece& piece);
  /** Half the view's height, in units, at the cube. */
  float halfHeight() const;
  float between(float least, float most);

  QRandomGenerator random_;
  QSizeF view_{360, 800};
  QQuaternion turned_;
  QVector3D spin_;
  /** What the fingers turned since the last step, in radians. */
  QVector3D asked_;
  float distance_ = 8.0F;
  float clock_ = 0;
  bool held_ = false;
  std::array<Piece, kPieces> pieces_;
};

}  // namespace owl::presentation::demo

#endif  // CUBEWORLD_H
