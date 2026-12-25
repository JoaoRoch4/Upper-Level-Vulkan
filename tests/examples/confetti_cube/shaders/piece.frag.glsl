#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
#include "world.glsl"

layout(location = 0) in vec2 spot;
layout(location = 1) in vec3 place;
layout(location = 2) flat in vec3 facing;
layout(location = 3) flat in vec4 color;
layout(location = 0) out vec4 pixel;

void main() {
  // Its edge fades over its last pixel.
  vec2 left = (1.0 - abs(spot)) / max(fwidth(spot), 1e-4);
  float round_left = 1.0 - length(spot);
  float inside = color.w > 0.5 ? round_left / max(fwidth(round_left), 1e-4) : min(left.x, left.y);

  vec3 to_eye = normalize(world.eye.xyz - place);
  // Paper has two sides: the one the eye sees.
  vec3 n = dot(facing, to_eye) < 0.0 ? -facing : facing;
  float lit = dot(n, world.to_sun.xyz);
  // From behind, the sun comes through a little.
  vec3 light = color.rgb * (world.sunlight.rgb * (max(lit, 0.0) + 0.3 * max(-lit, 0.0)) + wallFacing(n));
  light += world.sunlight.rgb * pow(max(dot(n, normalize(world.to_sun.xyz + to_eye)), 0.0), 40.0) * 0.8;
  pixel = shown(light, clamp(inside, 0.0, 1.0));
}
