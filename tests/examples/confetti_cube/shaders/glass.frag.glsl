#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
// The cube of glass (the user, 2026-12-25: "faz com material de vidro").
// Each pixel follows its ray of light back: some of it is mirrored by the
// skin, the rest bends in, crosses the cube, and at each wall it meets, some
// goes out to the place and the rest stays inside.
#include "world.glsl"

layout(set = 0, binding = 4) uniform sampler2D place_map;
layout(set = 0, binding = 5) uniform sampler2D behind_map;  // The confetti behind the cube, alone.

layout(location = 0) in vec3 place;
layout(location = 0) out vec4 pixel;

const float kGlass = 1.5;                       // How much it bends light.
const float kSpread = 0.008;                    // More for blue, less for red.
const vec3 kDims = vec3(0.13, 0.045, 0.06);     // A little of each colour, a unit: thick glass is green.
const int kWalls = 3;                           // As many as a ray is followed to.

// The way out from at, on the skin or near it (CubeWorld::outward).
vec3 outward(vec3 at) {
  float even = kHalf - kRound;
  return normalize(at - clamp(at, -even, even));
}

// How far it is from inside to the skin along way: to the sharp cube's face,
// then back to the round one's. outside() is convex, so Newton's steps never
// pass it.
float crossing(vec3 from, vec3 way) {
  vec3 faces = (kHalf - from * sign(way)) / max(abs(way), 1e-5);
  float far = min(faces.x, min(faces.y, faces.z));
  for (int i = 0; i < 4; ++i) {
    vec3 at = from + way * far;
    far -= outside(at) / max(dot(outward(at), way), 0.05);
  }
  return max(far, 0.0);
}

// Schlick, from the angle on the air's side.
float mirroredShare(float cosine) { return 0.04 + 0.96 * pow(1.0 - clamp(cosine, 0.0, 1.0), 5.0); }

// The place that way, as sharp as the pixel can show: where the glass bends
// a lot, a pixel sees much of it.
vec3 placeAt(vec3 to) {
  float across = length(fwidth(to)) * float(textureSize(place_map, 0).y) / kPi;
  vec3 light = lightIn(textureLod(place_map, spotOf(to), clamp(log2(max(across, 1.0)), 0.0, kRoughest)));
  // The sun isn't in the picture. A pixel that sees much of the place has
  // little of it, or the edges would sparkle.
  float sharp = 700.0 / (1.0 + across * across);
  light += world.sunlight.rgb * 0.05 * sharp * pow(max(dot(to, world.to_sun.xyz), 0.0), sharp);
  return min(light, kBrightest);
}

void main() {
  mat3 cube_from_world = transpose(mat3(world.world_from_cube));
  vec3 at = cube_from_world * place;
  vec3 way = cube_from_world * normalize(place - world.eye.xyz);
  vec3 n = outward(at);
  float edge = dot(n, -way);

  mat3 turn = mat3(world.world_from_cube);
  float kept = mirroredShare(edge);
  vec3 light = placeAt(turn * reflect(way, n)) * kept;

  vec3 left = vec3(1.0 - kept);  // Of the light, still on its way.
  way = refract(way, n, 1.0 / kGlass);
  for (int wall = 0; wall < kWalls; ++wall) {
    float far = crossing(at, way);
    at += way * far;
    left *= exp(-kDims * far);
    n = outward(at);
    vec3 out_way = refract(way, -n, kGlass);
    // Too slanted: nothing goes out.
    bool out_there = dot(out_way, out_way) > 0.0;
    float stays = out_there ? mirroredShare(dot(out_way, n)) : 1.0;
    vec3 to = turn * (out_there ? out_way : way);
    vec3 seen = placeAt(to);
    if (wall == 0) {
      // The colours part a little.
      vec3 red = refract(way, -n, kGlass - kSpread);
      vec3 blue = refract(way, -n, kGlass + kSpread);
      seen.r = placeAt(dot(red, red) > 0.0 ? turn * red : to).r;
      seen.b = placeAt(dot(blue, blue) > 0.0 ? turn * blue : to).b;
      // The confetti behind, about where the ray meets it.
      vec4 met = world.view_from_world * vec4(turn * at + to * 1.6, 1.0);
      vec2 spot = 0.5 + 0.5 * met.xy / max(met.w, 1e-3);
      vec4 piece = texture(behind_map, spot);
      float ahead = smoothstep(0.0, 0.3, dot(to, -normalize(world.eye.xyz)));
      vec2 inside = step(vec2(0.0), spot) * step(spot, vec2(1.0));
      float hides = piece.a * ahead * inside.x * inside.y;
      // Back from the screen's code to light (shown).
      vec3 code = clamp(piece.rgb / max(piece.a, 1e-3), 0.0, 0.99);
      seen = mix(seen, -log(1.0 - pow(code, vec3(2.2))), hides);
    }
    light += left * seen * (1.0 - stays);
    left *= stays;
    way = reflect(way, -n);
  }
  // What is still inside comes from everywhere.
  light += left * wallFacing(turn * way);

  // Its outline fades over the last pixel, as the stone's.
  pixel = shown(light, smoothstep(0.0, max(1.5 * fwidth(edge), 1e-4), edge));
}
