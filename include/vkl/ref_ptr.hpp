#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace vkl
{
    template <typename T>
    concept Intrusive = requires(const T& t) { t.add_ref(); t.release(); };

    /**
     * Intrusive smart pointer modeled after winrt::com_ptr.
     * The count lives inside the object, so a raw T* can always be re-wrapped safely.
     */
    template <typename T>
    class ref_ptr
    {
    public:
        ref_ptr() noexcept : ptr_{ nullptr } {}
        ref_ptr(std::nullptr_t) noexcept : ptr_{ nullptr } {}
        ref_ptr(const ref_ptr& other) noexcept : ptr_{ other.ptr_ }
        {
            if (ptr_ != nullptr) ptr_->add_ref();
        }
        ref_ptr(ref_ptr&& other) noexcept : ptr_{ std::exchange(other.ptr_, nullptr) } {}

        ~ref_ptr()
        {
            static_assert(Intrusive<T>, "T needs add_ref() and release()");   // checked here: T is complete by now
            release_ref();
        }

        auto operator=(ref_ptr other) noexcept -> ref_ptr&   // by value: one overload serves copy and move
        {
            std::swap(ptr_, other.ptr_);                      // old pointer leaves inside 'other' and is released there
            return *this;
        }
        auto operator=(std::nullptr_t) noexcept -> ref_ptr& { release_ref(); return *this; }

        [[nodiscard]] auto get() const noexcept -> T* { return ptr_; }
        auto operator->() const noexcept -> T* { return ptr_; }
        auto operator*() const noexcept -> T& { return *ptr_; }
        explicit operator bool() const noexcept { return ptr_ != nullptr; }
        friend auto operator==(const ref_ptr&, const ref_ptr&) -> bool = default;

        // ── winrt::com_ptr API ──
        void attach(T* raw) noexcept { release_ref(); ptr_ = raw; }                         // adopts, no add_ref
        [[nodiscard]] auto detach() noexcept -> T* { return std::exchange(ptr_, nullptr); } // hands the reference out
        void copy_from(T* raw) noexcept
        {
            if (raw != nullptr) raw->add_ref();   // add first: safe even when raw == ptr_
            release_ref();
            ptr_ = raw;
        }
        [[nodiscard]] auto put() noexcept -> T** { release_ref(); return &ptr_; }          // out-param for C-style APIs

    private:
        void release_ref() noexcept
        {
            if (ptr_ != nullptr) std::exchange(ptr_, nullptr)->release();
        }

        T* ptr_;
    };

    /**
     * CRTP base holding the reference count (the winrt::implements role).
     * Starts at 1: the creator owns the first reference, which make_ref adopts.
     */
    template <typename Derived>
    class RefCounted
    {
    public:
        RefCounted(const RefCounted&) = delete;
        auto operator=(const RefCounted&) -> RefCounted& = delete;

        void add_ref() const noexcept { refs_.fetch_add(1, std::memory_order_relaxed); }  // no data read on increment

        void release() const noexcept
        {
            // acq_rel: whoever hits zero must see every write made by the other owners
            if (refs_.fetch_sub(1, std::memory_order_acq_rel) != 1) return;
            const auto* self = static_cast<const Derived*>(this);
            // A type that can't always die on the releasing thread (GpuThread: the last
            // reference may drop on its own worker) supplies 'static void destroy(const T*)'
            if constexpr (requires { Derived::destroy(self); }) Derived::destroy(self);
            else std::unique_ptr<const Derived>{ self };   // adopt and destroy, no raw delete
        }

        /** Fresh strong reference to this object (winrt get_strong). */
        [[nodiscard]] auto get_strong() noexcept
        {
            ref_ptr<Derived> self;
            self.copy_from(static_cast<Derived*>(this));
            return self;
        }

        /** Diagnostics only (unique_ref checks it in debug): stale the moment it returns. */
        [[nodiscard]] auto ref_count() const noexcept -> std::uint32_t { return refs_.load(std::memory_order_relaxed); }

    protected:
        RefCounted() noexcept : refs_{ 1 } {}
        ~RefCounted() = default;

    private:
        mutable std::atomic<std::uint32_t> refs_;   // mutable: counting isn't a logical change of the object
    };

    /** make_shared equivalent: builds T and adopts its initial reference. */
    template <typename T, typename... Args>
    [[nodiscard]] auto make_ref(Args&&... args) -> ref_ptr<T>
    {
        ref_ptr<T> result;
        result.attach(std::make_unique<T>(std::forward<Args>(args)...).release());   // count is already 1
        return result;
    }
}
