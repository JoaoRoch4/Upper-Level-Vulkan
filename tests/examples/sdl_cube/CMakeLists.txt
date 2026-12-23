# The rock cube in a Wayland window made by SDL3 alone (owl::sdl), twice: drawn in GLES by the vkg and in Vulkan by the vkl.
# The shaders and the stone are the ones of qml_cube.
set(cube_assets ${CMAKE_CURRENT_SOURCE_DIR}/../qml_cube)

function(vkl_sdl_cube name test)
    add_executable(${name} ${ARGN} scene.cpp stone.cpp judge.cpp)
    target_compile_options(${name} PRIVATE ${VKL_WARNINGS})
    target_link_libraries(${name} PRIVATE owl::sdl vkl::vkc)
    target_compile_definitions(${name} PRIVATE
        VKL_CUBE_SOURCES="${cube_assets}/shaders"
        VKL_CUBE_TEXTURES="${cube_assets}/textures"
        VKL_CUBE_GLES="${CMAKE_CURRENT_BINARY_DIR}/gles"
        VKL_CUBE_SPV="${CMAKE_CURRENT_BINARY_DIR}/spv")
    add_test(NAME ${test} COMMAND ${name} --check)
    set_tests_properties(${test} PROPERTIES TIMEOUT 60 LABELS display)
endfunction()

vkl_sdl_cube(vkl_example_sdl_cube sdl_cube gles_main.cpp ${cube_assets}/shaders.cpp)
target_link_libraries(vkl_example_sdl_cube PRIVATE vkl::vkg ${VKL_GLES_LIBRARY})

vkl_sdl_cube(vkl_example_sdl_cube_vulkan sdl_cube_vulkan vulkan_main.cpp)
