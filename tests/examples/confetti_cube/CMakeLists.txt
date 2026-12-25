# OwlView's OpenGL ES demo drawn by the vkl (the user, 2026-12-25: "E faz no Vulkan também"): a stone cube
# the pointer turns, under falling confetti, in the light of the user's HDRIs. cubeworld and environment are
# the app's own files; the stone is qml_cube's.
find_package(Qt6 6.7 REQUIRED COMPONENTS Quick)
qt_policy(SET QTP0001 NEW)

set(confetti_sources main.cpp confetti_cube.cpp ../qml_cube/pictures.cpp)
qt_add_executable(vkl_example_confetti_cube ${confetti_sources} confetti_cube.hpp
    cubeworld.cpp cubeworld.h environment.cpp environment.h ../qml_cube/pictures.hpp)
set_target_properties(vkl_example_confetti_cube PROPERTIES AUTOMOC ON)
qt_add_qml_module(vkl_example_confetti_cube URI VklConfetti QML_FILES Main.qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/VklConfetti)
qt_add_resources(vkl_example_confetti_cube confetti_places PREFIX /confetti
    FILES textures/simons_town_rocks.hdr textures/golden_bay.hdr)
# Where pictures.cpp looks for the stone
qt_add_resources(vkl_example_confetti_cube confetti_stone PREFIX /qt/qml/VklCube BASE ../qml_cube
    FILES ../qml_cube/textures/dark_rock_02_diff_1k.jpg ../qml_cube/textures/dark_rock_02_nor_gl_1k.jpg
          ../qml_cube/textures/dark_rock_02_arm_1k.jpg)
target_include_directories(vkl_example_confetti_cube PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(vkl_example_confetti_cube PRIVATE
    VKL_CONFETTI_SOURCES="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    VKL_CONFETTI_SPV="${CMAKE_CURRENT_BINARY_DIR}/spv")
target_link_libraries(vkl_example_confetti_cube PRIVATE vkl::vkqt)
set_source_files_properties(${confetti_sources} cubeworld.cpp environment.cpp PROPERTIES COMPILE_OPTIONS "${VKL_WARNINGS}")

add_test(NAME confetti_cube COMMAND vkl_example_confetti_cube --check)
set_tests_properties(confetti_cube PROPERTIES TIMEOUT 60 LABELS window)
