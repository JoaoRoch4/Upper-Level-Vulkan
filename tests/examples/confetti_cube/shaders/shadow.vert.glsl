#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
// The shadow each piece casts on the cube: where the sun's ray through it
// meets a face, a soft spot, wider and fainter the further the piece is, and
// longer the lower the sun is over the face.
#include "world.glsl"

layout(location = 0) out vec2 spot;         // From the middle, in units.
layout(location = 1) out vec3 at;           // In the cube's space.
layout(location = 2) flat out vec3 shadow;  // Dark up to here, none from here, how dark.

const float kLongest = 2.5;  // Times as long as wide.

void main() {
  const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0),
                                  vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(1.0, 1.0));
  gl_Position = vec4(2.0, 2.0, 2.0, 1.0);  // Out of the view.
  spot = vec2(0.0);
  at = vec3(0.0);
  shadow = vec3(0.0);
  vec4 piece = world.pieces[gl_InstanceIndex].at;
  mat3 cube_from_world = transpose(mat3(world.world_from_cube));
  vec3 from = cube_from_world * piece.xyz;
  vec3 ray = -(cube_from_world * world.to_sun.xyz);
  ray += vec3(1e-4) * (step(0.0, ray) * 2.0 - 1.0);
  // Into the last of the three pairs of faces, before out of the first.
  vec3 enter = (-kHalf * sign(ray) - from) / ray;
  vec3 leave = (kHalf * sign(ray) - from) / ray;
  float far = max(enter.x, max(enter.y, enter.z));
  if (piece.w <= 0.0 || far < -0.05 || far > min(leave.x, min(leave.y, leave.z))) return;
  vec3 n = -sign(ray) * vec3(equal(enter, vec3(far)));
  vec3 middle = from + ray * far;
  if (dot(cube_from_world * world.eye.xyz - middle, n) <= 0.0) return;  // Seen from inside.

  float soft = 0.012 + 0.10 * max(far, 0.0);  // The sun isn't a point.
  float size = 0.8 * piece.w;
  // Only the sun's share of the light on that face goes.
  float down = -dot(ray, n);
  vec3 sun = world.sunlight.rgb * down;
  float share = dot(sun, vec3(1.0)) /
                max(dot(sun + wallFacing(mat3(world.world_from_cube) * n), vec3(1.0)), 1e-4);
  shadow = vec3(max(size - soft, 0.0), size + soft, share * pow(size / (size + 0.6 * soft), 2.0));
  spot = kCorners[gl_VertexIndex] * shadow.y;
  // Along the ray's way over the face, and across it.
  vec3 along = normalize(ray + n * down + n.yzx * 1e-3);
  at = middle + along * spot.x * min(1.0 / max(down, 1e-3), kLongest) + cross(n, along) * spot.y;
  gl_Position = world.clip_from_world * (world.world_from_cube * vec4(at, 1.0));
}
