// SPDX-License-Identifier: BSD-3-Clause
//
// What every shader of the demo includes. World is filled by confetti_cube.cpp,
// once a frame. vkc doesn't see a change here: touch the others after one.
// OwlView's src/presentation/demo/shaders are the same in OpenGL ES: change
// both.

const int kPieces = 240;    // CubeWorld::kPieces.
const float kHalf = 1.0;    // CubeWorld::kHalf.
const float kRound = 0.16;  // CubeWorld::kRound.
const float kPi = 3.14159265;

struct Piece {
  vec4 at;     // Where; w: half its longer side.
  vec4 turn;   // Its quaternion.
  vec4 color;  // Linear light; w: 1 for a dot, 0 for a strip.
};

layout(std140, set = 0, binding = 3) uniform World {
  mat4 clip_from_world;
  mat4 clip_from_view;   // The view: -1 to 1, y up.
  mat4 world_from_cube;
  mat4 view_from_world;
  vec4 eye;              // w: the view's width over its height.
  vec4 to_sun;           // w: the item's opacity.
  vec4 sunlight;         // What a white wall facing the sun sends back; w: 1 for a glass cube.
  vec4 wall[9];          // What one sends back otherwise (Environment::wall).
  Piece pieces[kPieces];
} world;

// The place, from its HDRI (environment.h): two turns side by side, rougher
// level after level.
const float kBrightest = 16.0;  // Environment::kBrightest.
const float kRoughest = 5.0;    // The last level.

vec3 turned(vec4 turn, vec3 at) {
  return at + 2.0 * cross(turn.xyz, cross(turn.xyz, at) + turn.w * at);
}

// What a matte white wall facing n sends back, the sun aside.
vec3 wallFacing(vec3 n) {
  vec3 light = world.wall[0].rgb + world.wall[1].rgb * n.y + world.wall[2].rgb * n.z +
               world.wall[3].rgb * n.x + world.wall[4].rgb * (n.x * n.y) +
               world.wall[5].rgb * (n.y * n.z) + world.wall[6].rgb * (3.0 * n.z * n.z - 1.0) +
               world.wall[7].rgb * (n.x * n.z) + world.wall[8].rgb * (n.x * n.x - n.y * n.y);
  return max(light, 0.0);
}

// Where the light from there is in the place's picture.
vec2 spotOf(vec3 to) {
  return vec2(0.5 + 0.25 * atan(to.x, -to.z) / kPi, acos(clamp(to.y, -1.0, 1.0)) / kPi);
}

vec3 lightIn(vec4 texel) {
  vec3 root = texel.rgb * texel.a;
  return root * root * kBrightest;
}

// Linear light to the screen: bright spots near white, never cut. Then
// premultiplied, as Qt blends.
vec4 shown(vec3 light, float alpha) {
  return vec4(pow(1.0 - exp(-light), vec3(1.0 / 2.2)), 1.0) * alpha * world.to_sun.w;
}

// How far at, in the cube's space, is from its skin (CubeWorld::outside).
float outside(vec3 at) {
  vec3 over = abs(at) - (kHalf - kRound);
  return length(max(over, 0.0)) + min(max(over.x, max(over.y, over.z)), 0.0) - kRound;
}
