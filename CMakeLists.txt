cmake_minimum_required(VERSION 3.25)
project(vkl LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)   # clangd, clang-tidy and build.py --emit read it

# Tests are on when vkl is the top project, off when someone adds it as a subdirectory
option(VKL_BUILD_TESTS "Build the headless test (no window, runs anywhere vkl compiles)" ${PROJECT_IS_TOP_LEVEL})
# The bench needs SDL3 with a Wayland window: off on Android (Termux has neither)
if(ANDROID)
    set(vkl_bench_default OFF)
else()
    set(vkl_bench_default ${VKL_BUILD_TESTS})
endif()
option(VKL_BUILD_BENCH "Build the SDL3 + ImGui test bench (needs Wayland)" ${vkl_bench_default})
# Qt is found only for these two, never by the other libraries: off unless asked for (build.py --qml)
option(VKL_BUILD_QML "Build the Qt Quick examples: a cube on GLES and on Vulkan in a QML window (needs Qt 6)" OFF)
option(VKL_VKQT "vkqt: the vkl inside Qt Quick and QVulkanWindow (libvkqt.a, needs Qt 6)" ${VKL_BUILD_QML})
option(VKL_REFLECT "Readable introspection example with reflect-cpp (from vcpkg)" OFF)
# vkc: shader files and compilers. Heavy to build (SPIRV-Tools), and Android never runs Vulkan here
if(ANDROID)
    set(vkl_vkc_default OFF)
else()
    set(vkl_vkc_default ON)
endif()
option(VKL_VKC "vkc: SPIR-V/Slang/GLSL/HLSL/OpenCL files, compilers and SPIRV-Tools (libvkc.a)" ${vkl_vkc_default})
option(VKL_PCH "Precompiled header for libvkl" ON)
option(VKL_UNITY "Unity build for libvkl (fewer, bigger translation units)" ON)
set(VKL_UNITY_BATCH auto CACHE STRING "API sources per unity file: auto (one file per core), 0 (all in one) or N")

# Everything built lands in two folders: build/lib (libvkl.a) and build/bin (tests)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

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

# What the library needs. SDL3 and ImGui are test-only: see tests/CMakeLists.txt
vkl_fetch(vulkan_headers KhronosGroup/Vulkan-Headers                   9fbc2a782ee3f8a4db64e7d991e23da75e893f44 none)
vkl_fetch(vma            GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator 0f1a757da579831283413295cc7f3b47eb521c77 none)
vkl_fetch(volk           zeux/volk                                      aa76c86ae99aa76f7411c981dc885f68a08513b5 none)
vkl_fetch(stb            nothings/stb                                   003501f6d7a8668ce8b6d875e34dd97ad0d5d5b5 none)
FetchContent_MakeAvailable(vulkan_headers vma volk stb)

# The stl's core, owl::owl (libowl.a: no Qt, no Vulkan): vkl's threads and locks are owl::async's (the
# user, 2026-12-22: "Usar a stl no vkl"), so its registry and watchdog see them. Inside owl-stl's own build
# (owl::vk, owl::gl, owl::glesk) the target is already there and this commit isn't used.
if(NOT TARGET owl::owl)
    FetchContent_Declare(owlstl
        URL https://github.com/JoaoRoch4/owl-stl/archive/f84bcda19b32c84492d5af346dc48d9a484338da.tar.gz   # 0.28.0
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SYSTEM)   # its headers aren't held to our warnings
    FetchContent_MakeAvailable(owlstl)
endif()

