# Tests only. The library above never sees SDL or ImGui.

# Both programs load test.png from their working directory
configure_file(assets/test.png ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test.png COPYONLY)

# ── headless: no window; ctest runs it ──
add_executable(vkl_headless headless/headless.cpp)
target_compile_options(vkl_headless PRIVATE ${VKL_WARNINGS})
target_link_libraries(vkl_headless PRIVATE vkl::vkl)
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

# glesk: its own GLES 3.2 context, jobs in order, errors, stopping. No Vulkan, no shader compiler: the .gles is inline
if(VKL_GLESK)
    add_executable(vkl_example_glesk examples/glesk.cpp)
    target_compile_options(vkl_example_glesk PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_example_glesk PRIVATE vkl::glesk)
    add_test(NAME example_glesk COMMAND vkl_example_glesk)
    set_tests_properties(example_glesk PROPERTIES TIMEOUT 60)   # a deadlock shows up as a timeout
endif()

# vkc: create, compile (glslang from PATH), validate, load and run every starter shader
if(VKL_VKC)
    add_executable(vkl_example_vkc examples/vkc.cpp)
    target_compile_options(vkl_example_vkc PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_example_vkc PRIVATE vkl::vkc)
    add_test(NAME example_vkc COMMAND vkl_example_vkc)
    set_tests_properties(example_vkc PROPERTIES TIMEOUT 120)

    # vkg: the same shaders on GLES 3.2 (EGL surfaceless here; Qt's context on the phone). VKL_EGL_LIBRARY: ../CMakeLists.txt
    if(VKL_VKG AND VKL_EGL_LIBRARY)
        add_executable(vkl_example_gles examples/gles.cpp)
        target_compile_options(vkl_example_gles PRIVATE ${VKL_WARNINGS})
        target_link_libraries(vkl_example_gles PRIVATE vkl::vkc vkl::vkg ${VKL_EGL_LIBRARY})
        if(VKL_KTX)
            target_link_libraries(vkl_example_gles PRIVATE KTX::ktx)   # the test makes its own .ktx2
        endif()
        add_test(NAME example_gles COMMAND vkl_example_gles)
        set_tests_properties(example_gles PROPERTIES TIMEOUT 120)
    endif()

    # pbr: one scene on Vulkan, OpenGL and OpenGL ES by the same code, and the pictures compared
    if(VKL_VKG AND VKL_EGL_LIBRARY)
        add_executable(vkl_example_pbr examples/pbr.cpp)
        target_compile_options(vkl_example_pbr PRIVATE ${VKL_WARNINGS})
        target_compile_definitions(vkl_example_pbr PRIVATE PBR_SHADERS="${PROJECT_SOURCE_DIR}/shaders/pbr")
        target_link_libraries(vkl_example_pbr PRIVATE vkl::pbr-vulkan vkl::pbr-gl ${VKL_EGL_LIBRARY})
        if(VKL_KTX)
            target_link_libraries(vkl_example_pbr PRIVATE KTX::ktx)   # the test makes its own .ktx2
        endif()
        add_test(NAME example_pbr COMMAND vkl_example_pbr)
        add_executable(vkl_example_pace examples/pace.cpp)
        target_compile_options(vkl_example_pace PRIVATE ${VKL_WARNINGS})
        target_link_libraries(vkl_example_pace PRIVATE vkl::pbr-vulkan)
        add_test(NAME example_pace COMMAND vkl_example_pace)
        set_tests_properties(example_pbr PROPERTIES TIMEOUT 120)
        # The compiled shaders are the sources'; it needs slangc, as they do
        find_program(VKL_SLANGC slangc)
        if(VKL_SLANGC)
            set_target_properties(vkl_pbr_shaders PROPERTIES EXCLUDE_FROM_ALL OFF)
            add_test(NAME pbr_shaders COMMAND vkl_pbr_shaders ${PROJECT_SOURCE_DIR}/shaders/pbr ${PROJECT_SOURCE_DIR}/src/pbr --check)
        endif()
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

# reflect-cpp (vcpkg): prints vkl's plain structs as JSON, field names included, no hand-written printers
if(VKL_REFLECT)
    find_package(reflectcpp CONFIG REQUIRED)
    add_executable(vkl_example_reflect examples/reflect.cpp)
    target_compile_options(vkl_example_reflect PRIVATE ${VKL_WARNINGS})
    target_link_libraries(vkl_example_reflect PRIVATE vkl::vkl reflectcpp::reflectcpp)
    add_test(NAME example_reflect COMMAND vkl_example_reflect)
    set_tests_properties(example_reflect PROPERTIES TIMEOUT 30)
endif()

# Qt Quick: a cube turning in a QML window, drawn by vkg in Qt's GLES context, and by the vkl through vkqt
if(VKL_BUILD_QML)
    if(NOT (VKL_VKC AND VKL_VKG AND VKL_VKQT AND VKL_GLES_LIBRARY))
        message(FATAL_ERROR "VKL_BUILD_QML needs VKL_VKC, VKL_VKG, VKL_VKQT and the GLES library")
    endif()
    add_subdirectory(examples/qml_cube)
    add_subdirectory(examples/confetti_cube)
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
# Its "three ways" window: one GLSL triangle drawn by vkl, vkg and glesk
if(TARGET vkc AND TARGET glesk)
    target_sources(vkl_bench PRIVATE bench/three_ways.cpp)
    target_link_libraries(vkl_bench PRIVATE vkl::vkc vkl::glesk)
    target_compile_definitions(vkl_bench PRIVATE
        VKL_BENCH_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/examples/triangle"
        VKL_BENCH_SPV="${CMAKE_CURRENT_BINARY_DIR}/bench-spv")
else()
    target_sources(vkl_bench PRIVATE bench/three_ways_none.cpp)
endif()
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
# The rock cube of qml_cube without Qt: windows by the stl's owl::sdl, one in GLES and one in Vulkan
if(VKL_VKC AND VKL_VKG AND VKL_GLES_LIBRARY)
    if(NOT TARGET owl::sdl)
        add_subdirectory(${owlstl_SOURCE_DIR}/src/external/sdl ${CMAKE_CURRENT_BINARY_DIR}/owl-sdl)   # uses the SDL above
    endif()
    add_subdirectory(examples/sdl_cube)
endif()

# Needs a display (Wayland); skip with: ctest -LE display
add_test(NAME bench_autopilot COMMAND vkl_bench --frames 60 WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
set_tests_properties(bench_autopilot PROPERTIES TIMEOUT 120 LABELS display)
