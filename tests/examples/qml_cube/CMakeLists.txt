# A Qt Quick window with a rock cube, a lamp and its shadow, twice: drawn by vkg in Qt's own GLES context
# (the user, 2026-12-23: "janela em QML mostrando um cubo girando pelo GLEs"), and by the vkl through vkqt
# ("só que no vulcão agora"). The same Main.qml, shaders, pictures and arithmetic: each program has its
# own Cube item.
find_package(Qt6 6.7 REQUIRED COMPONENTS Quick)
qt_policy(SET QTP0001 NEW)   # the module lives in :/qt/qml, where loadFromModule() looks

set(cube_shared judge.cpp judge.hpp pictures.cpp pictures.hpp scene.cpp scene.hpp show.hpp)
set(cube_textures textures/dark_rock_02_diff_1k.jpg textures/dark_rock_02_nor_gl_1k.jpg textures/dark_rock_02_arm_1k.jpg)

function(vkl_cube_program name folder)
    qt_add_executable(${name} ${cube_shared} ${ARGN})
    set_target_properties(${name} PROPERTIES AUTOMOC ON)
    # Both are the module VklCube, so each needs a folder of its own
    qt_add_qml_module(${name} URI VklCube QML_FILES Main.qml RESOURCES ${cube_textures}
        OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${folder}/VklCube)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})   # the generated type registration includes the item's header
    target_compile_definitions(${name} PRIVATE VKL_CUBE_SOURCES="${CMAKE_CURRENT_SOURCE_DIR}/shaders")
endfunction()

vkl_cube_program(vkl_example_qml_cube gles main.cpp gles_cube.hpp gles_cube.cpp shaders.hpp shaders.cpp)
target_link_libraries(vkl_example_qml_cube PRIVATE Qt6::Quick vkl::vkc vkl::vkg ${VKL_GLES_LIBRARY})
target_compile_definitions(vkl_example_qml_cube PRIVATE VKL_CUBE_GLES="${CMAKE_CURRENT_BINARY_DIR}/gles")

vkl_cube_program(vkl_example_qml_cube_vulkan vulkan main_vulkan.cpp vulkan_cube.hpp vulkan_cube.cpp)
target_link_libraries(vkl_example_qml_cube_vulkan PRIVATE vkl::vkqt)
target_compile_definitions(vkl_example_qml_cube_vulkan PRIVATE VKL_CUBE_SPV="${CMAKE_CURRENT_BINARY_DIR}/spv")

# Ours only: Qt's generated sources (moc, the QML cache) don't follow these warnings
set_source_files_properties(main.cpp main_vulkan.cpp gles_cube.cpp vulkan_cube.cpp shaders.cpp judge.cpp pictures.cpp scene.cpp
    PROPERTIES COMPILE_OPTIONS "${VKL_WARNINGS}")

add_test(NAME qml_cube COMMAND vkl_example_qml_cube --check)
add_test(NAME qml_cube_vulkan COMMAND vkl_example_qml_cube_vulkan --check)
add_test(NAME vulkan_window COMMAND vkl_example_qml_cube_vulkan --window --check)
set_tests_properties(qml_cube qml_cube_vulkan vulkan_window PROPERTIES TIMEOUT 60 LABELS window)
