// pbr::Renderer's shaders (include/pbr/pbr.hpp), one text for Vulkan, OpenGL
// and OpenGL ES. The programs carry them compiled: after a change here,
// python build.py --pbr writes src/pbr/shaders_*.cpp again.
import pbr;

// pbr::Scene, by std140.
struct Scene
{
    column_major float4x4 clip_from_world;   // OpenGL's: y up, depth -1 to 1
    column_major float4x4 world_from_model;
    column_major float4x4 sun_from_world;    // -1 to 1, y up; depth 0 to 1
    float4 eye;
    float4 to_sun;     // w: how opaque all of it is
    float4 sunlight;
    float4 wall[9];
    float  reach;      // The mesh's units
    float  paler;      // Times the picture's color
    float  relief;     // Over 0: the arm picture's blue is a height, so deep, and nothing is of metal
    float  rows;       // pbr::sunAt's
    float  shadows;    // 0: none
    float  occlusion;  // pbr::openAt's side
    float  bumps;      // Times the normals' tilt
    float  unused;
};
[[vk::binding(3)]] ConstantBuffer<Scene> scene;

[[vk::binding(0)]] Sampler2D color_map;    // sRGB
[[vk::binding(1)]] Sampler2D normal_map;   // x along the picture, y up it
[[vk::binding(2)]] Sampler2D arm_map;      // Ambient occlusion, roughness, metalness or height
[[vk::binding(4)]] Sampler2D place_map;
[[vk::binding(5)]] Sampler2D sun_map;

// pbr::Vertex.
struct Corner
{
    [[vk::location(0)]] float4 at;        // Of reach; w: how opaque
    [[vk::location(1)]] float4 normal;
    [[vk::location(2)]] float4 tangent;   // w: the bitangent's side
    [[vk::location(3)]] float2 uv;
};

struct Fragment
{
    float4 clip : SV_Position;
    [[vk::location(0)]] float3 place;   // In the world
    [[vk::location(1)]] float3 facing;
    [[vk::location(2)]] float4 along;
    [[vk::location(3)]] float3 spot;    // On the pictures; z: how opaque
};

struct Seen
{
    float4 clip : SV_Position;
    [[vk::location(0)]] float far;
};

float3 placeOf(Corner corner) { return mul(scene.world_from_model, float4(corner.at.xyz * scene.reach, 1.0)).xyz; }

[shader("vertex")]
Fragment skinVertex(Corner corner)
{
    Fragment to;
    to.place  = placeOf(corner);
    to.facing = mul((float3x3)scene.world_from_model, corner.normal.xyz);
    to.along  = float4(mul((float3x3)scene.world_from_model, corner.tangent.xyz), corner.tangent.w);
    to.spot   = float3(corner.uv, corner.at.w);
    to.clip   = pbr::clipOf(mul(scene.clip_from_world, float4(to.place, 1.0)));
    return to;
}

[shader("fragment")]
float4 skinFragment(Fragment from, bool front : SV_IsFrontFace) : SV_Target
{
    // A sheet of metal has two sides, and one skin
    float  side   = front ? 1.0 : -1.0;
    float3 even   = normalize(from.facing) * side;
    float3 u      = normalize(from.along.xyz - even * dot(from.along.xyz, even));
    float3 v      = cross(even, u) * (from.along.w * side);
    float3 to_eye = normalize(scene.eye.xyz - from.place);
    float3 to_sun = scene.to_sun.xyz;
    float  edge   = dot(even, to_eye);
    float  risen  = dot(even, to_sun);
    bool   shaded = scene.shadows > 0.0 && risen > 0.0;

    float2 spot  = from.spot.xy;
    float2 right = ddx(spot);
    float2 down  = ddy(spot);
    float  sun   = 1.0;
    if (scene.relief > 0.0)
    {
        float2 size;
        arm_map.GetDimensions(size.x, size.y);
        // Gone where the skin turns away: its outline is smooth
        pbr::Relief relief = { spot, scene.relief * smoothstep(0.05, 0.4, edge), pbr::levelOf(right, down, size) };
        spot = pbr::reliefAt(arm_map, relief, float3(dot(to_eye, u), dot(to_eye, v), edge));
        if (shaded) sun = pbr::reliefSun(arm_map, relief, spot, float3(dot(to_sun, u), dot(to_sun, v), risen));
        spot = frac(spot);
    }
    if (shaded) sun *= pbr::sunAt(sun_map, scene.sun_from_world, scene.rows, from.place, even, to_sun);

    float3 arm = arm_map.SampleGrad(spot, right, down).rgb;
    pbr::Skin skin;
    skin.paint  = min(pow(color_map.SampleGrad(spot, right, down).rgb, float3(2.2)) * scene.paler, 0.9);
    skin.even   = even;
    // Seen almost edge on, a real bump hides its own far side: the map's tilt fades out there, or it shows as dark dashes
    skin.normal = pbr::bumped(normal_map.SampleGrad(spot, right, down).xyz, scene.bumps * smoothstep(0.0, 0.35, edge), u, v, even);
    skin.rough  = clamp(arm.g, 0.05, 1.0);
    skin.metal  = scene.relief > 0.0 ? 0.0 : arm.b;
    skin.open   = pbr::openAt(arm_map, arm.r, spot, right, down, scene.occlusion);
    skin.opaque = from.spot.z;

    pbr::Light light = { to_sun, scene.sunlight.rgb, scene.wall };
    return pbr::shown(pbr::lit(skin, light, to_eye, sun, place_map), skin.opaque) * scene.to_sun.w;
}

[shader("vertex")]
Seen sunVertex(Corner corner)
{
    float4 seen = mul(scene.sun_from_world, float4(placeOf(corner), 1.0));
    Seen to;
    to.clip = pbr::sunClip(seen);
    to.far  = seen.z;
    return to;
}

[shader("fragment")]
float4 sunFragment(Seen from) : SV_Target { return pbr::packed(from.far); }
