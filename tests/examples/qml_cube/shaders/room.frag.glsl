#version 460
// A floor and a white wall, with the cube's shadow. No shadow map: the only thing in the way is a cube, so
// each point asks directly how much of the lamp it can see past it.

layout(push_constant) uniform Push
{
    mat4 clip_from_picture;
    vec4 eye;
    vec4 lamp;
    vec4 cube;
    vec4 picture;
} push;

layout(location = 0) in vec3 looking;
layout(location = 0) out vec4 pixel;

const float floor_y     = -2.0;                           // the cube's corners turn at 1.73 from the center
const float wall_z      = -4.4;
const vec3  floor_paint = vec3(0.62, 0.61, 0.60);         // linear, unlike the cube's colors
const vec3  wall_paint  = vec3(0.86);                     // white paint sends back this much
const vec3  lamp_color  = vec3(1.0, 0.90, 0.76) * 34.0;   // the same as in cube.frag.glsl
const vec3  sky_color   = vec3(0.24, 0.30, 0.46) * 0.60;  // the same sky, the little of it that enters a room
const float lamp_radius = 0.3;                            // a lamp with a size: its shadows have soft borders
const int   rays        = 16;
const float softness    = 0.4;                            // blends the rays' 16 borders into one

/** From 0 to 1, different in each pixel, and spread so evenly that the eye averages it away (Jimenez, 2014). */
float noise() { return fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))); }

/** From the room's space to the cube's, where it is the box from -1 to 1. */
vec3 to_cube(vec3 v) { return v + 2.0 * cross(push.cube.xyz, cross(push.cube.xyz, v) + push.cube.w * v); }

/** 1: nothing between the two points (in the cube's space); 0: the cube is. */
float clear_way(vec3 from, vec3 to)
{
    // Between the planes x = -1 and x = 1 the way goes from one fraction of its length to another; same for
    // y and z. It is inside the cube where the three stretches overlap.
    const vec3  way   = to - from;
    const vec3  a     = (-1.0 - from) / way;
    const vec3  b     = (1.0 - from) / way;
    const vec3  first = min(a, b);
    const vec3  last  = max(a, b);
    const float enter = max(max(first.x, first.y), max(first.z, 0.0));
    const float leave = min(min(last.x, last.y), min(last.z, 1.0));
    return 1.0 - clamp((leave - enter) * length(way) / softness, 0.0, 1.0);   // a way that only grazes a corner still gets light
}

/** The part of the lamp that the cube leaves in sight of a point of the room. */
float lamp_in_sight(vec3 place)
{
    const vec3 from = to_cube(place);
    const vec3 lamp = to_cube(push.lamp.xyz);
    const vec3 way  = lamp - from;

    // Most of the room is far from the shadow: a way that misses the ball around the cube misses the cube
    const vec3 closest = from + way * clamp(-dot(from, way) / dot(way, way), 0.0, 1.0);
    if (length(closest) > 1.7321 + lamp_radius) return 1.0;

    // Points spread evenly over the lamp's disc: each one a golden angle (137.5 degrees) after the last.
    // Every pixel starts at another angle, or the 16 borders would show as stripes
    const vec3 side  = normalize(cross(way, abs(way.x) < abs(way.y) ? vec3(1, 0, 0) : vec3(0, 1, 0)));
    const vec3 other = normalize(cross(way, side));
    const mat2 golden = mat2(-0.73737, 0.67549, -0.67549, -0.73737);
    const float start = 6.2832 * noise();
    vec2  spoke = vec2(cos(start), sin(start));
    float seen  = 0.0;
    for (int i = 0; i < rays; ++i)
    {
        const vec2 at = spoke * lamp_radius * sqrt((float(i) + 0.5) / float(rays));
        seen += clear_way(from, lamp + side * at.x + other * at.y);
        spoke = golden * spoke;
    }
    return seen / float(rays);
}

vec3 to_srgb(vec3 linear) { return pow(linear, vec3(1.0 / 2.2)); }

void main()
{
    // How many times `looking` reaches the wall, and the floor: the nearer is what the pixel shows
    const vec3  eye      = push.eye.xyz;
    const float to_wall  = (wall_z - eye.z) / looking.z;
    const float to_floor = looking.y < 0.0 ? (floor_y - eye.y) / looking.y : to_wall + 1.0;
    const bool  on_floor = to_floor < to_wall;
    const vec3  place    = eye + looking * min(to_floor, to_wall);
    const vec3  n        = on_floor ? vec3(0, 1, 0) : vec3(0, 0, 1);
    const vec3  paint    = on_floor ? floor_paint : wall_paint;

    const vec3  to_lamp  = push.lamp.xyz - place;
    const float distance = length(to_lamp);
    const float facing   = max(dot(n, to_lamp / distance), 0.0);
    const vec3  arrives  = lamp_color * facing / (distance * distance) * lamp_in_sight(place);

    // The sky's light comes from everywhere, so what hides it is what stands close: the cube (as a ball of
    // the same volume) and, near the corner, the other surface
    const float cube_hides   = max(dot(n, -normalize(place)), 0.0) * 1.54 / dot(place, place);
    const float corner_hides = 0.45 * exp(-(on_floor ? place.z - wall_z : place.y - floor_y) * 1.1);
    const vec3  around       = sky_color * (1.0 - cube_hides) * (1.0 - corner_hides);

    // A wide, slow gradient shows its 256 steps as bands: noise smaller than one step hides them
    pixel = vec4(to_srgb(1.0 - exp(-paint * (arrives + around))) + (noise() - 0.5) / 255.0, 1.0) * push.eye.w;
}
