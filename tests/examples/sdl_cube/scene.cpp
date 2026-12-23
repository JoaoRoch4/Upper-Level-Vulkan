#include "scene.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace
{
    // ── just enough 3D arithmetic for one cube ──
    struct Point
    {
        float x{ 0.0F };
        float y{ 0.0F };
        float z{ 0.0F };
    };

    /** A rotation; (x, y, z) is the axis times the sine of half the angle. */
    struct Turn
    {
        float x{ 0.0F };
        float y{ 0.0F };
        float z{ 0.0F };
        float w{ 1.0F };
    };

    [[nodiscard]] constexpr auto cross(Point a, Point b) -> Point
    {
        return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
    }

    [[nodiscard]] constexpr auto operator+(Point a, Point b) -> Point { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    [[nodiscard]] constexpr auto operator*(float s, Point p) -> Point { return { s * p.x, s * p.y, s * p.z }; }

    [[nodiscard]] auto unit(Point p) -> Point { return (1.0F / std::hypot(p.x, p.y, p.z)) * p; }

    /** The opposite rotation. */
    [[nodiscard]] constexpr auto back(Turn t) -> Turn { return { -t.x, -t.y, -t.z, t.w }; }

    /** First b, then a. */
    [[nodiscard]] constexpr auto operator*(Turn a, Turn b) -> Turn
    {
        return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                 a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
    }

    [[nodiscard]] constexpr auto operator*(Turn t, Point p) -> Point
    {
        const Point axis{ t.x, t.y, t.z };
        const Point twice = 2.0F * cross(axis, p);
        return p + t.w * twice + cross(axis, twice);
    }

    // half a turn around Y: x and z change sides, y stays
    static_assert([] {
        const Point p = Turn{ 0.0F, 1.0F, 0.0F, 0.0F } * Point{ 1.0F, 2.0F, 3.0F };
        return p.x == -1.0F && p.y == 2.0F && p.z == -3.0F;
    }());

    [[nodiscard]] constexpr auto radians(float degrees) -> float { return degrees * std::numbers::pi_v<float> / 180.0F; }

    [[nodiscard]] auto around(Point axis, float degrees) -> Turn
    {
        const Point part = std::sin(radians(degrees) / 2.0F) * unit(axis);
        return { part.x, part.y, part.z, std::cos(radians(degrees) / 2.0F) };
    }

    [[nodiscard]] constexpr auto operator*(const Matrix& a, const Matrix& b) -> Matrix
    {
        Matrix result{};
        for (std::size_t column = 0; column < 4; ++column)
            for (std::size_t row = 0; row < 4; ++row)
                for (std::size_t k = 0; k < 4; ++k) result[column * 4 + row] += a[k * 4 + row] * b[column * 4 + k];
        return result;
    }

    [[nodiscard]] constexpr auto matrix(Turn t) -> Matrix
    {
        const Point x = t * Point{ 1.0F, 0.0F, 0.0F };
        const Point y = t * Point{ 0.0F, 1.0F, 0.0F };
        const Point z = t * Point{ 0.0F, 0.0F, 1.0F };
        return { x.x, x.y, x.z, 0.0F, y.x, y.y, y.z, 0.0F, z.x, z.y, z.z, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F };
    }

    [[nodiscard]] constexpr auto vector(Point p, float last) -> Vector { return { p.x, p.y, p.z, last }; }

    // ── the scene, the numbers of examples/qml_cube ──
    constexpr float eye_distance = 13.5F;
    constexpr float eye_above    = 14.0F;   // degrees
    constexpr float lens_angle   = 32.0F;   // degrees
    constexpr float nearest      = 1.0F;
    constexpr float farthest     = 30.0F;
    constexpr float lamp_orbit   = 3.0F;
    constexpr float glow_radius  = 0.75F;
    constexpr Point orbit_center{ 0.0F, 2.3F, 0.6F };
    constexpr Point side{ 1.0F, 0.0F, 0.0F };    // the X axis
    constexpr Point upward{ 0.0F, 1.0F, 0.0F };  // the Y axis

    /** The lens, looking from eye_distance away: y up, depth from -1 to 1. */
    [[nodiscard]] auto picture_from_view() -> Matrix
    {
        const float  zoom  = 1.0F / std::tan(radians(lens_angle) / 2.0F);
        const float  depth = farthest - nearest;
        const Matrix lens{ zoom, 0.0F, 0.0F, 0.0F,
                           0.0F, zoom, 0.0F, 0.0F,
                           0.0F, 0.0F, -(farthest + nearest) / depth, -1.0F,
                           0.0F, 0.0F, -2.0F * farthest * nearest / depth, 0.0F };
        const Matrix away{ 1.0F, 0.0F, 0.0F, 0.0F,
                           0.0F, 1.0F, 0.0F, 0.0F,
                           0.0F, 0.0F, 1.0F, 0.0F,
                           0.0F, 0.0F, -eye_distance, 1.0F };
        return lens * away;
    }

    /** How far the window reaches on each side, counted in halves of its largest centered square. */
    [[nodiscard]] auto reach(owl::sdl::Size size) -> std::array<float, 2>
    {
        const auto shorter = static_cast<float>(std::max(std::min(size.width, size.height), 1));
        return { static_cast<float>(size.width) / shorter, static_cast<float>(size.height) / shorter };
    }

    /**
     * The picture is the largest centered square, and the room goes on around it.
     * Vulkan's clip space, y down; vkc turns it into GL's in the .gles. Everything
     * sits at the middle depth: nothing is ever cut by the near or the far plane.
     */
    [[nodiscard]] auto filling(owl::sdl::Size size) -> Matrix
    {
        const auto [wide, high] = reach(size);
        return { 1.0F / wide, 0.0F, 0.0F, 0.0F,
                 0.0F, -1.0F / high, 0.0F, 0.0F,
                 0.0F, 0.0F, 0.0F, 0.0F,
                 0.0F, 0.0F, 0.5F, 1.0F };
    }

    [[nodiscard]] auto lamp_at(float degrees) -> Point
    {
        return orbit_center + around(side, 5.0F) * (around(upward, -degrees) * Point{ lamp_orbit, 0.0F, 0.0F });
    }
}

auto compose(owl::sdl::Size size, const Pose& pose) -> Scene
{
    constexpr float opacity           = 1.0F;
    const Matrix    clip_from_picture = filling(size);
    const Matrix    clip_from_view    = clip_from_picture * picture_from_view();

    const Turn  tipped    = around(side, eye_above);   // the room, seen from a little above
    const Point eye       = back(tipped) * Point{ 0.0F, 0.0F, eye_distance };
    const Point lamp      = lamp_at(pose.light_angle);
    const Point lamp_seen = tipped * lamp;

    const Turn turned         = around(side, 10.0F) * around({ 0.35F, 1.0F, 0.2F }, pose.angle);
    const Turn cube_from_room = back(turned);

    // the glow is drawn twice, under and over the cube, and the shares move from one to the other
    const float in_front = std::clamp(lamp_seen.z + 0.5F, 0.0F, 1.0F);
    const auto  glow     = [&](float share) -> LampPush {
        return { clip_from_view, vector(lamp_seen, glow_radius), { share * opacity, 0.0F, 0.0F, 0.0F } };
    };

    const auto [wide, high] = reach(size);
    return {
        .room       = { clip_from_picture, vector(eye, opacity), vector(lamp, 0.0F),
                        { cube_from_room.x, cube_from_room.y, cube_from_room.z, cube_from_room.w },
                        { wide, high, std::tan(radians(lens_angle) / 2.0F), 0.0F } },
        .glow_under = glow(1.0F - in_front),
        .cube       = { clip_from_view * matrix(tipped * turned), vector(cube_from_room * lamp, opacity),
                        vector(cube_from_room * eye, 0.0F), vector(cube_from_room * unit({ -0.4F, 1.0F, 0.5F }), 0.0F) },
        .glow_over  = glow(in_front),
    };
}

auto pose_at(double seconds) -> Pose
{
    const auto turns = [seconds](double period) { return static_cast<float>(std::fmod(seconds / period, 1.0)); };
    return { .angle = 360.0F * turns(8.0), .light_angle = 360.0F * (1.0F - turns(4.0)) };
}
