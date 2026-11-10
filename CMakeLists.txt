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
option(VKL_REFLECT "Readable introspection example with reflect-cpp (from vcpkg)" OFF)
# Optional libraries, each a feature of vcpkg.json (python build.py --features profile,...).
# find_package also finds them installed on the system, without vcpkg (CMAKE_PREFIX_PATH)
option(VKL_PROFILE "Tracy zones: CPU, GPU timelines, frame marks (vkl/profile.hpp)" OFF)
option(VKL_KTX "KTX2 textures in TextureFactory: mips, BC7/ASTC, Basis transcoding (libktx)" OFF)
option(VKL_VIDEO "FFmpeg on vkl's device: vkl/ffmpeg.hpp (libavutil + libavcodec)" OFF)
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
    # clang only: a VKL_GUARDED_BY member touched without its lock is a build error, not a review comment
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:Clang>>:-Wthread-safety -Werror=thread-safety>)

# ── libvkl.a: the API, plus the third-party code it needs, in one archive ──
set(VKL_API_SOURCES
    src/loader.cpp src/debug.cpp src/deletion_queue.cpp src/image_state.cpp src/blit.cpp src/frame.cpp
    src/gpu_factory.cpp src/alloc.cpp src/gpu_global.cpp src/command_pool.cpp src/texture_factory.cpp
    src/swapchain.cpp src/gpu_queue.cpp src/gpu_thread.cpp src/cmd.cpp src/presenter.cpp src/diagnosis.cpp src/os_thread.cpp
    src/os_console.cpp src/os_process.cpp src/crash.cpp src/file.cpp src/profile.cpp)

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
target_link_libraries(vkl PUBLIC ${CMAKE_DL_LIBS} Threads::Threads)   # -ldl: volk dlopens libvulkan.so.1; GpuThread

if(VKL_PROFILE)
    find_package(Tracy CONFIG REQUIRED)   # vcpkg port "tracy": Tracy::TracyClient, with TRACY_ENABLE
    # PUBLIC: profile.hpp includes Tracy, and every consumer must agree on VKL_PROFILE (the types change size)
    target_link_libraries(vkl PUBLIC Tracy::TracyClient)
    target_compile_definitions(vkl PUBLIC VKL_PROFILE)
endif()

if(VKL_KTX)
    find_package(Ktx CONFIG REQUIRED)   # vcpkg port "ktx": KTX::ktx (read, write, Basis transcoder)
    target_sources(vkl PRIVATE src/texture_ktx.cpp)
    # Its macros (ktxTexture_Destroy...) stay in that one file; private: no public header sees libktx
    set_source_files_properties(src/texture_ktx.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
    target_link_libraries(vkl PRIVATE KTX::ktx)
    target_compile_definitions(vkl PRIVATE VKL_KTX)
endif()

if(VKL_VIDEO)
    add_library(vkl_ffmpeg INTERFACE)
    # vcpkg's FFmpeg comes with a find module: FFMPEG_INCLUDE_DIRS, FFMPEG_LIBRARIES (static dependencies included)
    find_package(FFMPEG QUIET)
    if(FFMPEG_FOUND)
        target_include_directories(vkl_ffmpeg SYSTEM INTERFACE ${FFMPEG_INCLUDE_DIRS})
        target_link_directories(vkl_ffmpeg INTERFACE ${FFMPEG_LIBRARY_DIRS})
        target_link_libraries(vkl_ffmpeg INTERFACE ${FFMPEG_LIBRARIES})
    else()   # the system's FFmpeg (distro packages, or a prefix in CMAKE_PREFIX_PATH), through pkg-config
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(VKL_AV REQUIRED libavcodec libavutil)
        target_include_directories(vkl_ffmpeg SYSTEM INTERFACE ${VKL_AV_INCLUDE_DIRS})
        # A static FFmpeg (no libavutil.so beside it) also needs its private dependencies: pkg-config --static
        find_library(VKL_AVUTIL_SHARED NAMES libavutil.so PATHS ${VKL_AV_LIBRARY_DIRS} NO_DEFAULT_PATH)
        if(VKL_AVUTIL_SHARED)
            target_link_libraries(vkl_ffmpeg INTERFACE ${VKL_AV_LINK_LIBRARIES})
        else()
            target_link_libraries(vkl_ffmpeg INTERFACE ${VKL_AV_STATIC_LDFLAGS})
        endif()
    endif()
    target_sources(vkl PRIVATE src/ffmpeg.cpp)
    set_source_files_properties(src/ffmpeg.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)   # FFmpeg's C headers stay in that file
    target_link_libraries(vkl PUBLIC vkl_ffmpeg)   # PUBLIC: libvkl.a is static, the final link resolves FFmpeg
endif()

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
if(VKL_VKG)
    add_library(vkg STATIC src/vkg/gl.cpp src/vkg/objects.cpp src/vkg/program.cpp src/vkg/bound.cpp)
    add_library(vkl::vkg ALIAS vkg)
    target_include_directories(vkg PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
    target_include_directories(vkg SYSTEM PUBLIC ${VKL_GLES3_INCLUDE})
    target_compile_features(vkg PUBLIC cxx_std_23)
    target_compile_options(vkg PRIVATE ${VKL_WARNINGS})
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

# ── install: lib/libvkl.a + every header a consumer's #include reaches ──
include(GNUInstallDirs)
install(TARGETS vkl ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/vkl DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(VKL_VKG)
    install(TARGETS vkg ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/vkg DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
if(VKL_VKC)
    install(TARGETS vkc ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/vkc include/vkshd include/vkpipe DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
install(DIRECTORY ${vulkan_headers_SOURCE_DIR}/include/vulkan ${vulkan_headers_SOURCE_DIR}/include/vk_video
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES ${volk_SOURCE_DIR}/volk.h ${vma_SOURCE_DIR}/include/vk_mem_alloc.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

if(VKL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
