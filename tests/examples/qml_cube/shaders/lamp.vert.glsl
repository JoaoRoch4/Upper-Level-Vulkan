#version 460
// The lamp's glow: a square that always faces the viewer, so its corners are added in view space.

layout(push_constant) uniform Push
{
    mat4 clip_from_view;
    vec4 lamp;   // xyz: its center, in view space; w: the glow's radius
    vec4 glow;   // x: how much of it to draw
} push;

layout(location = 0) out vec2 uv;

const vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main()
{
    uv          = corners[gl_VertexIndex];
    gl_Position = push.clip_from_view * vec4(push.lamp.xyz + vec3(uv * push.lamp.w, 0.0), 1.0);
}
