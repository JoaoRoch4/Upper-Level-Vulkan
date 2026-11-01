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
}
