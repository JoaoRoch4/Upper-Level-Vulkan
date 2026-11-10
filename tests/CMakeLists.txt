# Tests only. The library above never sees SDL or ImGui.

# Both programs load test.png from their working directory
configure_file(assets/test.png ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test.png COPYONLY)

# ── headless: no window; ctest runs it ──
# ── boost-ext/ut: C++20 test framework without macros ──
# From vcpkg (port bext-ut) when the build uses it; otherwise the same release
# pinned here, so the headless test still builds in Termux and offline (deps/ut)
find_package(ut CONFIG QUIET)
if(NOT TARGET Boost::ut)
    vkl_fetch(ut boost-ext/ut f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c none)   # v2.3.1, vcpkg's version
    FetchContent_MakeAvailable(ut)
    add_library(vkl_ut INTERFACE)
    target_include_directories(vkl_ut SYSTEM INTERFACE ${ut_SOURCE_DIR}/include)   # SYSTEM: vkl's warning flags stay on vkl
    target_compile_definitions(vkl_ut INTERFACE BOOST_UT_DISABLE_MODULE)          # header, not the C++20 module
    add_library(Boost::ut ALIAS vkl_ut)
endif()

add_executable(vkl_headless headless/headless.cpp)
target_compile_options(vkl_headless PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl_headless PRIVATE vkl::vkl Boost::ut)
add_test(NAME headless COMMAND vkl_headless WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
set_tests_properties(headless PROPERTIES TIMEOUT 60)   # a deadlock shows up as a timeout

# ── examples: small programs that show one feature each; also run as tests ──
add_executable(vkl_example_gpu_thread examples/gpu_thread.cpp)
target_compile_options(vkl_example_gpu_thread PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl_example_gpu_thread PRIVATE vkl::vkl)
add_test(NAME example_gpu_thread COMMAND vkl_example_gpu_thread)
set_tests_properties(example_gpu_thread PROPERTIES TIMEOUT 30)

add_executable(vkl_example_diagnosis examples/diagnosis.cpp)
target_compile_options(vkl_example_diagnosis PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl_example_diagnosis PRIVATE vkl::vkl)
add_test(NAME example_diagnosis COMMAND vkl_example_diagnosis)
set_tests_properties(example_diagnosis PROPERTIES TIMEOUT 60
    # Crash files in the build tree; the process dump is on: this test is the one that checks it
    ENVIRONMENT "VKL_CRASH_DIR=${CMAKE_CURRENT_BINARY_DIR}/vkl-crash")

# AST-generated descriptions (tools/vkl_meta.py): mostly static_asserts, so building is the test
add_executable(vkl_meta_test meta/meta.cpp)
target_compile_options(vkl_meta_test PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl_meta_test PRIVATE vkl::vkl)
add_test(NAME meta COMMAND vkl_meta_test)

# vkc: create, compile (glslang from PATH), validate, load and run every starter shader
if(VKL_VKC)
    add_executable(vkl_example_vkc examples/vkc.cpp)
    target_compile_options(vkl_example_vkc PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_example_vkc PRIVATE vkl::vkc)
    add_test(NAME example_vkc COMMAND vkl_example_vkc)
    set_tests_properties(example_vkc PROPERTIES TIMEOUT 120)

    # vkg: the same shaders on GLES 3.2 (EGL surfaceless here; Qt's context on the phone)
    find_library(VKL_EGL_LIBRARY EGL)
    if(VKL_VKG AND VKL_EGL_LIBRARY)
        add_executable(vkl_example_gles examples/gles.cpp)
        target_compile_options(vkl_example_gles PRIVATE ${VKL_WARNINGS})
        target_link_libraries(vkl_example_gles PRIVATE vkl::vkc vkl::vkg ${VKL_EGL_LIBRARY})
        add_test(NAME example_gles COMMAND vkl_example_gles)
        set_tests_properties(example_gles PROPERTIES TIMEOUT 120)
    endif()

    # vkshd + vkpipe: reflection, compute and graphics by pipeline and by shader object, hot reload, cache
    add_executable(vkl_example_pipe examples/pipe.cpp)
    target_compile_options(vkl_example_pipe PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_example_pipe PRIVATE vkl::vkc)
    add_test(NAME example_pipe COMMAND vkl_example_pipe)
    set_tests_properties(example_pipe PROPERTIES TIMEOUT 120)
endif()

# Cross-compiled (MinGW, run by wine through CMAKE_CROSSCOMPILING_EMULATOR):
# wine has no Windows validation layer, so the deliberate-mistake checks skip.
# See tests/common/validation_gate.hpp.
if(CMAKE_CROSSCOMPILING)
    set_property(TEST headless example_diagnosis APPEND PROPERTY ENVIRONMENT "VKL_ALLOW_NO_VALIDATION=1")
    # wine's dbghelp takes 3-11 s per MiniDumpWriteDump (measured; real Windows: under a second)
    set_tests_properties(example_diagnosis PROPERTIES TIMEOUT 120)
endif()

# KTX2 (feature "ktx"): writes its own .ktx2 files with libktx, loads them through TextureFactory, reads every mip back
if(VKL_KTX)
    add_executable(vkl_example_ktx examples/ktx.cpp)
    target_compile_options(vkl_example_ktx PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_example_ktx PRIVATE vkl::vkl KTX::ktx Boost::ut)
    add_test(NAME example_ktx COMMAND vkl_example_ktx)
    set_tests_properties(example_ktx PROPERTIES TIMEOUT 60)
endif()

# FFmpeg (feature "video"): FFmpeg's Vulkan device is vkl's; FFmpeg uploads, vkl reads, both submit at once
if(VKL_VIDEO)
    add_executable(vkl_example_ffmpeg examples/ffmpeg.cpp)
    target_compile_options(vkl_example_ffmpeg PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_example_ffmpeg PRIVATE vkl::vkl Boost::ut)   # FFmpeg comes through vkl (PUBLIC)
    add_test(NAME example_ffmpeg COMMAND vkl_example_ffmpeg)
    set_tests_properties(example_ffmpeg PROPERTIES TIMEOUT 60)
endif()

# reflect-cpp (vcpkg): prints vkl's plain structs as JSON, field names included, no hand-written printers
if(VKL_REFLECT)
    find_package(reflectcpp CONFIG REQUIRED)
    add_executable(vkl_example_reflect examples/reflect.cpp)
    target_compile_options(vkl_example_reflect PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_example_reflect PRIVATE vkl::vkl reflectcpp::reflectcpp)
    add_test(NAME example_reflect COMMAND vkl_example_reflect)
    set_tests_properties(example_reflect PROPERTIES TIMEOUT 30)
endif()

if(NOT VKL_BUILD_BENCH)
    return()   # everything below needs SDL3 + ImGui
endif()

# ── test-only dependencies ──
vkl_fetch(imgui ocornut/imgui  391f714c3736206b896b63d6d5dfbc6a5e7ed4aa none)
vkl_fetch(sdl3  libsdl-org/SDL bd9f6ca9ff0e9509f49980fc1b70837f54b6f244)

# SDL3: static, Wayland only (KDE Plasma), no tests/examples
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_X11 OFF CACHE BOOL "" FORCE)
set(SDL_WAYLAND ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(imgui sdl3)

# ImGui + SDL3/Vulkan backends; Vulkan through volk, from libvkl.a
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK)
target_link_libraries(imgui PUBLIC vkl::vkl SDL3::SDL3-static)

