#version 460
// A cube with no vertex buffer: gl_VertexIndex names the face (six vertices each) and the corner.

layout(push_constant) uniform Push
{
    mat4 clip_from_cube;   // Vulkan's clip space: y down, z from 0 to 1 (vkc turns it into GLES's)
    vec4 lamp;             // xyz: where the lamp is, in the cube's own space; w: the item's opacity
    vec4 eye;              // xyz: where the viewer is, in the same space
    vec4 up;               // xyz: towards the sky, in the same space
} push;

layout(location = 0) out vec3 place;         // the point of the surface, in the cube's space
layout(location = 1) out vec2 uv;            // -1..1 across the face
layout(location = 2) flat out vec3 normal;
layout(location = 3) flat out vec3 along_u;  // the face's axis that uv.x follows
layout(location = 4) flat out vec3 color;

const vec3 normals[6] = vec3[](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
const vec3 colors[6]  = vec3[](vec3(0.55, 0.40, 0.86), vec3(0.93, 0.45, 0.52), vec3(0.36, 0.66, 0.93),
                               vec3(0.95, 0.70, 0.36), vec3(0.33, 0.43, 0.84), vec3(0.36, 0.76, 0.66));
const vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main()
{
    const int face = gl_VertexIndex / 6;

    normal      = normals[face];
    along_u     = abs(normal).zxy;   // another axis; with v = normal x u, every face winds the same way seen from outside
    uv          = corners[gl_VertexIndex % 6];
    place       = normal + along_u * uv.x + cross(normal, along_u) * uv.y;
    color       = colors[face];
    gl_Position = push.clip_from_cube * vec4(place, 1.0);
}
