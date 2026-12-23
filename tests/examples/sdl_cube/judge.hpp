#pragma once
// Looks at the picture for the test, instead of a person.

#include <owl/sdl/picture.h>

/** The cube held still, with the lamp in four places. */
struct Shots
{
    static constexpr float in_front_angle = 90.0F;   // degrees of Pose::light_angle
    static constexpr float behind_angle   = 270.0F;
    static constexpr float right_angle    = 40.0F;
    static constexpr float left_angle     = 140.0F;

    owl::sdl::Picture in_front;
    owl::sdl::Picture behind;
    owl::sdl::Picture right;
    owl::sdl::Picture left;
};

/**
 * Whether the stone, its bumps, the light and the shadow are all there; prints
 * what it measured. $VKL_CUBE_SHOTS=<folder> also saves the four pictures.
 */
[[nodiscard]] auto looks_right(const Shots& shots) -> bool;
