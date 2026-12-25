// SPDX-License-Identifier: BSD-3-Clause
// OwlView's src/presentation/demo, unchanged below this line: change it there first.

#include "environment.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace owl::presentation::demo {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

/** Bigger than any HDRI the app should open. */
constexpr int kWidest = 8192;

/** Where the sun is put, from ahead and clockwise: behind the eye's right
 * shoulder. */
constexpr float kSunAt = 128.0F * kPi / 180.0F;
/** Brighter than so many times the average is the sun's. */
constexpr float kSunFrom = 8.0F;

/** The tiny mirrors a texel of a blurred level is made of. */
constexpr int kSamples = 48;

float luminance(QVector3D light) {
  return QVector3D::dotProduct(light, {0.2126F, 0.7152F, 0.0722F});
}

/** Walks file's bytes; past the end, it says so and gives zeros. */
class Bytes {
 public:
  explicit Bytes(std::span<const std::byte> file) : left_(file) {}

  std::uint8_t next() {
    if (left_.empty()) {
      short_ = true;
      return 0;
    }
    const auto byte = std::to_integer<std::uint8_t>(left_.front());
    left_ = left_.subspan(1);
    return byte;
  }
  /** Up to the end of the line, which goes too. */
  std::string line() {
    std::string line;
    for (char c = 0; !left_.empty() && line.size() < kLongestLine;) {
      c = static_cast<char>(next());
      if (c == '\n') break;
      line.push_back(c);
    }
    return line;
  }
  bool ranOut() const { return short_; }

 private:
  static constexpr std::size_t kLongestLine = 4096;
  std::span<const std::byte> left_;
  bool short_ = false;
};

using Rgbe = std::array<std::uint8_t, 4>;

/** "-Y 512 +X 1024", the only way round that HDRIs use. */
std::optional<std::pair<int, int>> sizeIn(std::string_view line) {
  constexpr std::string_view kDown = "-Y ";
  constexpr std::string_view kRight = " +X ";
  const auto number = [](std::string_view text) -> int {
    int value = 0;
    const auto* const end = std::to_address(text.end());
    const auto read =
        std::from_chars(std::to_address(text.begin()), end, value);
    return read.ec == std::errc() && read.ptr == end ? value : 0;
  };
  const std::size_t middle = line.find(kRight);
  if (!line.starts_with(kDown) || middle == std::string_view::npos) return {};
  const int height = number(line.substr(kDown.size(), middle - kDown.size()));
  const int width = number(line.substr(middle + kRight.size()));
  if (width <= 0 || height <= 0 || width > kWidest || height > kWidest) {
    return {};
  }
  return std::pair{width, height};
}

/** One row, each of its four channels run-length encoded in turn. */
bool readRuns(Bytes& bytes, std::vector<Rgbe>& row) {
  for (std::size_t channel = 0; channel < 4; ++channel) {
    for (std::size_t x = 0; x < row.size();) {
      const std::uint8_t code = bytes.next();
      const bool run = code > 128;
      const std::size_t count = run ? code - 128U : code;
      if (count == 0 || count > row.size() - x || bytes.ranOut()) return false;
      const std::uint8_t same = run ? bytes.next() : 0;
      for (const std::size_t end = x + count; x < end; ++x) {
        row[x][channel] = run ? same : bytes.next();
      }
    }
  }
  return !bytes.ranOut();
}

QVector3D lightOf(const Rgbe& texel) {
  if (texel[3] == 0) return {};
  const float scale = std::ldexp(1.0F, texel[3] - (128 + 8));
  return QVector3D(texel[0], texel[1], texel[2]) * scale;
}

/** Half of it each way, every texel the four's mean. */
LightPicture halved(const LightPicture& from) {
  LightPicture to{
      .width = from.width / 2, .height = from.height / 2, .texels = {}};
  to.texels.reserve(from.texels.size() / 4);
  for (int y = 0; y < to.height; ++y) {
    for (int x = 0; x < to.width; ++x) {
      to.texels.push_back((from.at(2 * x, 2 * y) + from.at((2 * x) + 1, 2 * y) +
                           from.at(2 * x, (2 * y) + 1) +
                           from.at((2 * x) + 1, (2 * y) + 1)) /
                          4);
    }
  }
  return to;
}

/** width across, each texel the mean of those it covers (or the nearest),
 * and turned: the picture's column shift turns away comes to the first. */
