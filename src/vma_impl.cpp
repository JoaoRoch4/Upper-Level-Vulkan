// VMA's implementation, in a translation unit of its own:
// - outside the PCH, which already includes vk_mem_alloc.h without VMA_IMPLEMENTATION
//   (the include guard would then skip the implementation half);
// - outside the unity build, so the define can't leak into the API sources after it.
// Same configuration as the API: VMA_*_VULKAN_FUNCTIONS=0 come from CMake.
#include <vkl/vk_config.hpp>   // volk first: VMA must see VK_NO_PROTOTYPES
#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
