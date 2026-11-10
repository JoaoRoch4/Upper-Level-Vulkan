#pragma once

namespace vkl::build
{
    /**
     * Build flavor as a compile-time constant (APP_LOGGING comes from CMake:
     * Debug and RelWithDebInfo). Unlike #ifdef, 'if constexpr (build::debug)'
     * still type-checks the debug branch in Release, then discards it:
     * debug code can't silently rot in the configuration you don't test.
     */
#ifdef APP_LOGGING
    inline constexpr bool debug = true;
#else
    inline constexpr bool debug = false;
#endif

    /** Tracy zones are recorded (VKL_PROFILE from CMake: the vcpkg feature "profile"). */
#ifdef VKL_PROFILE
    inline constexpr bool profile = true;
#else
    inline constexpr bool profile = false;
#endif
}
