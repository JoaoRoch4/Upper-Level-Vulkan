#version 460
// A small bright core in a soft halo that reaches zero at the square's border.

layout(push_constant) uniform Push
{
    mat4 clip_from_view;
    vec4 lamp;
    vec4 glow;
} push;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 pixel;

void main()
{
    const float from_center = length(uv);
    const float halo        = pow(max(1.0 - from_center, 0.0), 3.0);
    const float core        = 1.0 - smoothstep(0.13, 0.17, from_center);

    // Alpha 0 with premultiplied blending: this is added to what is behind and hides nothing, as light does
    pixel = vec4((vec3(1.0, 0.72, 0.40) * halo * 0.8 + vec3(1.0, 0.95, 0.85) * core) * push.glow.x, 0.0);
}
