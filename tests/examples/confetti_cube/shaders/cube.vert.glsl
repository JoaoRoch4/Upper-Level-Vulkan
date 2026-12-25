#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
// The rounded cube, made here with no buffer of vertices: six faces, each a
// grid whose outer lines bend around the edges (confetti_cube.cpp's
// kCubeVertices).
#include "world.glsl"

const int kBend = 5;               // Quads around each edge.
const int kSteps = 2 * kBend + 1;  // Quads across a face.

layout(location = 0) out vec3 place;    // In the world.
layout(location = 1) out vec3 facing;
layout(location = 2) out vec3 along_u;  // The face's right, in the world.
layout(location = 3) out vec2 spot;     // On the stone's picture.

float line(int at) {
  float even = kHalf - kRound;
  return at <= kBend ? mix(-kHalf, -even, float(at) / float(kBend))
                     : mix(even, kHalf, float(at - kBend - 1) / float(kBend));
}

void main() {
  const ivec2 kCorners[6] = ivec2[](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1),
                                    ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));
  // Each face's right and up, seen from outside; right x up is out.
  const vec3 kRight[6] = vec3[](vec3(0, 0, -1), vec3(0, 0, 1), vec3(1, 0, 0),
                                vec3(1, 0, 0), vec3(1, 0, 0), vec3(-1, 0, 0));
  const vec3 kUp[6] = vec3[](vec3(0, 1, 0), vec3(0, 1, 0), vec3(0, 0, -1),
                             vec3(0, 0, 1), vec3(0, 1, 0), vec3(0, 1, 0));
  int quad = gl_VertexIndex / 6;
  int face = quad / (kSteps * kSteps);
  ivec2 cell = ivec2(quad % kSteps, (quad / kSteps) % kSteps) + kCorners[gl_VertexIndex % 6];
  vec2 on = vec2(line(cell.x), line(cell.y));
  vec3 at = kRight[face] * on.x + kUp[face] * on.y + cross(kRight[face], kUp[face]) * kHalf;
  // The picture's first row is its top.
  spot = vec2(0.5 + 0.5 * on.x, 0.5 - 0.5 * on.y);

  // Every point of the sharp cube goes to the round one's skin.
  vec3 inner = clamp(at, -(kHalf - kRound), kHalf - kRound);
  vec3 way = normalize(at - inner);
  place = (world.world_from_cube * vec4(inner + kRound * way, 1.0)).xyz;
  facing = mat3(world.world_from_cube) * way;
  along_u = mat3(world.world_from_cube) * kRight[face];
  gl_Position = world.clip_from_world * vec4(place, 1.0);
}
