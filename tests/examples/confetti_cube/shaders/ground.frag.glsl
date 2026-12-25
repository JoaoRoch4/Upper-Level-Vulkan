#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
// The place itself, out of focus.
#include "world.glsl"

layout(set = 0, binding = 4) uniform sampler2D place_map;

layout(location = 0) in vec2 at;
layout(location = 0) out vec4 pixel;

const float kHalfAngle = 0.28675;  // tan(CubeWorld's kHalfAngle), the shorter side's.

// Less than one of the screen's steps: a slow gradient shows no bands.
float grain(vec2 at) {
  return (fract(52.9829189 * fract(dot(at, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0;
}

// The picture is wider than the view by far: a texel is many pixels. A cubic
// curve through them, in four reads, where a straight one would show them.
vec3 smoothly(vec2 spot, float level) {
  vec2 size = vec2(textureSize(place_map, int(level)));
  vec2 texel = spot * size - 0.5;
  vec2 f = fract(texel);
  vec2 base = texel - f + 0.5;
  vec2 g = 1.0 - f;
  vec2 w0 = g * g * g / 6.0;
  vec2 w1 = (4.0 + f * f * (3.0 * f - 6.0)) / 6.0;
  vec2 w3 = f * f * f / 6.0;
  vec2 w2 = 1.0 - w0 - w1 - w3;
  vec2 low = (base - 1.0 + w1 / (w0 + w1)) / size;
  vec2 high = (base + 1.0 + w3 / (w2 + w3)) / size;
  vec2 share = w2 + w3;
  vec3 top = mix(lightIn(textureLod(place_map, low, level)),
                 lightIn(textureLod(place_map, vec2(high.x, low.y), level)), share.x);
  vec3 bottom = mix(lightIn(textureLod(place_map, vec2(low.x, high.y), level)),
                    lightIn(textureLod(place_map, high, level)), share.x);
  return mix(top, bottom, share.y);
}

void main() {
  // The eye looks at the middle of the world.
  vec3 ahead = -normalize(world.eye.xyz);
  vec3 right = normalize(cross(ahead, vec3(0.0, 1.0, 0.0)));
  vec2 from = at * vec2(world.eye.w, 1.0) / min(world.eye.w, 1.0) * kHalfAngle;
  vec3 to = normalize(ahead + right * from.x + cross(right, ahead) * from.y);
  // Darker towards the corners: the cube is what to look at.
  float kept = 1.0 - 0.45 * smoothstep(0.35, 1.5, length(at));
  pixel = shown(smoothly(spotOf(to), 0.0) * kept, 1.0);
  pixel.rgb += grain(gl_FragCoord.xy) * world.to_sun.w;
}
