#version 460
// A cube with no vertex buffer: gl_VertexIndex names the face (six vertices each) and the corner.

layout(push_constant) uniform Push
{
    mat4 clip_from_cube;   // Vulkan's clip space: y down, z from 0 to 1 (vkc turns it into GLES's)
    vec4 light;            // xyz: towards the light, in the cube's own space; w: the item's opacity
} push;

layout(location = 0) out vec2 uv;            // -1..1 across the face
layout(location = 1) flat out vec3 normal;
layout(location = 2) flat out vec3 color;

const vec3 normals[6] = vec3[](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
const vec3 colors[6]  = vec3[](vec3(0.55, 0.40, 0.86), vec3(0.93, 0.45, 0.52), vec3(0.36, 0.66, 0.93),
                               vec3(0.95, 0.70, 0.36), vec3(0.33, 0.43, 0.84), vec3(0.36, 0.76, 0.66));
const vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main()
{
    const int  face = gl_VertexIndex / 6;
    const vec3 n    = normals[face];
    const vec3 u    = abs(n).zxy;     // another axis; with v = n x u, every face winds the same way seen from outside
    const vec3 v    = cross(n, u);

    uv          = corners[gl_VertexIndex % 6];
    normal      = n;
    color       = colors[face];
    gl_Position = push.clip_from_cube * vec4(n + u * uv.x + v * uv.y, 1.0);
}