LightPicture fitted(const LightPicture& from, int width, float shift) {
  const int height = width / 2;
  LightPicture to{.width = width, .height = height, .texels = {}};
  to.texels.reserve(static_cast<std::size_t>(width) *
                    static_cast<std::size_t>(height));
  const float step = static_cast<float>(from.width) / static_cast<float>(width);
  const int share = std::max(1, static_cast<int>(std::lround(step)));
  const float turned =
      (shift - std::floor(shift)) * static_cast<float>(from.width);
  for (int y = 0; y < height; ++y) {
    const int top = static_cast<int>(static_cast<float>(y) * step);
    for (int x = 0; x < width; ++x) {
      const int left =
          static_cast<int>((static_cast<float>(x) * step) + turned);
      QVector3D sum;
      for (int dy = 0; dy < share; ++dy) {
        for (int dx = 0; dx < share; ++dx) {
          sum += from.at((left + dx) % from.width,
                         std::min(top + dy, from.height - 1));
        }
      }
      to.texels.push_back(sum / static_cast<float>(share * share));
    }
  }
  return to;
}

/** The solid angle of a texel of row y. */
float shareOfRow(int y, int width, int height) {
  const float down =
      (static_cast<float>(y) + 0.5F) * kPi / static_cast<float>(height);
  return std::sin(down) * (kPi / static_cast<float>(height)) *
         (2 * kPi / static_cast<float>(width));
}

/** The light from there, between the four texels around it. */
QVector3D sample(const LightPicture& picture, QVector3D to) {
  const float u = (std::atan2(to.x(), -to.z()) / (2 * kPi)) + 0.5F;
  const float v = std::acos(std::clamp(to.y(), -1.0F, 1.0F)) / kPi;
  const float x = (u * static_cast<float>(picture.width)) - 0.5F;
  const float y = std::clamp((v * static_cast<float>(picture.height)) - 0.5F,
                             0.0F, static_cast<float>(picture.height - 1));
  const int left = static_cast<int>(std::floor(x));
  const int top = static_cast<int>(y);
  const float across = x - static_cast<float>(left);
  const float down = y - static_cast<float>(top);
  const auto at = [&](int dx, int dy) {
    return picture.at((left + dx + picture.width) % picture.width,
                      std::min(top + dy, picture.height - 1));
  };
  return ((at(0, 0) * (1 - across)) + (at(1, 0) * across)) * (1 - down) +
         ((at(0, 1) * (1 - across)) + (at(1, 1) * across)) * down;
}

/**
 * What a skin of that roughness, seen straight on, mirrors in each
 * direction: GGX's tiny mirrors, evenly spread (Hammersley's points), over
 * source, as small as the result (its texels are means already: few samples
 * do).
 */
LightPicture blurred(const LightPicture& source, float roughness) {
  const float a = roughness * roughness;
  struct Ray {
    QVector3D to; /**< With z out. */
    float weight;
  };
  std::vector<Ray> rays;
  rays.reserve(kSamples);
  for (std::uint32_t i = 0; i < kSamples; ++i) {
    std::uint32_t bits = i;
    float radical = 0;
    for (float digit = 0.5F; bits != 0; bits >>= 1U, digit /= 2) {
      radical += (bits & 1U) != 0 ? digit : 0;
    }
    const float around =
        2 * kPi * (static_cast<float>(i) + 0.5F) / static_cast<float>(kSamples);
    const float cosine =
        std::sqrt((1 - radical) / (1 + (((a * a) - 1) * radical)));
    const float sine = std::sqrt(std::max(0.0F, 1 - (cosine * cosine)));
    const QVector3D half{sine * std::cos(around), sine * std::sin(around),
                         cosine};
    const QVector3D to = half * (2 * cosine) - QVector3D(0, 0, 1);
    if (to.z() > 0) rays.push_back({.to = to, .weight = to.z()});
  }

  LightPicture result{
      .width = source.width, .height = source.height, .texels = {}};
  result.texels.reserve(source.texels.size());
  for (int y = 0; y < source.height; ++y) {
    for (int x = 0; x < source.width; ++x) {
      const QVector3D out = Environment::direction(static_cast<float>(x) + 0.5F,
                                                   static_cast<float>(y) + 0.5F,
                                                   source.width, source.height);
      const QVector3D side = QVector3D::crossProduct(std::abs(out.y()) < 0.99F
                                                         ? QVector3D(0, 1, 0)
                                                         : QVector3D(1, 0, 0),
                                                     out)
                                 .normalized();
      const QVector3D up = QVector3D::crossProduct(out, side);
      QVector3D sum;
      float weight = 0;
      for (const Ray& ray : rays) {
        sum += sample(source,
                      side * ray.to.x() + up * ray.to.y() + out * ray.to.z()) *
               ray.weight;
        weight += ray.weight;
      }
      result.texels.push_back(sum / weight);
    }
  }
  return result;
}

