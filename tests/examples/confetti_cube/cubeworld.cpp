// SPDX-License-Identifier: BSD-3-Clause
// OwlView's src/presentation/demo, unchanged below this line: change it there first.

#include "cubeworld.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <numeric>

namespace owl::presentation::demo {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDegrees = 180.0F / kPi;

/** Half the angle the view's shorter side sees. */
constexpr float kHalfAngle = 16.0F / kDegrees;
/** How far over the horizon the eye is: the cube's top shows. */
constexpr float kEyeUp = 24.0F / kDegrees;

/** The turn it opens with, before any finger. */
constexpr QVector3D kIdleSpin{0, 0.35F, 0};
/** The share of its spin the cube keeps after a second, let go. */
constexpr float kSpinKept = 0.35F;
/** How fast the held cube's spin follows the finger, a second. */
constexpr float kFollow = 25.0F;
constexpr float kMostSpin = 25.0F;

constexpr float kLongestStep = 0.05F;
constexpr float kTick = 1.0F / 90.0F;

constexpr float kGravity = 9.0F;
/** Air on paper: it falls at kGravity / kAir. */
constexpr float kAir = 4.5F;
constexpr float kFlutter = 5.0F;
/** Paper on the cube: it slides once the face leans over 35 degrees. */
constexpr float kFriction = 0.7F;
/** Still, for something lying on the cube, in units a second. */
constexpr float kStill = 0.05F;

constexpr float kGrowing = 0.25F;
constexpr float kShrinking = 0.6F;
/** The confetti falls in a column this wide around the cube. */
constexpr float kColumn = 2.5F;

/** Linear light, so a mix of them stays clean. */
constexpr std::array<QVector3D, 7> kColors{{
    {1.00F, 0.12F, 0.36F},  // Pink.
    {1.00F, 0.62F, 0.10F},  // Yellow.
    {0.08F, 0.68F, 0.80F},  // Cyan.
    {0.34F, 0.20F, 1.00F},  // Violet.
    {0.15F, 0.78F, 0.34F},  // Green.
    {1.00F, 0.30F, 0.08F},  // Orange.
    {0.90F, 0.88F, 1.00F},  // White.
}};

/** The turn by a vector: about it, by its length in radians. */
QQuaternion turnOf(QVector3D by) {
  const float angle = by.length();
  return angle < 1e-6F
             ? QQuaternion()
             : QQuaternion::fromAxisAndAngle(by / angle, angle * kDegrees);
}

}  // namespace

float CubeWorld::Piece::shown() const {
  const float in = std::min(age / kGrowing, 1.0F);
  const float out = std::clamp((stay - lain) / kShrinking, 0.0F, 1.0F);
  return in * out;
}

CubeWorld::CubeWorld(quint32 seed) : random_(seed), spin_(kIdleSpin) {
  // Already raining, not all from the top at once.
  const float top = halfHeight();
  for (std::size_t i = 0; i < pieces_.size(); ++i) {
    Piece& piece = pieces_[i];
    piece.lift = 0.012F + 0.0001F * static_cast<float>(i);
    drop(piece);
    piece.at.setY(between(-top, 2 * top));
    if (outside(turned_.inverted().rotatedVector(piece.at)) < 0.3F) {
      piece.at.setY(piece.at.y() + top);
    }
  }
}

void CubeWorld::setView(QSizeF size) {
  if (!size.isEmpty()) view_ = size;
}

float CubeWorld::between(float least, float most) {
  return least + (most - least) * static_cast<float>(random_.generateDouble());
}

float CubeWorld::halfHeight() const {
  const auto shorter =
      static_cast<float>(std::min(view_.width(), view_.height()));
  return distance_ * std::tan(kHalfAngle) * static_cast<float>(view_.height()) /
         shorter;
}

void CubeWorld::drop(Piece& piece) {
  const float around = between(0, 2 * kPi);
  // Evenly over the disc.
  const float away = kColumn * std::sqrt(between(0, 1));
  // Out of sight, but not so far that a small cube waits for its confetti.
  const float top = std::min(halfHeight(), 9.0F);
  piece.at = {away * std::cos(around), top + between(0.3F, 2.5F),
              away * std::sin(around)};
  piece.going = {0, -kGravity / kAir, 0};
  piece.turn = QQuaternion::fromEulerAngles(between(0, 360), between(0, 360),
                                            between(0, 360));
  piece.spin = {between(-6, 6), between(-6, 6), between(-6, 6)};
  piece.color = kColors[random_.bounded(static_cast<quint32>(kColors.size()))];
  piece.size = between(0.055F, 0.095F);
  piece.phase = between(0, 2 * kPi);
  piece.age = 0;
  piece.stay = between(6, 18);
  piece.lain = 0;
  piece.round = random_.bounded(4) == 0;
  piece.lying = false;
}

