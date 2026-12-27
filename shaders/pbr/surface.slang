// What every skin of pbr::Renderer's is drawn with, but for what it says of
// itself: the blocks, the mesh's corners, and the light. renderer.slang's skin
// reads three pictures; one with a shader of its own (pbr::SkinCode) imports
// this too, and says it as it likes:
//
//   import surface;
//   [[vk::binding(6)]] Sampler2D own_map0;   // Its Material's more(), from 6 on
//   [shader("fragment")]
//   float4 skinFragment(OwnFragment from, bool front : SV_IsFrontFace) : SV_Target
//   {
//       Fragment skin = from.skin();
//       Seen     seen = seenOf(skin, front);
//       Surface  made = plainSurface(skin, seen);
//       made.paint    = own_map0.Sample(skin.spot.xy).rgb;
//       return finished(skin, seen, made, sunOn(skin, seen));
//   }
//
// Its vertices are ownVertex's (renderer.slang).
module surface;
__exported import pbr;

// pbr::Scene, by std140.
public struct Scene
{
    public column_major float4x4 clip_from_world;   // OpenGL's: y up, depth -1 to 1
    public column_major float4x4 world_from_model;   // As reach
    public column_major float4x4 sun_from_world;    // -1 to 1, y up; depth 0 to 1
    public float4 eye;
    public float4 to_sun;     // w: how opaque all of it is
    public float4 sunlight;
    public float4 wall[9];
    public float  reach;      // The library's own: a lone mesh's is its item's too
    public float  paler;      // Times the picture's color
    public float  relief;     // Over 0: the arm picture's blue is a height, so deep, and nothing is of metal
    public float  rows;       // pbr::sunAt's
    public float  shadows;    // 0: none
    public float  occlusion;  // pbr::openAt's side
    public float  bumps;      // Times the normals' tilt
    public float  unused;
};
[[vk::binding(3)]] public ConstantBuffer<Scene> scene;

// pbr::Item: each thing's own.
public struct Item
{
    public float4 place[3];   // The rows of its matrix: SPIRV-Cross reads one of a push block the other way round
    public float4 tint;    // w: how opaque
    public float4 laid;    // uv times xy, and zw more
    public float  reach;   // The mesh's units
    public float  rough;
    public float  metal;
    public float  glow;    // The light of its own color it gives
    public float  clear;   // 1: the color's alpha says how opaque
    public float  bumps;   // Times the normals' tilt
    // The mesh's box in the units and from the middle its maker had: one by one, or OpenGL ES's block would space them
    public float  middle_x;
    public float  middle_y;
    public float  middle_z;
    public float  half_x;
    public float  half_y;
    public float  half_z;
};
[[vk::push_constant]] public ConstantBuffer<Item> item;

[[vk::binding(4)]] public Sampler2D place_map;
[[vk::binding(5)]] public Sampler2DShadow sun_map;

// pbr::Vertex.
public struct Corner
{
    [[vk::location(0)]] public float4 at;        // Of reach; w: how opaque
    [[vk::location(1)]] public float4 normal;
    [[vk::location(2)]] public float4 tangent;   // w: the bitangent's side
    [[vk::location(3)]] public float2 uv;
};

public struct Fragment
{
    public float4 clip : SV_Position;
    [[vk::location(0)]] public float3 place;   // In the world
    [[vk::location(1)]] public float3 facing;
    [[vk::location(2)]] public float4 along;
    [[vk::location(3)]] public float3 spot;    // On the pictures; z: how opaque
};

/** What a skin with its own shader gets: where on the thing, too. */
public struct OwnFragment
{
    public float4 clip : SV_Position;
    [[vk::location(0)]] public float3 place;
    [[vk::location(1)]] public float3 facing;
    [[vk::location(2)]] public float4 along;
    [[vk::location(3)]] public float3 spot;
    [[vk::location(4)]] public float3 own;     // In its maker's units, from their middle (Item's box)

    public Fragment skin() { return { clip, place, facing, along, spot }; }
};

public float3 placeOf(Corner corner)
{
    float4 at = float4(corner.at.xyz * item.reach, 1.0);
    return float3(dot(item.place[0], at), dot(item.place[1], at), dot(item.place[2], at));
}