# ── bench: SDL3 + ImGui window ──
add_executable(vkl_bench bench/main.cpp bench/test_screen.cpp)
target_compile_options(vkl_bench PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl_bench PRIVATE vkl::vkl imgui)
# The hello triangle: SDL3 window + Presenter + vkpipe, shaders compiled from GLSL by vkc, hot reload
if(VKL_VKC)
    add_executable(vkl_triangle examples/triangle/main.cpp)
    target_compile_options(vkl_triangle PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_triangle PRIVATE vkl::vkc SDL3::SDL3-static)
    # Sources stay in the repo (edit them there while it runs); the .spv go to the build folder
    target_compile_definitions(vkl_triangle PRIVATE
        VKL_TRIANGLE_SOURCES="${CMAKE_CURRENT_SOURCE_DIR}/examples/triangle"
        VKL_TRIANGLE_SPV="${CMAKE_CURRENT_BINARY_DIR}/triangle-spv")
    add_test(NAME triangle COMMAND vkl_triangle --frames 60)
    set_tests_properties(triangle PROPERTIES TIMEOUT 60 LABELS display)
endif()

# Needs a display (Wayland); skip with: ctest -LE display
add_test(NAME bench_autopilot COMMAND vkl_bench --frames 60 WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
set_tests_properties(bench_autopilot PROPERTIES TIMEOUT 120 LABELS display)
