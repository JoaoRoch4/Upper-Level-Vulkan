// pbr::Renderer's shaders (include/pbr/pbr.hpp), one text for Vulkan, OpenGL
// and OpenGL ES. The programs carry them compiled: after a change here,
// python build.py --pbr writes src/pbr/shaders_*.cpp again.
import surface;

[[vk::binding(0)]] Sampler2D color_map;    // sRGB
[[vk::binding(1)]] Sampler2D normal_map;   // x along the picture, y up it
[[vk::binding(2)]] Sampler2D arm_map;      // Ambient occlusion, roughness, metalness or height

[shader("vertex")]
Fragment skinVertex(Corner corner) { return skinOf(corner); }

/** For a skin with its own shader (surface.slang). */
[shader("vertex")]
OwnFragment ownVertex(Corner corner)
{
    Fragment to = skinOf(corner);
    return { to.clip, to.place, to.facing, to.along, to.spot, corner.at.xyz * item.reach + middleOf() };
}

[shader("fragment")]
float4 skinFragment(Fragment from, bool front : SV_IsFrontFace) : SV_Target
{
    Seen   seen  = seenOf(from, front);
    float2 spot  = from.spot.xy;
    float2 right = ddx(spot);
    float2 down  = ddy(spot);
    float  sun   = 1.0;
    if (scene.relief > 0.0)
    {
        float2 size;
        arm_map.GetDimensions(size.x, size.y);
        // Gone where the skin turns away: its outline is smooth
        pbr::Relief relief = { spot, scene.relief * smoothstep(0.05, 0.4, seen.edge), pbr::levelOf(right, down, size) };
        spot = pbr::reliefAt(arm_map, relief, float3(dot(seen.to_eye, seen.u), dot(seen.to_eye, seen.v), seen.edge));
        if (sunny(seen)) sun = pbr::reliefSun(arm_map, relief, spot, float3(dot(seen.to_sun, seen.u), dot(seen.to_sun, seen.v), seen.risen));
        spot = frac(spot);
    }
    sun *= sunOn(from, seen);

    float3  arm   = arm_map.SampleGrad(spot, right, down).rgb;
    float4  color = color_map.SampleGrad(spot, right, down);
    Surface made  = plainSurface(from, seen);
    made.paint   *= pow(color.rgb, float3(2.2));
    made.normal   = pbr::bumped(normal_map.SampleGrad(spot, right, down).xyz, scene.bumps * item.bumps * steepnessOf(seen), seen.u, seen.v, seen.even);
    made.rough   *= arm.g;
    made.metal    = scene.relief > 0.0 ? 0.0 : arm.b * made.metal;
    made.open     = pbr::openAt(arm_map, arm.r, spot, right, down, scene.occlusion);
    made.opaque  *= lerp(1.0, color.a, item.clear);
    made.glow     = min(made.paint * scene.paler, 0.9) * item.glow;
    return finished(from, seen, made, sun);
}

[shader("vertex")]
float4 sunVertex(Corner corner) : SV_Position { return pbr::sunClip(mul(scene.sun_from_world, float4(placeOf(corner), 1.0))); }

[shader("fragment")]
void sunFragment() {}   // Its depth is all of it
