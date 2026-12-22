#include "three_ways.hpp"

// The build has no vkc, vkg or glesk: nothing to compare
namespace vkl
{
    struct ThreeWays::State {};

    ThreeWays::ThreeWays() : state_{} {}
    ThreeWays::~ThreeWays() = default;
    void ThreeWays::draw(float) {}
    auto ThreeWays::take() -> std::vector<Drawing> { return {}; }
}
