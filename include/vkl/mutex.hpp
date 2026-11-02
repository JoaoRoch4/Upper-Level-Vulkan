#pragma once
#include "annotations.hpp"
#include <mutex>

namespace vkl
{
    /**
     * std::mutex the thread safety analysis can see. libstdc++'s std::mutex
     * carries no capability attributes, so locking it proves nothing to clang;
     * this wrapper adds them and nothing else (same size, same calls).
     * Also BasicLockable: condition_variable_any accepts it.
     */
    class VKL_CAPABILITY("mutex") Mutex
    {
    public:
        Mutex() noexcept = default;
        Mutex(const Mutex&) = delete;
        auto operator=(const Mutex&) -> Mutex& = delete;

        void lock() VKL_ACQUIRE() { mutex_.lock(); }
        void unlock() VKL_RELEASE() { mutex_.unlock(); }

    private:
        std::mutex mutex_;
    };

    /** std::lock_guard for Mutex: holds it for one scope. */
    class VKL_SCOPED_CAPABILITY Lock
    {
    public:
        explicit Lock(Mutex& mutex) VKL_ACQUIRE(mutex) : mutex_{ mutex } { mutex_.lock(); }
        ~Lock() VKL_RELEASE() { mutex_.unlock(); }
        Lock(const Lock&) = delete;
        auto operator=(const Lock&) -> Lock& = delete;

    private:
        Mutex& mutex_;
    };

    /**
     * std::unique_lock for Mutex, for condition variables: the wait unlocks
     * and relocks through lock()/unlock(), which keep the analysis in step.
     */
    class VKL_SCOPED_CAPABILITY UniqueLock
    {
    public:
        explicit UniqueLock(Mutex& mutex) VKL_ACQUIRE(mutex) : mutex_{ mutex }, owns_{ true } { mutex_.lock(); }
        ~UniqueLock() VKL_RELEASE()
        {
            if (owns_) mutex_.unlock();
        }
        UniqueLock(const UniqueLock&) = delete;
        auto operator=(const UniqueLock&) -> UniqueLock& = delete;

        void lock() VKL_ACQUIRE()
        {
            mutex_.lock();
            owns_ = true;
        }
        void unlock() VKL_RELEASE()
        {
            owns_ = false;
            mutex_.unlock();
        }

    private:
        Mutex& mutex_;
        bool   owns_;
    };
}
