#version 460
// The room fills the item: one rectangle, and the fragment shader finds what each pixel looks at.

layout(push_constant) uniform Push
{
    mat4 clip_from_picture;
    vec4 eye;       // xyz: where the viewer is, in the room; w: opacity
    vec4 lamp;      // xyz: the lamp, in the room
    vec4 cube;      // the rotation (a quaternion) from the room's space to the cube's
    vec4 picture;   // xy: half the item, in the picture's units; z: the lens, as the slope of the picture's border
} push;

layout(location = 0) out vec3 looking;   // from the eye through this pixel

const vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main()
{
    const vec2 at      = corners[gl_VertexIndex] * push.picture.xy;
    const vec3 forward = normalize(-push.eye.xyz);   // the viewer looks at the cube, without leaning sideways
    const vec3 right   = vec3(1.0, 0.0, 0.0);
    const vec3 up      = cross(right, forward);

    looking     = forward + (at.x * right + at.y * up) * push.picture.z;
    gl_Position = push.clip_from_picture * vec4(at, 0.0, 1.0);
}