if(VKL_VKC)
    # SPIRV-Tools and its headers from the same Vulkan SDK tag (vulkan-sdk-1.4.363.0): they must match
    vkl_fetch(spirv_headers KhronosGroup/SPIRV-Headers 496543121ce6419f23d6fa5d7194ba66c36212d2 none)
    vkl_fetch(spirv_tools   KhronosGroup/SPIRV-Tools   ef96ed763b43b59b33b31b362f09a02b729fa1c9 none)
    # SPIRV-Reflect (same SDK tag): one C file that reads bindings, push constants and stages out of SPIR-V
    vkl_fetch(spirv_reflect KhronosGroup/SPIRV-Reflect f3e261fda74ca81b44d1941931c6b7b5fe236d0e none)
    # SPIRV-Cross (same SDK tag): SPIR-V -> GLSL ES 3.20 for vkg, at build time only
    vkl_fetch(spirv_cross KhronosGroup/SPIRV-Cross f11ba9f0b21ba8fc15153d50a2a1ae31ab1cf8f7 none)
    FetchContent_MakeAvailable(spirv_headers spirv_tools spirv_reflect spirv_cross)
    # Library only: no spirv-* executables, no tests, no install, our warnings are not theirs
    set(SPIRV_SKIP_EXECUTABLES ON CACHE BOOL "" FORCE)
    set(SPIRV_SKIP_TESTS ON CACHE BOOL "" FORCE)
    set(SKIP_SPIRV_TOOLS_INSTALL ON CACHE BOOL "" FORCE)
    set(SPIRV_WERROR OFF CACHE BOOL "" FORCE)
    set(SPIRV-Headers_SOURCE_DIR ${spirv_headers_SOURCE_DIR})   # SPIRV-Tools looks for this exact name
    # EXCLUDE_FROM_ALL: only what libvkc links (SPIRV-Tools-static) gets built
    add_subdirectory(${spirv_tools_SOURCE_DIR} ${spirv_tools_BINARY_DIR} EXCLUDE_FROM_ALL SYSTEM)
    # Only the core and the GLSL backend: no CLI, no tests, no other languages
    foreach(option SPIRV_CROSS_CLI SPIRV_CROSS_ENABLE_TESTS SPIRV_CROSS_ENABLE_HLSL SPIRV_CROSS_ENABLE_MSL SPIRV_CROSS_ENABLE_CPP
                   SPIRV_CROSS_ENABLE_REFLECT SPIRV_CROSS_ENABLE_C_API SPIRV_CROSS_ENABLE_UTIL)
        set(${option} OFF CACHE BOOL "" FORCE)
    endforeach()
    set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
    add_subdirectory(${spirv_cross_SOURCE_DIR} ${spirv_cross_BINARY_DIR} EXCLUDE_FROM_ALL SYSTEM)
endif()

# Strict warnings for our C++ only (the genex keeps C++-only flags away from volk.c)
set(VKL_WARNINGS
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wold-style-cast -Wshadow
                              -Wno-missing-field-initializers>   # designated initializers zero the rest on purpose
    # clang only: an OWL_GUARDED_BY member touched without its lock is a build error, not a review comment
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:Clang>>:-Wthread-safety -Werror=thread-safety>
    # clang 23 on: a reference or view used after what it points into is gone, followed along a whole
    # function. Only the permissive half (the sure ones), as the stl: the rest takes a lambda that
    # captures a container by reference for a use of its elements
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:Clang>,$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,23>>:-Wlifetime-safety-permissive>)

# ── libvkl.a: the API, plus the third-party code it needs, in one archive ──
set(VKL_API_SOURCES
    src/loader.cpp src/debug.cpp src/deletion_queue.cpp src/image_state.cpp src/blit.cpp src/frame.cpp
    src/gpu_factory.cpp src/alloc.cpp src/gpu_global.cpp src/command_pool.cpp src/texture_factory.cpp src/bc7.cpp
    src/swapchain.cpp src/gpu_queue.cpp src/gpu_thread.cpp src/cmd.cpp src/presenter.cpp src/diagnosis.cpp src/os_thread.cpp
    src/os_console.cpp src/os_process.cpp src/crash.cpp src/file.cpp)

# Third-party implementations compiled into the same .a, so a consumer links one file:
# - volk.c: the Vulkan loader (no libvulkan link; it's dlopen'ed at runtime)
# - vma_impl.cpp / stb_impl.cpp: header libraries' implementation halves
set(VKL_THIRD_PARTY_SOURCES ${volk_SOURCE_DIR}/volk.c src/vma_impl.cpp src/stb_impl.cpp)

add_library(vkl STATIC ${VKL_API_SOURCES} ${VKL_THIRD_PARTY_SOURCES})
add_library(vkl::vkl ALIAS vkl)