void CubeWorld::grab() {
  held_ = true;
  asked_ = {};
  spin_ = {};
}

void CubeWorld::turnBy(QPointF moved) {
  // The skin under the finger goes with it: so many units a dp there, over
  // the cube's radius, however near the cube is.
  const auto shorter =
      static_cast<float>(std::min(view_.width(), view_.height()));
  const float units = 2 * (distance_ - kHalf) * std::tan(kHalfAngle) / shorter;
  const float turn = units / (1.2F * kHalf);
  // About the screen's own axes.
  const QVector3D right{1, 0, 0};
  const QVector3D up{0, std::cos(kEyeUp), -std::sin(kEyeUp)};
  asked_ += right * (static_cast<float>(moved.y()) * turn) +
            up * (static_cast<float>(moved.x()) * turn);
}

void CubeWorld::letGo() { held_ = false; }

void CubeWorld::pinchBy(qreal scale, qreal degrees) {
  if (scale > 0) {
    distance_ =
        std::clamp(distance_ / static_cast<float>(scale), kNearest, kFurthest);
  }
  asked_ -= eye().normalized() * (static_cast<float>(degrees) / kDegrees);
}

void CubeWorld::step(float seconds) {
  const float whole = std::clamp(seconds, 0.0F, kLongestStep);
  if (whole <= 0) return;
  const int ticks = std::max(1, static_cast<int>(std::ceil(whole / kTick)));
  const QVector3D share = asked_ / static_cast<float>(ticks);
  asked_ = {};
  const float each = whole / static_cast<float>(ticks);
  // What the fingers ask turns the cube, and is its spin once they let go:
  // smoothed, and none for a finger that had stopped.
  const QVector3D let_go = spin_;
  if (held_ || !share.isNull()) spin_ = share / each;
  if (spin_.length() > kMostSpin) spin_ = spin_.normalized() * kMostSpin;
  for (int i = 0; i < ticks; ++i) tick(each);
  if (held_) {
    const float along = 1 - std::exp(-kFollow * whole);
    spin_ = let_go + (spin_ - let_go) * along;
  }
}

void CubeWorld::tick(float seconds) {
  clock_ += seconds;
  const QQuaternion by = turnOf(spin_ * seconds);
  turned_ = (by * turned_).normalized();
  if (!held_ && spin_ != kIdleSpin) {
    spin_ *= std::pow(kSpinKept, seconds);
    if (spin_.length() < 0.01F) spin_ = {};
  }

  const float bottom = -std::min(halfHeight(), 9.0F) - 0.5F;
  for (Piece& piece : pieces_) {
    piece.age += seconds;
    fall(piece, seconds);
    touch(piece, seconds);
    if (piece.lying) piece.turn = (by * piece.turn).normalized();
    if (piece.at.y() < bottom || piece.lain >= piece.stay) drop(piece);
  }
}

void CubeWorld::fall(Piece& piece, float seconds) const {
  // The flutter: each its own way, to the side its phase says.
  const float sway =
      piece.lying ? 0 : kFlutter * std::sin(2.6F * clock_ + piece.phase);
  const QVector3D push{sway * std::cos(piece.phase), -kGravity,
                       sway * std::sin(piece.phase)};
  piece.going += (push - piece.going * kAir) * seconds;
  piece.at += piece.going * seconds;
  if (!piece.lying) {
    piece.turn = (turnOf(piece.spin * seconds) * piece.turn).normalized();
  }
}

