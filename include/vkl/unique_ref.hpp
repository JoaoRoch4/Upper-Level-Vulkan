#pragma once
#include "build.hpp"
#include "log.hpp"
#include "ref_ptr.hpp"
#include <cstddef>
#include <utility>

namespace vkl
{
    /**
     * Sole owner of a ref-counted vkl object: what std::unique_ptr is to new/delete.
     *
     * The object keeps its intrusive counter (the rest of vkl speaks ref_ptr),
     * but this owner holds the only reference and can't be copied, so:
     *  - no atomic increments while it is passed around (moves only);
     *  - the object dies exactly when this owner does, at the end of its scope
     *    (a GpuBuffer retires its memory, a GpuThread stops and joins);
     *  - giving it to shared ownership is explicit: std::move(u).share().
     *
     * Observers that hold no reference (the GpuThread registry, the validation
     * names) keep seeing it; they never own it.
     *
     * Unconstrained on purpose, like ref_ptr: a class names unique_ref<Itself>
     * in its own body, where it is still incomplete, and a concept checked
     * there fails (and the failure is cached). The check sits in reset().
     */
    template <typename T>
    class unique_ref
    {
    public:
        unique_ref() noexcept : ptr_{ nullptr } {}
        unique_ref(std::nullptr_t) noexcept : ptr_{ nullptr } {}
        ~unique_ref() { reset(); }

        unique_ref(unique_ref&& other) noexcept : ptr_{ std::exchange(other.ptr_, nullptr) } {}
        auto operator=(unique_ref&& other) noexcept -> unique_ref&
        {
            if (this != &other) reset(std::exchange(other.ptr_, nullptr));
            return *this;
        }
        unique_ref(const unique_ref&) = delete;               // one owner: copying would make two
        auto operator=(const unique_ref&) -> unique_ref& = delete;

        /**
         * Takes over 'only', which must be the one and only reference (what a
         * factory just returned). vkl's create_*_unique() functions call this;
         * debug builds check the promise when the owner lets go.
         */
        [[nodiscard]] static auto adopt(ref_ptr<T>&& only) noexcept -> unique_ref
        {
            unique_ref owner;
            owner.ptr_ = only.detach();   // the counter stays at 1: this owner is that 1
            return owner;
        }

        /** Destroys the object now (or takes 'next' over), like unique_ptr::reset. */
        void reset(T* next = nullptr) noexcept
        {
            static_assert(Intrusive<T>, "unique_ref needs a RefCounted type");   // complete by now
            T* old = std::exchange(ptr_, next);
            if (old == nullptr) return;
            if constexpr (build::debug)
            {
                // Someone took a ref_ptr (get_strong) behind our back: the object
                // won't die here, which is exactly what a unique owner promises
                if (old->ref_count() != 1)
                    APP_LOG("[unique_ref] still shared ({} refs) when its unique owner let go", old->ref_count());
            }
            old->release();
        }

        /** Hands the object to shared ownership: the explicit way out of "unique". */
        [[nodiscard]] auto share() && noexcept -> ref_ptr<T>
        {
            ref_ptr<T> shared;
            shared.attach(std::exchange(ptr_, nullptr));   // same reference, new owner: no count change
            return shared;
        }

        [[nodiscard]] auto get() const noexcept -> T* { return ptr_; }
        auto operator->() const noexcept -> T* { return ptr_; }
        auto operator*() const noexcept -> T& { return *ptr_; }
        explicit operator bool() const noexcept { return ptr_ != nullptr; }

    private:
        T* ptr_;
    };

    /**
     * GPU memory objects opt in with 'using vram_tag = void;' (GpuBuffer,
     * GpuImage, GpuTexture): a vram_unique_ptr of anything else won't compile.
     */
    template <typename T>
    concept VramObject = Intrusive<T> && requires { typename T::vram_tag; };

    /** Sole owner of GPU memory: retires it (safely, through the deletion queue) when it goes. */
    template <VramObject T>
    using vram_unique_ptr = unique_ref<T>;
}
