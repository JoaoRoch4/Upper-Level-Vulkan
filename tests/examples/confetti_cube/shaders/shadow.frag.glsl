#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
#include "world.glsl"

layout(location = 0) in vec2 spot;
layout(location = 1) in vec3 at;
layout(location = 2) flat in vec3 shadow;
layout(location = 0) out vec4 pixel;

void main() {
  // None where the round edge has left the face's plane.
  float on = 1.0 - smoothstep(0.004, 0.05, outside(at));
  float dark = shadow.z * (1.0 - smoothstep(shadow.x, shadow.y, length(spot))) * on;
  dark *= mix(1.0, 0.35, world.sunlight.w);  // Glass has little of its own to darken.
  pixel = vec4(0.0, 0.0, 0.0, dark * world.to_sun.w);
}
