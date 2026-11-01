#pragma once
#include "vk_config.hpp"

namespace vkl::loader
{
    [[nodiscard]] auto init(PFN_vkGetInstanceProcAddr custom = nullptr) -> bool;
    void load_instance(vk::Instance instance);
    void load_device(vk::Device device);
}
