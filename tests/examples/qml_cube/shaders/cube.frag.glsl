#version 460
// Lighting per pixel: a lamp near the cube, so each point sees it from its own angle and distance,
// and a dim sky above, so the side away from the lamp keeps its shape.

layout(push_constant) uniform Push
{
    mat4 clip_from_cube;
    vec4 lamp;
    vec4 eye;
    vec4 up;
} push;

layout(location = 0) in vec3 place;
layout(location = 1) in vec2 uv;
layout(location = 2) flat in vec3 normal;
layout(location = 3) flat in vec3 along_u;
layout(location = 4) flat in vec3 color;
layout(location = 0) out vec4 pixel;

const vec3  lamp_color   = vec3(1.0, 0.90, 0.76) * 34.0; // warm; 34: enough to make a wall 5 units away look white
const vec3  sky_color    = vec3(0.24, 0.30, 0.46);      // cool, from above
const vec3  ground_color = vec3(0.09, 0.08, 0.08);      // what the floor sends back
const float shine      = 48.0;                          // higher: a smaller, sharper reflection
const float bevel      = 0.09;                          // how much of the face its rounded border takes

// Light adds up in linear units; the colors above and Qt Quick's are sRGB, close to a power of 2.2
vec3 to_linear(vec3 srgb) { return pow(srgb, vec3(2.2)); }
vec3 to_srgb(vec3 linear) { return pow(linear, vec3(1.0 / 2.2)); }

void main()
{
    // The face is flat, but near its border the normal leans outwards and meets the next face's halfway:
    // the light reads it as a rounded edge
    const vec2 lean = smoothstep(1.0 - bevel, 1.0, abs(uv)) * sign(uv);
    const vec3 n    = normalize(normal + along_u * lean.x + cross(normal, along_u) * lean.y);

    const vec3  to_lamp  = push.lamp.xyz - place;
    const float distance = length(to_lamp);
    const vec3  l        = to_lamp / distance;
    const vec3  v        = normalize(push.eye.xyz - place);
    const vec3  h        = normalize(l + v);   // a mirror facing h would send the lamp to the eye

    const float facing  = max(dot(n, l), 0.0);
    const vec3  arrives = lamp_color * facing / (distance * distance);   // spreads out with the distance squared

    const vec3  albedo  = to_linear(color);
    const float glancing = pow(1.0 - max(dot(n, v), 0.0), 5.0);          // Schlick: surfaces mirror more seen edge on
    const float mirror   = 0.05 + 0.95 * glancing;
    const float gloss    = (shine + 8.0) / 8.0 * pow(max(dot(n, h), 0.0), shine);   // Blinn-Phong, same energy at any shine

    const vec3 around = mix(ground_color, sky_color, 0.5 + 0.5 * dot(n, push.up.xyz));

    const vec3 light = albedo * (arrives + around)      // matte: the lamp and the sky, tinted by the paint
                     + arrives * mirror * gloss         // the lamp's reflection, in its own color
                     + sky_color * glancing;            // a cool rim

    // 1 - exp(-x): bright spots approach white instead of being cut. Premultiplied alpha, as Qt Quick blends
    pixel = vec4(to_srgb(1.0 - exp(-light)), 1.0) * push.lamp.w;
}
