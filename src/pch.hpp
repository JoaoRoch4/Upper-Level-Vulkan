#pragma once
// Precompiled header for libvkl (private: consumers never see it).
// Only heavy, stable headers: parsed once per build instead of once per
// source. vkl's own headers stay out, since they change often and every
// edit to one would invalidate the PCH and rebuild everything anyway.

#include <vkl/vk_config.hpp>   // volk + Vulkan-Hpp (~300k lines) with our config macros
#include <owl/async/thread.h>   // with the registry and <thread>: every vkl lock is here
#include <vk_mem_alloc.h>      // declarations only: the implementation lives in vma_impl.cpp

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#if __has_include(<print>)
    #include <print>
#endif
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
