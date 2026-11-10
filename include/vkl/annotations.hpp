#pragma once

// Attributes only clang understands, as macros: an attribute GCC doesn't know
// is a -Wattributes warning, and these must vanish there. Macros vkl keeps on
// purpose are these (the attribute has to sit in the declaration itself, where
// no template or constexpr can reach), APP_LOG and VKL_TRY (diagnosis.hpp: it
// writes a 'return' in the caller's body).

#if defined(__clang__)
    #define VKL_TSA(x) __attribute__((x))
    /** Marks a struct for tools/vkl_meta.py: its fields land in vkl/meta_generated.hpp. */
    #define VKL_REFLECT [[clang::annotate("vkl::reflect")]]
#else
    #define VKL_TSA(x)
    #define VKL_REFLECT
#endif

// ── clang thread safety analysis (-Wthread-safety) ──
// A member marked VKL_GUARDED_BY(m) read or written without holding m is a
// compile error. With trailing return types the attribute goes in front
// (after it would bind to the return type): VKL_REQUIRES(m) auto f() -> T; https://clang.llvm.org/docs/ThreadSafetyAnalysis.html
#define VKL_CAPABILITY(name)   VKL_TSA(capability(name))
#define VKL_SCOPED_CAPABILITY  VKL_TSA(scoped_lockable)
#define VKL_GUARDED_BY(m)      VKL_TSA(guarded_by(m))
#define VKL_REQUIRES(...)      VKL_TSA(requires_capability(__VA_ARGS__))
#define VKL_ACQUIRE(...)       VKL_TSA(acquire_capability(__VA_ARGS__))
#define VKL_RELEASE(...)       VKL_TSA(release_capability(__VA_ARGS__))
#define VKL_EXCLUDES(...)      VKL_TSA(locks_excluded(__VA_ARGS__))
#define VKL_RETURN_CAPABILITY(m) VKL_TSA(lock_returned(m))
#define VKL_NO_TSA             VKL_TSA(no_thread_safety_analysis)   // every use says why
