#version 460
// Physically based rendering: the material says what the surface is (its color, how rough, how metallic)
// and the light says how much arrives. The surface never sends back more than it got: what the
// reflection takes, the matte part loses.

layout(push_constant) uniform Push
{
    mat4 clip_from_cube;
    vec4 lamp;
    vec4 eye;
    vec4 up;
} push;

layout(set = 0, binding = 0) uniform sampler2D color_map;    // sRGB
layout(set = 0, binding = 1) uniform sampler2D normal_map;   // x along the face's u, y along its v, z out of it
layout(set = 0, binding = 2) uniform sampler2D arm_map;      // ambient occlusion, roughness, metalness

layout(location = 0) in vec3 place;
layout(location = 1) in vec2 uv;
layout(location = 2) flat in vec3 normal;
layout(location = 3) flat in vec3 along_u;
layout(location = 0) out vec4 pixel;

const float pi           = 3.14159265;
const vec3  lamp_color   = vec3(1.0, 0.90, 0.76) * 34.0; // warm; 34: enough to make a wall 5 units away look white
const vec3  sky_color    = vec3(0.24, 0.30, 0.46);       // cool, from above
const vec3  ground_color = vec3(0.30, 0.27, 0.23);       // the lamp's light, sent back by the white floor
const float bevel        = 0.05;                         // how much of the face its rounded border takes

// Light adds up in linear units; pictures and Qt Quick's colors are sRGB, close to a power of 2.2
vec3 to_linear(vec3 srgb) { return pow(srgb, vec3(2.2)); }
vec3 to_srgb(vec3 linear) { return pow(linear, vec3(1.0 / 2.2)); }

// What the room sends from that direction
vec3 around(vec3 direction) { return mix(ground_color, sky_color, 0.5 + 0.5 * dot(direction, push.up.xyz)); }

// ---- The reflection (Cook-Torrance): the surface is made of mirrors too small to see, and `a` is how
// much they disagree: the roughness squared, which the eye reads as an even scale.

// GGX: how many of them face h, the direction that sends the lamp to the eye
float facing_share(float n_h, float a)
{
    const float a2 = a * a;
    const float d  = n_h * n_h * (a2 - 1.0) + 1.0;
    return a2 / (pi * d * d);
}

// Smith: how many aren't hidden by their neighbors, from the lamp and from the eye.
// The formula's 1 / (4 n_l n_v) is already inside
float visible_share(float n_l, float n_v, float a)
{
    const float a2 = a * a;
    return 0.5 / max(n_l * sqrt(n_v * n_v * (1.0 - a2) + a2) + n_v * sqrt(n_l * n_l * (1.0 - a2) + a2), 1e-4);
}

// Fresnel, by Schlick: seen edge on, everything is a mirror
vec3 mirrored(vec3 straight_on, float cosine) { return straight_on + (1.0 - straight_on) * pow(1.0 - cosine, 5.0); }

// The same three, summed over a whole room instead of one lamp (Karis's fit for phones, no table)
vec3 mirrored_room(vec3 straight_on, float roughness, float n_v)
{
    const vec4  r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    const float k = min(r.x * r.x, exp2(-9.28 * n_v)) * r.x + r.y;
    return straight_on * (-1.04 * k + r.z) + (1.04 * k + r.w);
}

void main()
{
    // The picture's first row is its top: v goes the other way
    const vec2  spot      = vec2(0.5 + 0.5 * uv.x, 0.5 - 0.5 * uv.y);
    const vec3  paint     = to_linear(texture(color_map, spot).rgb);
    const vec3  arm       = texture(arm_map, spot).rgb;
    const float open      = arm.r;                        // 1: sees the whole room; less inside a crack
    const float roughness = clamp(arm.g, 0.05, 1.0);      // 0 would be a perfect mirror, and the lamp a point in it
    const float metal     = arm.b;

    const vec3 v = normalize(push.eye.xyz - place);

    // Near its border the face leans outwards and meets the next one halfway, which reads as a rounded edge
    const vec3 along_v = cross(normal, along_u);
    const vec2 lean    = smoothstep(1.0 - bevel, 1.0, abs(uv)) * sign(uv);
    const vec3 smooth_n = normalize(normal + along_u * lean.x + along_v * lean.y);

    // The normal map tilts each point of that surface. On a face seen almost edge on, a real bump hides its
    // far side; the map would show it, as dark dashes: there the tilt fades out
    vec3 bump = texture(normal_map, spot).xyz * 2.0 - 1.0;
    bump.xy  *= smoothstep(0.0, 0.35, dot(smooth_n, v));
    const vec3 n = normalize(smooth_n * bump.z + along_u * bump.x + along_v * bump.y);

    const vec3  to_lamp = push.lamp.xyz - place;
    const float squared = dot(to_lamp, to_lamp);
    const vec3  l       = to_lamp / sqrt(squared);
    const vec3  h       = normalize(l + v);
    const float n_l     = max(dot(n, l), 0.0);
    const float n_v     = max(dot(n, v), 1e-3);           // a tilted point may face away from the eye that sees it
    const float a       = roughness * roughness;

    // A bump can't see a lamp that is behind the face it sits on
    const float risen   = clamp(dot(smooth_n, l) * 8.0, 0.0, 1.0);
    const vec3  arrives = lamp_color * n_l * risen / squared;   // spreads out with the distance squared

    // A metal has no matte part, and its color is in the reflection; anything else mirrors about 4%.
    // f_room is all the reflection sends to the eye from everywhere: the matte part gets what is left
    const vec3 straight_on = mix(vec3(0.04), paint, metal);
    const vec3 f_room      = mirrored_room(straight_on, roughness, n_v);
    const vec3 matte       = paint * (1.0 - metal) * (1.0 - f_room);

    // The lamp. A matte surface spreads what it gets over pi; lamp_color already counts that, so the
    // reflection is what takes a pi here
    const vec3 f    = mirrored(straight_on, max(dot(h, v), 0.0));
    const vec3 lamp = (matte + pi * f * facing_share(max(dot(n, h), 0.0), a) * visible_share(n_l, n_v, a)) * arrives;

    // The room: no lamp's direction, so occlusion stands in for the shadows of the cracks. The rougher,
    // the wider the piece of room a reflection gathers, up to the half the normal faces
    const vec3 room = (matte * around(n) + f_room * around(normalize(mix(reflect(-v, n), n, a)))) * open;

    // 1 - exp(-x): bright spots approach white instead of being cut. Premultiplied alpha, as Qt Quick blends
    pixel = vec4(to_srgb(1.0 - exp(-(lamp + room))), 1.0) * push.lamp.w;
}
