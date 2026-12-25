#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
// A piece of confetti an instance, two triangles each.
#include "world.glsl"

layout(push_constant) uniform Draw {
  int first;  // Of the pieces.
  int alone;  // 1 into the picture the glass bends (glass.frag.glsl).
} draw;

layout(location = 0) out vec2 spot;
layout(location = 1) out vec3 place;
layout(location = 2) flat out vec3 facing;
layout(location = 3) flat out vec4 color;

void main() {
  const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0),
                                  vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(1.0, 1.0));
  int which = draw.first + gl_InstanceIndex;
  vec4 at = world.pieces[which].at;
  vec4 turn = world.pieces[which].turn;
  spot = kCorners[gl_VertexIndex];
  color = world.pieces[which].color;
  vec2 size = at.w * vec2(1.0, mix(0.58, 1.0, color.w));
  facing = turned(turn, vec3(0.0, 0.0, 1.0));
  place = at.xyz + turned(turn, vec3(spot * size, 0.0));
  gl_Position = (draw.alone == 1 ? world.view_from_world : world.clip_from_world) * vec4(place, 1.0);
  gl_Position.z = 0.0;  // No depth here.
}
