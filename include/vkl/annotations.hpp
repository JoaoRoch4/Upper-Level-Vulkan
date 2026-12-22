#pragma once

// An attribute only clang understands, as a macro: one GCC doesn't know is a
// -Wattributes warning, and this must vanish there. The thread safety ones
// (OWL_GUARDED_BY, OWL_REQUIRES...) are the stl's: see mutex.hpp.

#if defined(__clang__)
    /** Marks a struct for tools/vkl_meta.py: its fields land in vkl/meta_generated.hpp. */
    #define VKL_REFLECT [[clang::annotate("vkl::reflect")]]
#else
    #define VKL_REFLECT
#endif
