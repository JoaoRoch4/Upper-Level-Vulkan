#pragma once
#include <owl/attributes.h>

// An attribute only clang understands, as a macro: one GCC doesn't know is a
// -Wattributes warning, and this must vanish there. The thread safety ones
// (OWL_GUARDED_BY, OWL_REQUIRES...) and OWL_LIFETIMEBOUND are the stl's
// (owl/async/threadsafety.h, owl/attributes.h).
//
// OWL_LIFETIMEBOUND goes where a function returns a reference into its object
// or its argument, so that clang warns about one kept after that is gone. Not
// where it points into something a ref_ptr holds: that may live on through
// another reference.

#if defined(__clang__)
    /** Marks a struct for tools/vkl_meta.py: its fields land in vkl/meta_generated.hpp. */
    #define VKL_REFLECT [[clang::annotate("vkl::reflect")]]
#else
    #define VKL_REFLECT
#endif
