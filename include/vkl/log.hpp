#pragma once
#include <print>

// APP_LOGGING comes from CMake, only in Debug and RelWithDebInfo
#ifdef APP_LOGGING
    #define APP_LOG(...) std::println(__VA_ARGS__)
#else
    #define APP_LOG(...) static_cast<void>(0)   // expands to nothing useful, keeps the ';' valid
#endif