target_include_directories(vkl PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                                      $<INSTALL_INTERFACE:include>)
# SYSTEM: warnings inside third-party headers don't count against our flags
target_include_directories(vkl SYSTEM PUBLIC
    $<BUILD_INTERFACE:${vulkan_headers_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${vma_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${volk_SOURCE_DIR}>)
target_include_directories(vkl SYSTEM PRIVATE ${stb_SOURCE_DIR})   # stb never shows in a public header

# Debug and RelWithDebInfo get logs, names and validation; the genex is evaluated per consumer config
target_compile_definitions(vkl PUBLIC $<$<CONFIG:Debug,RelWithDebInfo>:APP_LOGGING>)
target_compile_options(vkl PRIVATE ${VKL_WARNINGS})
find_package(Threads REQUIRED)
# std::stacktrace for vkl::exception: libstdc++ keeps it in libstdc++exp (GCC 14+, or clang on libstdc++);
# libc++ (Termux) has none, and the report simply leaves the stack out.
# The compiler says where it is: the folder differs per distro (x86_64-linux-gnu/14 on Ubuntu,
# x86_64-redhat-linux/15 on Fedora and Nobara). It prints the bare name when it has none.
if(NOT ANDROID AND NOT CMAKE_CXX_FLAGS MATCHES "stdlib=libc\\+\\+")
    execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=libstdc++exp.a
                    OUTPUT_VARIABLE VKL_STDCXX_EXP OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(IS_ABSOLUTE "${VKL_STDCXX_EXP}" AND EXISTS "${VKL_STDCXX_EXP}")
        target_link_libraries(vkl PUBLIC ${VKL_STDCXX_EXP})
    else()
        # Headers that declare std::stacktrace without the library to link it: build without the stack
        target_compile_definitions(vkl PRIVATE VKL_NO_STACKTRACE)
    endif()
endif()
target_link_libraries(vkl PUBLIC owl::owl ${CMAKE_DL_LIBS} Threads::Threads)   # -ldl: volk dlopens libvulkan.so.1; GpuThread

# Third-party sources: no warnings (not our code), no PCH (its includes would change
# their configuration), no unity (VMA_IMPLEMENTATION must not leak into other files)
set_source_files_properties(${VKL_THIRD_PARTY_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-w"
    SKIP_PRECOMPILE_HEADERS ON
    SKIP_UNITY_BUILD_INCLUSION ON)

# Per-OS files include <windows.h> on Windows: its macros (min, max, near) stay in their own unit
set_source_files_properties(src/os_thread.cpp src/os_console.cpp src/os_process.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

if(VKL_PCH)
    # C++ only: volk.c is C and must not receive a C++ precompiled header
    target_precompile_headers(vkl PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/pch.hpp>")
endif()

if(VKL_UNITY)
    # auto: split the API sources so every core gets one unity file.
    # Measured on 2 cores (Debug, 12 API sources), clean / one file touched:
    #   no PCH, no unity 83 s / 11 s | PCH only 41 s / 3 s | unity only 16 s / 16 s
    #   PCH + unity in one file 32 s / 7 s | PCH + unity, batches of 6 31 s / 5 s
    set(batch ${VKL_UNITY_BATCH})
    if(batch STREQUAL "auto")
        cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)
        list(LENGTH VKL_API_SOURCES api_count)
        math(EXPR batch "(${api_count} + ${cores} - 1) / ${cores}")   # ceil(sources / cores)
        if(batch LESS 2)
            set(batch 2)   # one source per "unity" file would be a plain build with extra steps
        endif()
    endif()
    message(STATUS "vkl: unity build, ${batch} API sources per file")
    set_target_properties(vkl PROPERTIES
        UNITY_BUILD ON
        UNITY_BUILD_BATCH_SIZE ${batch})
endif()

# ── libvkg.a: the vkpipe way on OpenGL ES 3.2 (Android's player draws with GLES through Qt) ──
# Only the GLES headers: functions come from the caller's loader, so nothing to link (and no Vulkan, no Qt)
find_path(VKL_GLES3_INCLUDE GLES3/gl32.h)
if(VKL_GLES3_INCLUDE)
    set(vkl_vkg_default ON)
else()
    set(vkl_vkg_default OFF)
endif()
option(VKL_VKG "vkg: GLES 3.2 runtime for shaders translated by vkc (libvkg.a)" ${vkl_vkg_default})
# KTX2 textures on the libktx (the user, 2026-12-20: "Faz wrappers do ktx no vkl"): off by default, so an
# app that has its own libktx (the OwlView, through owl::texture) never links a second one. From vcpkg
# (vcpkg.json's "ktx" feature, build.py --ktx) or anywhere CMAKE_PREFIX_PATH finds KtxConfig.cmake.
option(VKL_KTX "KTX2 textures: vkg::Texture::from_ktx2 and TextureFactory::from_ktx2 (libktx)" OFF)
if(VKL_KTX)
    find_package(Ktx CONFIG REQUIRED)
endif()
if(VKL_VKG)
    add_library(vkg STATIC src/vkg/gl.cpp src/vkg/objects.cpp src/vkg/program.cpp src/vkg/bound.cpp src/vkg/ktx.cpp)
    add_library(vkl::vkg ALIAS vkg)
    target_include_directories(vkg PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
    target_include_directories(vkg SYSTEM PUBLIC ${VKL_GLES3_INCLUDE})
    target_compile_features(vkg PUBLIC cxx_std_23)
    target_link_libraries(vkg PUBLIC owl::owl)   # the lock in vkg::init
    target_compile_options(vkg PRIVATE ${VKL_WARNINGS})
    # 0 or 1, never undefined: tests and callers can #if on it
    target_compile_definitions(vkg PUBLIC VKL_KTX=$<BOOL:${VKL_KTX}>)
    if(VKL_KTX)
        target_link_libraries(vkg PRIVATE KTX::ktx)
    endif()
endif()

# ── libpbr-gl.a and libpbr-vulkan.a: meshes in physically based light, the same classes on each API ──
# (the user, 2026-12-26: "Faz mais classes no VKL para cuidar do PBR", "faz uma abstração tanto para Vulkan
# quanto para OpenGL e OpenGLS"). Each has what the API does its own way; include/pbr/pbr.hpp has the rest.
if(VKL_VKG)
    add_library(pbr-gl STATIC src/pbr/pbr.cpp src/pbr/pace.cpp src/pbr/gl.cpp src/pbr/shaders_gles.cpp)
    add_library(vkl::pbr-gl ALIAS pbr-gl)
    target_link_libraries(pbr-gl PUBLIC vkg)
    target_compile_options(pbr-gl PRIVATE ${VKL_WARNINGS})
endif()
if(VKL_VKC)
    add_library(pbr-vulkan STATIC src/pbr/pbr.cpp src/pbr/pace.cpp src/pbr/vulkan.cpp src/pbr/shaders_spirv.cpp)
    add_library(vkl::pbr-vulkan ALIAS pbr-vulkan)
    target_link_libraries(pbr-vulkan PUBLIC vkc)
    target_compile_options(pbr-vulkan PRIVATE ${VKL_WARNINGS})
    target_compile_definitions(pbr-vulkan PRIVATE VKL_KTX=$<BOOL:${VKL_KTX}>)
    if(VKL_KTX)
        target_link_libraries(pbr-vulkan PRIVATE KTX::ktx)
    endif()
    # The shaders of both, out of shaders/pbr (build.py --pbr)
    add_executable(vkl_pbr_shaders EXCLUDE_FROM_ALL tools/pbr_shaders.cpp)
    target_link_libraries(vkl_pbr_shaders PRIVATE vkc)
    target_compile_options(vkl_pbr_shaders PRIVATE ${VKL_WARNINGS})
endif()

# ── libglesk.a: a GLES 3.2 context of its own, a thread that owns it and the driver's messages, over vkg ──
# (the user, 2026-12-22: "Faz a glesk"). Links EGL and GLES, never Vulkan or Qt.
find_path(VKL_EGL_INCLUDE EGL/egl.h)
find_library(VKL_EGL_LIBRARY EGL)
find_library(VKL_GLES_LIBRARY NAMES GLESv3 GLESv2)   # Android names it v3; Mesa's and glvnd's v2 has all of 3.2
if(VKL_VKG AND VKL_EGL_INCLUDE AND VKL_EGL_LIBRARY AND VKL_GLES_LIBRARY)
    set(vkl_glesk_default ON)
else()
    set(vkl_glesk_default OFF)
endif()
option(VKL_GLESK "glesk: GLES 3.2 context and GPU thread over vkg (libglesk.a, needs EGL and GLES)" ${vkl_glesk_default})
if(VKL_GLESK)
    if(NOT VKL_VKG)
        message(FATAL_ERROR "VKL_GLESK needs VKL_VKG")
    endif()
    # os_thread.cpp again: thread names and ids without linking libvkl.a, which brings Vulkan. A program with both
    # archives still gets one copy: the linker takes an archive member only for symbols it still misses.
    add_library(glesk STATIC src/glesk/context.cpp src/glesk/gpu_thread.cpp src/os_thread.cpp)
    add_library(vkl::glesk ALIAS glesk)
    target_include_directories(glesk SYSTEM PRIVATE ${VKL_EGL_INCLUDE})   # vkg brings the GLES headers
    target_compile_options(glesk PRIVATE ${VKL_WARNINGS})
    target_compile_definitions(glesk PUBLIC $<$<CONFIG:Debug,RelWithDebInfo>:APP_LOGGING>)   # vkl::build::debug
    target_link_libraries(glesk PUBLIC vkg owl::owl ${VKL_EGL_LIBRARY} ${VKL_GLES_LIBRARY} ${CMAKE_DL_LIBS} Threads::Threads)
endif()

# ── libvkc.a: shader files, compilers and SPIR-V tools (namespace vkc), on top of libvkl ──
if(VKL_VKC)
    # vkc (files, compilers), vkshd (shaders, reflection, shader objects), vkpipe (pipelines, binding by name)
    add_library(vkc STATIC
        src/vkc/spirv.cpp src/vkc/tool.cpp src/vkc/build.cpp src/vkc/starter.cpp src/vkc/load.cpp src/vkc/gles.cpp
        src/vkshd/shader.cpp src/vkshd/layout.cpp src/vkshd/objects.cpp src/vkshd/reload.cpp
        src/vkpipe/pipeline.cpp src/vkpipe/bound.cpp src/vkpipe/cache.cpp
        ${spirv_reflect_SOURCE_DIR}/spirv_reflect.c)
    add_library(vkl::vkc ALIAS vkc)
    target_link_libraries(vkc PUBLIC vkl PRIVATE SPIRV-Tools-static spirv-cross-glsl)   # both stay out of vkc's headers
    target_include_directories(vkc SYSTEM PRIVATE ${spirv_reflect_SOURCE_DIR})   # and so does SPIRV-Reflect
    target_compile_options(vkc PRIVATE ${VKL_WARNINGS})
    set_source_files_properties(${spirv_reflect_SOURCE_DIR}/spirv_reflect.c PROPERTIES COMPILE_OPTIONS "-w")
endif()

# ── libvkqt.a: the vkl inside Qt, the one part that sees it (the user, 2026-12-23: "um wrapper pro QT") ──
if(VKL_VKQT)
    if(ANDROID OR NOT VKL_VKC)
        message(FATAL_ERROR "VKL_VKQT needs VKL_VKC, and a desktop: on Android Qt Quick stays on OpenGL ES (vkg)")
    endif()
    find_package(Qt6 6.7 REQUIRED COMPONENTS Quick)   # 6.7: QVulkanWindow::setEnabledFeaturesModifier with Vulkan 1.1+ features
    set(VKL_VKQT_SOURCES src/vkqt/frame.cpp src/vkqt/instance.cpp src/vkqt/picture_node.cpp src/vkqt/quick.cpp src/vkqt/window.cpp)
    # The headers are listed for moc: it only looks at files it is given
    add_library(vkqt STATIC ${VKL_VKQT_SOURCES} include/vkqt/quick.hpp include/vkqt/window.hpp src/vkqt/picture_node.hpp)
    add_library(vkl::vkqt ALIAS vkqt)
    set_target_properties(vkqt PROPERTIES AUTOMOC ON)
    target_link_libraries(vkqt PUBLIC vkc Qt6::Quick)
    qt_extract_metatypes(vkqt)   # an app's QML type made from vkqt::Item: its registration looks the base up here
    # Ours only: moc's output doesn't follow these warnings
    set_source_files_properties(${VKL_VKQT_SOURCES} PROPERTIES COMPILE_OPTIONS "${VKL_WARNINGS}")
endif()

# ── install: lib/libvkl.a + every header a consumer's #include reaches ──
include(GNUInstallDirs)
install(TARGETS vkl ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/vkl DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(DEFINED owlstl_SOURCE_DIR)   # fetched here: whoever takes our .a files needs its too
    install(TARGETS owl ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY ${owlstl_SOURCE_DIR}/include/owl DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
if(VKL_VKG)
    install(TARGETS vkg ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/vkg DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(TARGETS pbr-gl ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/pbr DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(DIRECTORY shaders/pbr DESTINATION ${CMAKE_INSTALL_DATADIR}/vkl/shaders)   # for an app's own Slang to import
endif()
if(VKL_GLESK)
    install(TARGETS glesk ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})   # its vkl/*.hpp come with include/vkl above
    install(DIRECTORY include/glesk DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
if(VKL_VKC)
    install(TARGETS vkc pbr-vulkan ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/vkc include/vkshd include/vkpipe DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
if(VKL_VKQT)
    install(TARGETS vkqt ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/vkqt DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
install(DIRECTORY ${vulkan_headers_SOURCE_DIR}/include/vulkan ${vulkan_headers_SOURCE_DIR}/include/vk_video
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES ${volk_SOURCE_DIR}/volk.h ${vma_SOURCE_DIR}/include/vk_mem_alloc.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

if(VKL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
