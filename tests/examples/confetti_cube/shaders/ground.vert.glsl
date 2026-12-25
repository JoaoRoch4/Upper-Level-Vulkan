#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
// Behind everything: two triangles over the whole view.
#include "world.glsl"

layout(location = 0) out vec2 at;  // -1 to 1, y up.

void main() {
  const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0),
                                  vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(1.0, 1.0));
  at = kCorners[gl_VertexIndex];
  gl_Position = world.clip_from_view * vec4(at, 0.0, 1.0);
}
