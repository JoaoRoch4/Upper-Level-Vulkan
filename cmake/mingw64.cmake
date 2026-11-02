# Cross-compile vkl for Windows from Linux with MinGW-w64 (posix threads: std::jthread needs them).
#   python build.py --mingw [--test]      (or by hand:)
#   cmake -S . -B build/mingw-debug -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw64.cmake -DVKL_BUILD_BENCH=OFF
# ctest runs the .exe files through wine; winevulkan forwards to the host's
# Vulkan driver, but only through wine's display driver, so it needs an X
# display (build.py wraps ctest in xvfb-run when there is none).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER   x86_64-w64-mingw32-gcc-posix)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++-posix)
set(CMAKE_RC_COMPILER  x86_64-w64-mingw32-windres)
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
# One .exe without the MinGW runtime DLLs next to it
# --allow-multiple-definition: GCC 13 bug 110572 (fixed in 14). In C++23,
# std::type_info::operator== is inline in the header and also in libstdc++.a;
# both definitions are the same code, so the linker may keep either.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -Wl,--allow-multiple-definition")

# ctest (and add_test) prefix every test command with this
find_program(VKL_WINE NAMES wine wine64)
if(VKL_WINE)
    set(CMAKE_CROSSCOMPILING_EMULATOR "${VKL_WINE}")
endif()
