#version 460
// The classic triangle: positions and colors live in the shader, no vertex buffer.
// Edit this file while vkl_triangle runs: vkpipe::reload_all() swaps it in on the next frame.

layout(push_constant) uniform Push
{
    float angle;    // radians, advanced by the CPU every frame
    float aspect;   // window width / height: keeps the triangle from stretching
} push;

layout(location = 0) out vec3 color;

const vec2 positions[3] = vec2[](vec2(0.0, -0.6), vec2(0.6, 0.45), vec2(-0.6, 0.45));
const vec3 colors[3]    = vec3[](vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0));

void main()
{
    const float c = cos(push.angle);
    const float s = sin(push.angle);
    vec2 p = mat2(c, s, -s, c) * positions[gl_VertexIndex];   // rotate around the center
    p.x /= push.aspect;                                       // undo the window's stretch
    gl_Position = vec4(p, 0.0, 1.0);
    color       = colors[gl_VertexIndex];                     // interpolated across the triangle
}
