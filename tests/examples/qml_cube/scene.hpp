#pragma once
// The room with the cube and its lamp, as numbers: what the shaders are handed
// for one frame. The GLES and the Vulkan window draw from this same arithmetic,
// so the two pictures can only differ in who draws them.

#include <QMatrix4x4>
#include <QSizeF>
#include <array>
#include <type_traits>

// The shaders' push constants, byte for byte. Matrices column by column, as GLSL and QMatrix4x4 store them
using Matrix = std::array<float, 16>;
using Vector = std::array<float, 4>;

struct RoomPush
{
    Matrix clip_from_picture;
    Vector eye;    // in the room; last: the item's opacity
    Vector lamp;   // in the room
    Vector cube;   // a quaternion: x, y, z, w
    Vector picture;
};

struct CubePush
{
    Matrix clip_from_cube;
    Vector lamp;   // in the cube's space; last: the item's opacity
    Vector eye;
    Vector up;
};

struct LampPush
{
    Matrix clip_from_view;
    Vector lamp;   // in view space; last: the glow's radius
    Vector glow;
};
static_assert(sizeof(RoomPush) == 128 && std::is_trivially_copyable_v<RoomPush>);
static_assert(sizeof(CubePush) == 112 && std::is_trivially_copyable_v<CubePush>);
static_assert(sizeof(LampPush) == 96 && std::is_trivially_copyable_v<LampPush>);

/** What moves. */
struct Pose
{
    float angle = 0;         ///< Degrees of the cube around its axis
    float light_angle = 0;   ///< Degrees of the lamp around the cube
};

/**
 * One frame. Drawn in this order, back to front, there is no need for a depth
 * buffer: the room is behind everything, a cube without its back faces never
 * covers itself, and the lamp's glow is split between under and over the cube.
 */
struct Scene
{
    RoomPush room;         ///< room, 6 vertices
    LampPush glow_under;   ///< lamp, 6
    CubePush cube;         ///< cube, 36, back faces culled, with the rock's maps
    LampPush glow_over;    ///< lamp, 6
};

/**
 * 'size': the item's; the picture is the largest centered square, and the room goes on around it.
 * 'clip_from_picture': from that square (x and y in -1..1, y up, before the division by w) to Vulkan's clip space.
 */
[[nodiscard]] auto compose(const QSizeF& size, const QMatrix4x4& clip_from_picture, const Pose& pose, float opacity) -> Scene;

/** clip_from_picture for whoever draws in an image that is all the item's. */
[[nodiscard]] auto filling(const QSizeF& size) -> QMatrix4x4;
