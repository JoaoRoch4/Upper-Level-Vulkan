// SPDX-License-Identifier: BSD-3-Clause
// OwlView's src/presentation/demo, unchanged below this line: change it there first.

#ifndef ENVIRONMENT_H
#define ENVIRONMENT_H

#include <QVector3D>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace owl::presentation::demo {

/** A picture of light: linear, with no top, rows from the top. */
struct LightPicture {
  int width = 0;
  int height = 0;
  std::vector<QVector3D> texels;

  const QVector3D& at(int x, int y) const {
    return texels[(static_cast<std::size_t>(y) *
                   static_cast<std::size_t>(width)) +
                  static_cast<std::size_t>(x)];
  }
};

/**
 * A Radiance .hdr (RGBE, flat or run-length encoded, rows from the top), the
 * format HDRIs come in; nothing if file isn't a whole one. An .exr is made
 * one by textures/make_hdr.py.
 */
std::optional<LightPicture> readHdr(std::span<const std::byte> file);

/**
 * The light of a place, from its HDRI (the user, 2026-12-25: "faz um suporte
 * a HDRI"): a picture of all directions, twice as wide as high (its middle
 * column is ahead, -z; its rows go from straight up to straight down). Made
 * once, off the GUI's thread; the shaders read it (cube_world.glsl).
 *
 * What is far brighter than the rest, the sun, becomes a lamp of its own: it
 * casts the shadows, and the blurred pictures keep no fireflies.
 */
struct Environment {
  /** One turn's texels across the sharpest level; half as many down. */
  static constexpr int kAcross = 1024;
  /** The levels: each half the one before, and rougher, up to 1. */
  static constexpr int kLevels = 6;
  /** The brightest a texel holds. */
  static constexpr float kBrightest = 16.0F;

  /**
   * What a mirror of that roughness sees, two turns side by side, ahead in
   * the middle (no seam from a quarter to three quarters): RGBA8, the light
   * being (rgb * a)^2 * kBrightest.
   */
  struct Level {
    int width = 0;
    int height = 0;
    std::vector<std::byte> bytes;
  };
  std::array<Level, kLevels> levels;

  /**
   * What a matte white wall facing n sends back, the sun aside: c[0] + c[1]y
   * + c[2]z + c[3]x + c[4]xy + c[5]yz + c[6](3z^2-1) + c[7]xz + c[8](x^2-y^2).
   */
  std::array<QVector3D, 9> wall;
  QVector3D wallFacing(QVector3D n) const;

  QVector3D to_sun;   /**< Towards it. */
  QVector3D sunlight; /**< What a white wall facing it sends back. */

  /**
   * The light of picture, turned about the vertical so that its sun is
   * where the cube's front is lit, and exposed so that a white wall facing
   * that sun sends back exposed. picture must be 2:1.
   */
  static std::optional<Environment> of(const LightPicture& picture,
                                       float exposed);

  /** Towards the middle of the texel at (x, y) of a picture that size. */
  static QVector3D direction(float x, float y, int width, int height);
};

}  // namespace owl::presentation::demo

#endif  // ENVIRONMENT_H