public Fragment skinOf(Corner corner)
{
    Fragment to;
    to.place  = placeOf(corner);
    // Square to the skin however it is stretched. In a mirror it points in, and there the front is the back: seenOf turns it out
    float3x3 turn = float3x3(item.place[0].xyz, item.place[1].xyz, item.place[2].xyz);
    to.facing     = mul(float3x3(cross(turn[1], turn[2]), cross(turn[2], turn[0]), cross(turn[0], turn[1])), corner.normal.xyz);
    to.along      = float4(mul(turn, corner.tangent.xyz), corner.tangent.w);
    to.spot       = float3(corner.uv * item.laid.xy + item.laid.zw, corner.at.w * item.tint.w);
    to.clip   = pbr::clipOf(mul(scene.clip_from_world, float4(to.place, 1.0)));
    return to;
}

/** The middle of the mesh's box, and half its sides. */
public float3 middleOf() { return float3(item.middle_x, item.middle_y, item.middle_z); }
public float3 halfOf()   { return float3(item.half_x, item.half_y, item.half_z); }

/** How a pixel sees the skin, before any bump. */
public struct Seen
{
    public float3 even;     // Out of it, on the side seen
    public float3 u;        // The pictures' right, and v their up
    public float3 v;
    public float3 to_eye;
    public float3 to_sun;
    public float  edge;     // 0 edge on, 1 straight on
    public float  risen;    // The sun's height over it, below 0 behind it
};

public Seen seenOf(Fragment from, bool front)
{
    Seen seen;
    // A sheet of metal has two sides, and one skin
    float side  = front ? 1.0 : -1.0;
    seen.even   = normalize(from.facing) * side;
    seen.u      = normalize(from.along.xyz - seen.even * dot(from.along.xyz, seen.even));
    seen.v      = cross(seen.even, seen.u) * (from.along.w * side);
    seen.to_eye = normalize(scene.eye.xyz - from.place);
    seen.to_sun = scene.to_sun.xyz;
    seen.edge   = dot(seen.even, seen.to_eye);
    seen.risen  = dot(seen.even, seen.to_sun);
    return seen;
}

/** Whether the sun may reach it at all: only then is its map worth reading. */
public bool sunny(Seen seen) { return scene.shadows > 0.0 && seen.risen > 0.0; }

/** How much of the sun gets there, past the other things. */
public float sunOn(Fragment from, Seen seen)
{
    return sunny(seen) ? pbr::sunAt(sun_map, scene.sun_from_world, scene.rows, from.place, seen.even, seen.to_sun) : 1.0;
}

/** What a skin says of a point of itself. */
public struct Surface
{
    public float3 paint;     // Light, not the screen's code
    public float3 normal;
    public float3 glow;      // The light it gives
    public float  rough;
    public float  metal;
    public float  open;      // Ambient occlusion: 1, nothing in the way
    public float  opaque;
};

/** Its Item's numbers alone. */
public Surface plainSurface(Fragment from, Seen seen)
{
    Surface made;
    made.paint  = item.tint.rgb;
    made.normal = seen.even;
    made.glow   = float3(0.0);
    made.rough  = item.rough;
    made.metal  = item.metal;
    made.open   = 1.0;
    made.opaque = from.spot.z;
    return made;
}

/** A bump's tilt fades out seen almost edge on: a real one hides its own far side there, and the map's shows as dark dashes. */
public float steepnessOf(Seen seen) { return smoothstep(0.0, 0.35, seen.edge); }

/** The pixel: made in the scene's light. */
public float4 finished(Fragment from, Seen seen, Surface made, float sun)
{
    pbr::Skin skin;
    skin.paint  = min(made.paint * scene.paler, 0.9);
    skin.even   = seen.even;
    skin.normal = made.normal;
    skin.rough  = clamp(made.rough, 0.05, 1.0);
    skin.metal  = made.metal;
    skin.open   = made.open;
    skin.opaque = made.opaque;
    pbr::Light light = { seen.to_sun, scene.sunlight.rgb, scene.wall };
    return pbr::shown(pbr::lit(skin, light, seen.to_eye, sun, place_map) + made.glow, skin.opaque) * scene.to_sun.w;
}