void CubeWorld::touch(Piece& piece, float seconds) const {
  const QVector3D within = turned_.inverted().rotatedVector(piece.at);
  const float gap = outside(within) - piece.lift;
  // Lying, it holds on over the little hops of a turning face.
  piece.lying = gap < (piece.lying ? 0.02F : 0.0F);
  if (!piece.lying) return;

  const QVector3D out = turned_.rotatedVector(outward(within));
  if (gap < 0) piece.at -= out * gap;
  const QVector3D skin = QVector3D::crossProduct(spin_, piece.at);
  QVector3D past = piece.going - skin;
  const float into = -QVector3D::dotProduct(past, out);
  if (into > 0 && gap <= 0) past += out * into;
  // Friction: what presses the paper to the face holds it there.
  const float held = kFriction * std::max(into, 0.0F);
  const QVector3D along = past - out * QVector3D::dotProduct(past, out);
  const float speed = along.length();
  past -= speed <= held ? along : along * (held / speed);
  piece.going = skin + past;

  piece.lain = speed - held < kStill ? piece.lain + seconds : piece.lain;
  // It comes to lie flat, on the side it landed on.
  const QVector3D facing = piece.turn.rotatedVector({0, 0, 1});
  const QVector3D side = QVector3D::dotProduct(facing, out) < 0 ? -out : out;
  const QQuaternion flat = QQuaternion::rotationTo(facing, side) * piece.turn;
  piece.turn =
      QQuaternion::slerp(piece.turn, flat, 1 - std::exp(-14.0F * seconds));
}

QVector3D CubeWorld::eye() const {
  return QVector3D{0, std::sin(kEyeUp), std::cos(kEyeUp)} * distance_;
}

CubeWorld::Order CubeWorld::order() const {
  Order order{};
  std::ranges::iota(order.pieces, std::uint16_t{0});
  const QVector3D eye = this->eye();
  const QQuaternion cube_from_world = turned_.inverted();
  // The cube is convex: between a piece and the skin's nearest point runs a
  // plane with the whole cube on its other side. From an eye on the piece's
  // side the cube can't hide it; from one on the cube's, it can't hide the
  // cube. So before or after the cube is all there is to know.
  std::array<bool, kPieces> before{};
  std::array<float, kPieces> away{};
  for (std::size_t i = 0; i < kPieces; ++i) {
    const QVector3D at = pieces_[i].at;
    const QVector3D within = cube_from_world.rotatedVector(at);
    const QVector3D out = outward(within);
    const QVector3D skin =
        turned_.rotatedVector(within - out * outside(within));
    before[i] =
        QVector3D::dotProduct(eye - skin, turned_.rotatedVector(out)) > 0;
    away[i] = (eye - at).lengthSquared();
  }
  std::ranges::sort(order.pieces, [&](std::uint16_t a, std::uint16_t b) {
    return before[a] != before[b] ? before[b] : away[a] > away[b];
  });
  order.behind = static_cast<std::size_t>(std::ranges::count(before, false));
  return order;
}

QMatrix4x4 CubeWorld::clipFromWorld() const {
  const auto width = static_cast<float>(view_.width());
  const auto height = static_cast<float>(view_.height());
  const float near = 0.1F;
  const float reach = near * std::tan(kHalfAngle) / std::min(width, height);
  QMatrix4x4 clip;
  clip.frustum(-reach * width, reach * width, -reach * height, reach * height,
               near, 60);
  clip.lookAt(eye(), {}, {0, 1, 0});
  return clip;
}

float CubeWorld::outside(QVector3D at) {
  const float flat = kHalf - kRound;
  const QVector3D over{std::abs(at.x()) - flat, std::abs(at.y()) - flat,
                       std::abs(at.z()) - flat};
  const QVector3D past{std::max(over.x(), 0.0F), std::max(over.y(), 0.0F),
                       std::max(over.z(), 0.0F)};
  return past.length() +
         std::min(std::max({over.x(), over.y(), over.z()}), 0.0F) - kRound;
}

QVector3D CubeWorld::outward(QVector3D at) {
  const float flat = kHalf - kRound;
  const QVector3D inner{std::clamp(at.x(), -flat, flat),
                        std::clamp(at.y(), -flat, flat),
                        std::clamp(at.z(), -flat, flat)};
  const QVector3D out = at - inner;
  if (out.lengthSquared() > 1e-10F) return out.normalized();
  // Deep inside: by the nearest face.
  const QVector3D depth{std::abs(at.x()), std::abs(at.y()), std::abs(at.z())};
  if (depth.x() >= depth.y() && depth.x() >= depth.z()) {
    return {std::copysign(1.0F, at.x()), 0, 0};
  }
  if (depth.y() >= depth.z()) return {0, std::copysign(1.0F, at.y()), 0};
  return {0, 0, std::copysign(1.0F, at.z())};
}

}  // namespace owl::presentation::demo