std::byte byteOf(float value) {
  return static_cast<std::byte>(
      std::lround(std::clamp(value, 0.0F, 1.0F) * 255));
}

/** Its bytes, as Environment::Level tells: the turn twice over, ahead in the
 * middle. */
Environment::Level packed(const LightPicture& picture) {
  Environment::Level level{
      .width = 2 * picture.width, .height = picture.height, .bytes = {}};
  level.bytes.reserve(picture.texels.size() * 2 * 4);
  for (int y = 0; y < picture.height; ++y) {
    const std::size_t start = level.bytes.size();
    for (int i = 0; i < picture.width; ++i) {
      const int x = (i + (picture.width / 2)) % picture.width;
      const QVector3D light = picture.at(x, y) / Environment::kBrightest;
      const std::array root{std::sqrt(light.x()), std::sqrt(light.y()),
                            std::sqrt(light.z())};
      // Up, so that no channel passes 1.
      const float most =
          std::ceil(std::clamp(std::ranges::max(root), 1.0F / 255, 1.0F) *
                    255) /
          255;
      for (const float channel : root) {
        level.bytes.push_back(byteOf(channel / most));
      }
      level.bytes.push_back(byteOf(most));
    }
    const std::size_t end = level.bytes.size();
    for (std::size_t i = start; i < end; ++i) {
      level.bytes.push_back(level.bytes[i]);
    }
  }
  return level;
}

/** Environment::wall's nine numbers for picture. */
std::array<QVector3D, 9> wallOf(const LightPicture& picture) {
  std::array<QVector3D, 9> sums{};
  for (int y = 0; y < picture.height; ++y) {
    const float share = shareOfRow(y, picture.width, picture.height);
    for (int x = 0; x < picture.width; ++x) {
      const QVector3D to = Environment::direction(
          static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F,
          picture.width, picture.height);
      const std::array terms{1.0F,
                             to.y(),
                             to.z(),
                             to.x(),
                             to.x() * to.y(),
                             to.y() * to.z(),
                             (3 * to.z() * to.z()) - 1,
                             to.x() * to.z(),
                             (to.x() * to.x()) - (to.y() * to.y())};
      const QVector3D light = picture.at(x, y) * share;
      for (std::size_t i = 0; i < sums.size(); ++i) sums[i] += light * terms[i];
    }
  }
  // Each spherical harmonic's own scale, squared, by what a cosine lobe
  // keeps of its band (pi, 2 pi / 3, pi / 4), over the wall's pi.
  constexpr float kFirst = 1 / (4 * kPi);
  constexpr float kSecond = 3 / (4 * kPi) * (2.0F / 3);
  constexpr float kThird = 15 / (4 * kPi) / 4;
  constexpr std::array kScales{kFirst, kSecond,     kSecond, kSecond,   kThird,
                               kThird, kThird / 12, kThird,  kThird / 4};
  for (std::size_t i = 0; i < sums.size(); ++i) sums[i] *= kScales[i];
  return sums;
}

}  // namespace

std::optional<LightPicture> readHdr(std::span<const std::byte> file) {
  Bytes bytes(file);
  if (!bytes.line().starts_with("#?")) return {};
  bool rgbe = false;
  for (std::string line = bytes.line(); !line.empty(); line = bytes.line()) {
    rgbe |= line == "FORMAT=32-bit_rle_rgbe";
  }
  const auto size = sizeIn(bytes.line());
  if (!rgbe || !size) return {};
  const auto [width, height] = *size;

  LightPicture picture{.width = width, .height = height, .texels = {}};
  std::vector<Rgbe> row(static_cast<std::size_t>(width));
  for (int y = 0; y < height; ++y) {
    const Rgbe first{bytes.next(), bytes.next(), bytes.next(), bytes.next()};
    // A row in runs says so, with its width.
    if (first[0] == 2 && first[1] == 2 && first[2] < 128) {
      if ((first[2] << 8) + first[3] != width || !readRuns(bytes, row)) {
        return {};
      }
    } else {
      row[0] = first;
      for (std::size_t x = 1; x < row.size(); ++x) {
        for (std::uint8_t& channel : row[x]) channel = bytes.next();
      }
    }
    if (bytes.ranOut()) return {};
    for (const Rgbe& texel : row) picture.texels.push_back(lightOf(texel));
  }
  return picture;
}

