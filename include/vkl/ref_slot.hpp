#pragma once
#include <owl/async/mutex.h>
#include "ref_ptr.hpp"
#include <mutex>
#include <utility>

namespace vkl
{
    /**
     * A ref_ptr that many threads may read and replace at once: the owner of
     * a global object that can be moved to a new one at runtime.
     *
     *     auto w = slot.get();             // strong copy: lives while you use it, even if replaced meanwhile
     *     auto old = slot.exchange(next);  // install 'next', receive the old owner (pass it on, or drop it)
     *     auto mine = slot.take();         // move ownership out, slot left empty
     *
     * A plain ref_ptr global can't do this: a reader copying it while another
     * thread assigns is a data race on the pointer. Here the pointer is only
     * touched under the mutex, and old objects are released OUTSIDE it: their
     * destructor may be slow (GpuThread joins) or touch the slot again.
     */
    template <Intrusive T>
    class RefSlot
    {
    public:
        RefSlot() noexcept = default;
        explicit RefSlot(ref_ptr<T> initial) noexcept : ptr_{ std::move(initial) } {}

        RefSlot(const RefSlot&) = delete;   // a slot is a place, not a value
        auto operator=(const RefSlot&) -> RefSlot& = delete;

        [[nodiscard]] auto get() const -> ref_ptr<T>
        {
            const owl::async::lock lock{ mutex_ };
            return ptr_;   // add_ref under the lock: the object can't die between read and increment
        }

        [[nodiscard]] auto exchange(ref_ptr<T> next) -> ref_ptr<T>
        {
            const owl::async::lock lock{ mutex_ };
            std::swap(ptr_, next);
            return next;   // the previous owner, handed back to the caller
        }

        [[nodiscard]] auto take() -> ref_ptr<T> { return exchange(nullptr); }

        /** Replace and drop the old one (released after the lock, in this call). */
        void reset(ref_ptr<T> next = nullptr) { static_cast<void>(exchange(std::move(next))); }

        explicit operator bool() const
        {
            const owl::async::lock lock{ mutex_ };
            return static_cast<bool>(ptr_);
        }

    private:
        mutable owl::async::mutex<std::jthread> mutex_;
        ref_ptr<T>    ptr_ OWL_GUARDED_BY(mutex_);
    };
}
