#version 460
// One light, and a pale line along every edge, one pixel soft whatever the size.

layout(push_constant) uniform Push
{
    mat4 clip_from_cube;
    vec4 light;
} push;

layout(location = 0) in vec2 uv;
layout(location = 1) flat in vec3 normal;
layout(location = 2) flat in vec3 color;
layout(location = 0) out vec4 pixel;

void main()
{
    const float lit      = 0.45 + 0.55 * max(dot(normal, push.light.xyz), 0.0);
    const vec2  distance = 1.0 - abs(uv);
    const float edge     = min(distance.x, distance.y);
    const float line     = 1.0 - smoothstep(0.03, 0.03 + fwidth(edge), edge);

    // Premultiplied alpha, as Qt Quick's scene graph blends
    pixel = vec4(mix(color * lit, vec3(0.95), line * 0.7), 1.0) * push.light.w;
}
