#pragma once
// Checks that need the validation layer (deliberate mistakes that must be
// reported) can only pass where the layer is installed. Wine has no Windows
// build of it, so the cross-compiled tests (MinGW + wine) skip those checks.
// Only there: CMake sets VKL_ALLOW_NO_VALIDATION just when cross-compiling,
// so on Linux a missing layer still fails the run instead of hiding.
#include <vkl/vk_config.hpp>
#include <algorithm>
#include <cstdlib>
#include <string_view>

namespace vkl::test
{
    /** True when the deliberate-mistake checks should run (and so must pass). */
    inline auto validation_checks() -> bool
    {
        if (std::getenv("VKL_ALLOW_NO_VALIDATION") == nullptr) return true;
        const auto [result, layers] = vk::enumerateInstanceLayerProperties();
        if (result != vk::Result::eSuccess) return false;
        return std::ranges::any_of(layers, [](const vk::LayerProperties& layer) {
            return std::string_view{ layer.layerName.data() } == "VK_LAYER_KHRONOS_validation";
        });
    }
}
