// pbr::Renderer's shaders (include/pbr/pbr.hpp), one text for Vulkan, OpenGL
// and OpenGL ES. The programs carry them compiled: after a change here,
// python build.py --pbr writes src/pbr/shaders_*.cpp again.
import pbr;

// pbr::Scene, by std140.
struct Scene
{
    column_major float4x4 clip_from_world;   // OpenGL's: y up, depth -1 to 1
    column_major float4x4 world_from_model;   // As reach
    column_major float4x4 sun_from_world;    // -1 to 1, y up; depth 0 to 1
    float4 eye;
    float4 to_sun;     // w: how opaque all of it is
    float4 sunlight;
    float4 wall[9];
    float  reach;      // The library's own: a lone mesh's is its item's too
    float  paler;      // Times the picture's color
    float  relief;     // Over 0: the arm picture's blue is a height, so deep, and nothing is of metal
    float  rows;       // pbr::sunAt's
    float  shadows;    // 0: none
    float  occlusion;  // pbr::openAt's side
    float  bumps;      // Times the normals' tilt
    float  unused;
};
[[vk::binding(3)]] ConstantBuffer<Scene> scene;

// pbr::Item: each thing's own.
struct Item
{
    float4 place[3];   // The rows of its matrix: SPIRV-Cross reads one of a push block the other way round
    float4 tint;    // w: how opaque
    float4 laid;    // uv times xy, and zw more
    float  reach;   // The mesh's units
    float  rough;
    float  metal;
    float  glow;    // The light of its own color it gives
    float  clear;   // 1: the color's alpha says how opaque
    float  bumps;   // Times the normals' tilt
    float2 unused;
};
[[vk::push_constant]] ConstantBuffer<Item> item;

[[vk::binding(0)]] Sampler2D color_map;    // sRGB
[[vk::binding(1)]] Sampler2D normal_map;   // x along the picture, y up it
[[vk::binding(2)]] Sampler2D arm_map;      // Ambient occlusion, roughness, metalness or height
[[vk::binding(4)]] Sampler2D place_map;
[[vk::binding(5)]] Sampler2DShadow sun_map;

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

float3 placeOf(Corner corner)
{
    float4 at = float4(corner.at.xyz * item.reach, 1.0);
    return float3(dot(item.place[0], at), dot(item.place[1], at), dot(item.place[2], at));
}

[shader("vertex")]
Fragment skinVertex(Corner corner)
{
    Fragment to;
    to.place  = placeOf(corner);
    // Square to the skin however it is stretched. In a mirror it points in, and there the front is the back: skinFragment turns it out
    float3x3 turn = float3x3(item.place[0].xyz, item.place[1].xyz, item.place[2].xyz);
    to.facing     = mul(float3x3(cross(turn[1], turn[2]), cross(turn[2], turn[0]), cross(turn[0], turn[1])), corner.normal.xyz);
    to.along      = float4(mul(turn, corner.tangent.xyz), corner.tangent.w);
    to.spot       = float3(corner.uv * item.laid.xy + item.laid.zw, corner.at.w * item.tint.w);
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
    float4 color = color_map.SampleGrad(spot, right, down);
    skin.paint   = min(pow(color.rgb, float3(2.2)) * item.tint.rgb * scene.paler, 0.9);
    skin.even   = even;
    // Seen almost edge on, a real bump hides its own far side: the map's tilt fades out there, or it shows as dark dashes
    skin.normal = pbr::bumped(normal_map.SampleGrad(spot, right, down).xyz, scene.bumps * item.bumps * smoothstep(0.0, 0.35, edge), u, v, even);
    skin.rough  = clamp(arm.g * item.rough, 0.05, 1.0);
    skin.metal  = scene.relief > 0.0 ? 0.0 : arm.b * item.metal;
    skin.open   = pbr::openAt(arm_map, arm.r, spot, right, down, scene.occlusion);
    skin.opaque = from.spot.z * lerp(1.0, color.a, item.clear);

    pbr::Light light = { to_sun, scene.sunlight.rgb, scene.wall };
    float3 seen = pbr::lit(skin, light, to_eye, sun, place_map) + skin.paint * item.glow;
    return pbr::shown(seen, skin.opaque) * scene.to_sun.w;
}

[shader("vertex")]
float4 sunVertex(Corner corner) : SV_Position { return pbr::sunClip(mul(scene.sun_from_world, float4(placeOf(corner), 1.0))); }

[shader("fragment")]
void sunFragment() {}   // Its depth is all of it
