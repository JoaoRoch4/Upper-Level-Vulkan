# A Qt Quick window with a cube drawn by vkg in Qt's own GLES context (the user, 2026-12-23:
# "janela em QML mostrando um cubo girando pelo GLEs"). Qt is found here only: the libraries never see it.
find_package(Qt6 6.5 REQUIRED COMPONENTS Quick)
qt_policy(SET QTP0001 NEW)   # the module lives in :/qt/qml, where loadFromModule() looks

qt_add_executable(vkl_example_qml_cube main.cpp gles_cube.hpp gles_cube.cpp rock.hpp rock.cpp shaders.hpp shaders.cpp)
set_target_properties(vkl_example_qml_cube PROPERTIES AUTOMOC ON)
qt_add_qml_module(vkl_example_qml_cube URI VklCube QML_FILES Main.qml
    RESOURCES textures/dark_rock_02_diff_1k.jpg textures/dark_rock_02_nor_gl_1k.jpg textures/dark_rock_02_arm_1k.jpg)
target_include_directories(vkl_example_qml_cube PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})   # the generated type registration includes gles_cube.hpp
target_link_libraries(vkl_example_qml_cube PRIVATE Qt6::Quick vkl::vkc vkl::vkg ${VKL_GLES_LIBRARY})
# Ours only: Qt's generated sources (moc, the QML cache) don't follow these warnings
set_source_files_properties(main.cpp gles_cube.cpp rock.cpp shaders.cpp PROPERTIES COMPILE_OPTIONS "${VKL_WARNINGS}")
target_compile_definitions(vkl_example_qml_cube PRIVATE
    VKL_CUBE_SOURCES="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    VKL_CUBE_GLES="${CMAKE_CURRENT_BINARY_DIR}/gles")

add_test(NAME qml_cube COMMAND vkl_example_qml_cube --check)
set_tests_properties(qml_cube PROPERTIES TIMEOUT 60 LABELS window)
