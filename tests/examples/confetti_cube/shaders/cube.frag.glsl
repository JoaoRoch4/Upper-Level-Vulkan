#version 460
#extension GL_GOOGLE_include_directive : require
// SPDX-License-Identifier: BSD-3-Clause
//
// The stone, physically based (the user, 2026-12-25: "com luz e textura"):
// the maps say what it is, the place's HDRI what reaches it. The light's
// sums are those of vkl's cube (tests/examples/qml_cube of
// Upper-Level-Vulkan).
#include "world.glsl"

layout(set = 0, binding = 0) uniform sampler2D color_map;   // sRGB.
layout(set = 0, binding = 1) uniform sampler2D normal_map;  // x: the face's right; y: its up; z: out.
layout(set = 0, binding = 2) uniform sampler2D arm_map;     // Ambient occlusion, roughness, metalness.
layout(set = 0, binding = 4) uniform sampler2D place_map;

layout(location = 0) in vec3 place;
layout(location = 1) in vec3 facing;
layout(location = 2) in vec3 along_u;
layout(location = 3) in vec2 spot;
layout(location = 0) out vec4 pixel;

// GGX: how many of the skin's tiny mirrors face halfway to the sun.
float facingShare(float n_h, float a) {
  float a2 = a * a;
  float d = n_h * n_h * (a2 - 1.0) + 1.0;
  return a2 / (kPi * d * d);
}

const float kPaler = 2.2;  // The stone's pictures are of a very dark one.

// Smith: how many aren't hidden by the others, over 4 n_l n_v.
float visibleShare(float n_l, float n_v, float a) {
  float a2 = a * a;
  return 0.5 / max(n_l * sqrt(n_v * n_v * (1.0 - a2) + a2) + n_v * sqrt(n_l * n_l * (1.0 - a2) + a2), 1e-4);
}

// Fresnel, by Schlick: seen edge on, everything is a mirror.
vec3 mirrored(vec3 straight_on, float cosine) {
  return straight_on + (1.0 - straight_on) * pow(1.0 - cosine, 5.0);
}

// The three of them over the whole place (Karis's fit for phones).
vec3 mirroredPlace(vec3 straight_on, float rough, float n_v) {
  vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
  float k = min(r.x * r.x, exp2(-9.28 * n_v)) * r.x + r.y;
  return straight_on * (-1.04 * k + r.z) + (1.04 * k + r.w);
}

void main() {
  vec3 paint = min(pow(texture(color_map, spot).rgb, vec3(2.2)) * kPaler, 0.9);
  vec3 arm = texture(arm_map, spot).rgb;
  float rough = clamp(arm.g, 0.05, 1.0);

  vec3 smooth_n = normalize(facing);
  vec3 u = normalize(along_u - smooth_n * dot(along_u, smooth_n));
  vec3 to_eye = normalize(world.eye.xyz - place);
  float edge = dot(smooth_n, to_eye);
  // Seen almost edge on, a real bump hides its own far side: the map's tilt
  // fades out there, or it shows as dark dashes.
  vec3 bump = texture(normal_map, spot).xyz * 2.0 - 1.0;
  bump.xy *= smoothstep(0.0, 0.35, edge);
  vec3 n = normalize(smooth_n * bump.z + u * bump.x + cross(smooth_n, u) * bump.y);

  vec3 l = world.to_sun.xyz;
  vec3 h = normalize(l + to_eye);
  float n_l = max(dot(n, l), 0.0);
  float n_v = max(dot(n, to_eye), 1e-3);
  float a = rough * rough;
  // A bump sees no sun that is behind the face it sits on.
  float risen = clamp(dot(smooth_n, l) * 8.0, 0.0, 1.0);
  vec3 arrives = world.sunlight.rgb * n_l * risen;

  vec3 straight_on = mix(vec3(0.04), paint, arm.b);
  vec3 of_place = mirroredPlace(straight_on, rough, n_v);
  vec3 matte = paint * (1.0 - arm.b) * (1.0 - of_place);
  vec3 of_sun = mirrored(straight_on, max(dot(h, to_eye), 0.0)) *
                 (kPi * facingShare(max(dot(n, h), 0.0), a) * visibleShare(n_l, n_v, a));
  vec3 light = (matte + of_sun) * arrives;
  // What is around it, through the cracks' own shadow. A rough skin mirrors
  // more from where it faces.
  vec3 back = normalize(mix(reflect(-to_eye, n), n, a * a));
  light += (matte * wallFacing(n) +
            of_place * lightIn(textureLod(place_map, spotOf(back), rough * kRoughest))) * arm.r;

  // Its outline is always on a rounded edge, where the skin turns away from
  // the eye: over the last pixel it fades, and no stairs show.
  pixel = shown(light, smoothstep(0.0, max(1.5 * fwidth(edge), 1e-4), edge));
}
