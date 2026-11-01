#pragma once
// The one place where the configuration of the third-party headers lives.
// It is in a header, not in CMake, so anything that includes vkl, built by
// any build system against libvkl.a, sees exactly what the library was built with.

#include <volk.h>                                              // every vkXxx becomes a function pointer (VK_NO_PROTOTYPES)
#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1                   // vk:: calls go through a runtime table
#define VULKAN_HPP_NO_EXCEPTIONS
#define VULKAN_HPP_ASSERT_ON_RESULT(x) static_cast<void>(0)    // every Result is checked by our code
#include <vulkan/vulkan.hpp>

// VMA gets every function from volk (vmaImportVulkanFunctionsFromVolk),
// never from linked symbols or its own loader
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
