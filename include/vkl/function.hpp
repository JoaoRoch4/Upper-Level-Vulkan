#pragma once
#include <functional>

namespace vkl
{
    /**
     * Move-only callable: std::move_only_function where the standard library has it.
     * libc++ (Termux, macOS) doesn't yet; there std::function is used, which only
     * needs the captures to be copyable (ref_ptr is). The feature-test macro is
     * the only option here: an alias to a name that doesn't exist can't compile.
     */
#if defined(__cpp_lib_move_only_function)
    template <typename Signature>
    using unique_function = std::move_only_function<Signature>;
#else
    template <typename Signature>
    using unique_function = std::function<Signature>;
#endif
}