QVector3D Environment::direction(float x, float y, int width, int height) {
  const float around = ((x / static_cast<float>(width)) - 0.5F) * 2 * kPi;
  const float down = y / static_cast<float>(height) * kPi;
  return {std::sin(down) * std::sin(around), std::cos(down),
          -std::sin(down) * std::cos(around)};
}

QVector3D Environment::wallFacing(QVector3D n) const {
  const float x = n.x();
  const float y = n.y();
  const float z = n.z();
  return wall[0] + (wall[1] * y) + (wall[2] * z) + (wall[3] * x) +
         (wall[4] * (x * y)) + (wall[5] * (y * z)) +
         (wall[6] * ((3 * z * z) - 1)) + (wall[7] * (x * z)) +
         (wall[8] * ((x * x) - (y * y)));
}

std::optional<Environment> Environment::of(const LightPicture& picture,
                                           float exposed) {
  if (picture.width < 2 || picture.width != 2 * picture.height ||
      picture.texels.size() != static_cast<std::size_t>(picture.width) *
                                   static_cast<std::size_t>(picture.height)) {
    return {};
  }

  // The sun: what each texel has over the limit, and where from.
  float whole = 0;
  float solid = 0;
  for (int y = 0; y < picture.height; ++y) {
    const float share = shareOfRow(y, picture.width, picture.height);
    for (int x = 0; x < picture.width; ++x) {
      // The sun's own disc would lift the average it is told by.
      whole += std::min(luminance(picture.at(x, y)), 100.0F) * share;
      solid += share;
    }
  }
  const float most = kSunFrom * whole / solid;
  LightPicture rest = picture;
  QVector3D towards;
  QVector3D excess;
  for (int y = 0; y < picture.height; ++y) {
    const float share = shareOfRow(y, picture.width, picture.height);
    for (int x = 0; x < picture.width; ++x) {
      const QVector3D light = picture.at(x, y);
      const float bright = luminance(light);
      if (bright <= most) continue;
      const QVector3D kept = light * (most / bright);
      rest.texels[(static_cast<std::size_t>(y) *
                   static_cast<std::size_t>(picture.width)) +
                  static_cast<std::size_t>(x)] = kept;
      const QVector3D over = (light - kept) * share;
      excess += over;
      towards +=
          direction(static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F,
                    picture.width, picture.height) *
          luminance(over);
    }
  }

  Environment environment;
  float shift = 0;
  environment.to_sun = {0.6F, 0.7F, 0.5F};
  if (!towards.isNull()) {
    // Turned about the vertical: the sun over the eye's shoulder.
    const float was = std::atan2(towards.x(), -towards.z());
    shift = (was - kSunAt) / (2 * kPi);
    const float flat = std::hypot(towards.x(), towards.z());
    environment.to_sun = {flat * std::sin(kSunAt), towards.y(),
                          -flat * std::cos(kSunAt)};
  }
  environment.to_sun.normalize();
  environment.sunlight = excess / kPi;

  LightPicture level = fitted(rest, kAcross, shift);
  LightPicture small = level;
  while (small.width > 64) small = halved(small);
  environment.wall = wallOf(small);

  const float bright = luminance(environment.sunlight +
                                 environment.wallFacing(environment.to_sun));
  if (!(bright > 0)) return {};
  const float exposure = exposed / bright;
  environment.sunlight *= exposure;
  for (QVector3D& term : environment.wall) term *= exposure;
  for (QVector3D& texel : level.texels) texel *= exposure;

  for (int i = 0; i < kLevels; ++i) {
    // The first two are smoother than a texel of theirs.
    environment.levels[static_cast<std::size_t>(i)] =
        packed(i < 2 ? level
                     : blurred(level, static_cast<float>(i) /
                                          static_cast<float>(kLevels - 1)));
    if (i + 1 < kLevels) level = halved(level);
  }
  return environment;
}

}  // namespace owl::presentation::demo
