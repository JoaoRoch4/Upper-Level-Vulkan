#pragma once
#include <volk.h>                                              // every vkXxx becomes a function pointer (VK_NO_PROTOTYPES)
#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1                   // vk:: calls go through a runtime table
#define VULKAN_HPP_NO_EXCEPTIONS
#define VULKAN_HPP_ASSERT_ON_RESULT(x) static_cast<void>(0)    // every Result is checked by our code
#include <vulkan/vulkan.hpp>
