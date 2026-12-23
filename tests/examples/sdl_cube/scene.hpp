#pragma once
// The same room, cube and lamp as examples/qml_cube, without Qt: the shaders
// are those very files, so the numbers they are handed have to be the same too.
// One arithmetic serves the GLES and the Vulkan window.

#include <owl/sdl/size.h>

#include <array>
#include <type_traits>

// The shaders' push constants, byte for byte. Matrices are column by column, as in GLSL
using Matrix = std::array<float, 16>;
using Vector = std::array<float, 4>;

struct RoomPush
{
    Matrix clip_from_picture;
    Vector eye;    // in the room; last: opacity
    Vector lamp;   // in the room
    Vector cube;   // a quaternion: x, y, z, w
    Vector picture;
};

struct CubePush
{
    Matrix clip_from_cube;
    Vector lamp;   // in the cube's space; last: opacity
    Vector eye;
    Vector up;
};

struct LampPush
{
    Matrix clip_from_view;
    Vector lamp;   // in front of the eye; last: the glow's radius
    Vector glow;
};

static_assert(sizeof(RoomPush) == 128 && std::is_trivially_copyable_v<RoomPush>);
static_assert(sizeof(CubePush) == 112 && std::is_trivially_copyable_v<CubePush>);
static_assert(sizeof(LampPush) == 96 && std::is_trivially_copyable_v<LampPush>);

/** What moves, in degrees. */
struct Pose
{
    float angle{ 0.0F };         ///< The cube's turn
    float light_angle{ 0.0F };   ///< The lamp's: 0 to the right, 90 in front, 270 behind
};

/** One frame, in the order it is drawn: there is no depth buffer. */
struct Scene
{
    RoomPush room;         // 6 vertices
    LampPush glow_under;   // 6: the lamp behind the cube
    CubePush cube;         // 36, back faces culled
    LampPush glow_over;    // 6: the lamp in front of it
};

/** The frame of a window of that many pixels. */
[[nodiscard]] auto compose(owl::sdl::Size size, const Pose& pose) -> Scene;

/** Where the turn and the lamp are after that many seconds: a turn in 8 s, the lamp the other way in 4 s. */
[[nodiscard]] auto pose_at(double seconds) -> Pose;
