cmake_minimum_required(VERSION 3.25)
project(vkl_test LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ── dependencies pinned to the exact commits that were compiled and tested ──
# Override any of them with a local checkout: -DFETCHCONTENT_SOURCE_DIR_<NAME>=/path
include(FetchContent)
function(vkl_fetch name repo commit)
    set(extra "")
    if(ARGN)   # "none" = a subdir with no CMakeLists: download only, we wire the sources ourselves
        list(APPEND extra SOURCE_SUBDIR ${ARGN})
    endif()
    # Archive URL instead of git clone: no history download, works with any commit hash
    FetchContent_Declare(${name}
        URL https://github.com/${repo}/archive/${commit}.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        ${extra})
endfunction()

vkl_fetch(vulkan_headers KhronosGroup/Vulkan-Headers                     9fbc2a782ee3f8a4db64e7d991e23da75e893f44 none)
vkl_fetch(vma            GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator   0f1a757da579831283413295cc7f3b47eb521c77 none)
vkl_fetch(volk           zeux/volk                                        aa76c86ae99aa76f7411c981dc885f68a08513b5 none)
vkl_fetch(imgui          ocornut/imgui                                    391f714c3736206b896b63d6d5dfbc6a5e7ed4aa none)
vkl_fetch(stb            nothings/stb                                     003501f6d7a8668ce8b6d875e34dd97ad0d5d5b5 none)
vkl_fetch(sdl3           libsdl-org/SDL                                   bd9f6ca9ff0e9509f49980fc1b70837f54b6f244)

# SDL3: static, Wayland only (KDE Plasma), no tests/examples
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_X11 OFF CACHE BOOL "" FORCE)
set(SDL_WAYLAND ON CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(vulkan_headers vma volk imgui stb sdl3)

# ── header-only deps (SYSTEM: their warnings don't count against our flags) ──
add_library(vk_headers INTERFACE)
target_include_directories(vk_headers SYSTEM INTERFACE
    ${vulkan_headers_SOURCE_DIR}/include
    ${vma_SOURCE_DIR}/include
    ${stb_SOURCE_DIR})

# ── volk: replaces linking libvulkan ──
add_library(volk STATIC ${volk_SOURCE_DIR}/volk.c)
target_include_directories(volk SYSTEM PUBLIC ${volk_SOURCE_DIR})
target_link_libraries(volk PUBLIC vk_headers ${CMAKE_DL_LIBS})

# ── stb implementation, isolated from our strict warnings ──
add_library(stb_impl STATIC src/stb_impl.cpp)
target_link_libraries(stb_impl PRIVATE vk_headers)

# ── ImGui + SDL3/Vulkan backends using volk ──
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK)
target_link_libraries(imgui PUBLIC volk SDL3::SDL3-static)

# ── vkl: the engine layer, shared by the app and the headless test ──
add_library(vkl STATIC
    src/loader.cpp src/debug.cpp src/deletion_queue.cpp src/image_state.cpp src/blit.cpp src/frame.cpp
    src/gpu_factory.cpp src/alloc.cpp src/gpu_global.cpp
    src/command_pool.cpp src/texture_factory.cpp src/swapchain.cpp)
target_include_directories(vkl PUBLIC src)
target_compile_definitions(vkl PUBLIC
    $<$<CONFIG:Debug,RelWithDebInfo>:APP_LOGGING>
    VMA_STATIC_VULKAN_FUNCTIONS=0
    VMA_DYNAMIC_VULKAN_FUNCTIONS=0)
set(VKL_WARNINGS
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wold-style-cast -Wshadow
    -Wno-missing-field-initializers)   # designated initializers zero the omitted fields on purpose
target_compile_options(vkl PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl PUBLIC volk vk_headers PRIVATE stb_impl)

# ── apps ──
add_executable(vkl_test src/main.cpp src/test_screen.cpp)
target_compile_options(vkl_test PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl_test PRIVATE vkl imgui SDL3::SDL3-static)
configure_file(test.png ${CMAKE_BINARY_DIR}/test.png COPYONLY)   # vkl_test loads it from the working dir

# No window, no SDL: exercises the engine layer and the validation messenger (runs in CI or over SSH)
add_executable(vkl_headless tests/headless.cpp)
target_compile_options(vkl_headless PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl_headless PRIVATE vkl)
