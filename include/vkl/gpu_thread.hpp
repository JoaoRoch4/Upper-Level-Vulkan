#pragma once
#include "annotations.hpp"
#include "cmd.hpp"
#include "function.hpp"
#include "gpu_factory.hpp"
#include <owl/async/mutex.h>
#include "ref_ptr.hpp"
#include <owl/async/thread.h>
#include <atomic>
#include <chrono>
#include <compare>
#include <concepts>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace vke
{
    /** What a GpuThread is doing; read by the stats panel. */
    enum class GpuThreadState : std::uint8_t
    {
        Starting,
        Idle,         ///< Nothing queued, nothing on the GPU
        Busy,         ///< Recording or waiting for the GPU
        Hung,         ///< A submission has been on the GPU longer than gpu_timeout
        Stopped,
        DeviceLost,   ///< Unrecoverable: every job fails from here on
    };

    enum class JobError : std::uint8_t
    {
        Stopped,      ///< Queued when the thread stopped; never recorded
        Record,       ///< The record function threw
        Submit,       ///< vkQueueSubmit2 failed
        DeviceLost,
        Timeout,      ///< wait() gave up before the GPU got there
    };

    constexpr auto to_string(GpuThreadState s) noexcept -> std::string_view
    {
        switch (s)
        {
            case GpuThreadState::Starting:   return "starting";
            case GpuThreadState::Idle:       return "idle";
            case GpuThreadState::Busy:       return "busy";
            case GpuThreadState::Hung:       return "hung";
            case GpuThreadState::Stopped:    return "stopped";
            case GpuThreadState::DeviceLost: return "device lost";
        }
        std::unreachable();
    }

    constexpr auto to_string(JobError e) noexcept -> std::string_view
    {
        switch (e)
        {
            case JobError::Stopped:    return "thread stopped before the job ran";
            case JobError::Record:     return "record function threw";
            case JobError::Submit:     return "queue submit failed";
            case JobError::DeviceLost: return "device lost";
            case JobError::Timeout:    return "timed out waiting for the GPU";
        }
        std::unreachable();
    }
}

namespace vkl
{
    /**
     * A job's place on the thread's timeline semaphore.
     * The GPU signals this value when the job's commands finish, so any
     * thread can wait for it, and another submission can wait for it on
     * the GPU (timeline() + value, no CPU round trip).
     */
    struct VKL_REFLECT Ticket
    {
        std::uint64_t value;   ///< Timeline value the GPU signals when the job is done
        auto operator<=>(const Ticket&) const = default;
    };

    /** How to build a GpuThread; every field has a usable default. */
    struct VKL_REFLECT GpuThreadDesc
    {
        std::string_view name = "gpu";                ///< The stl's registry has it as it is; a debugger shows "gpu-owl" (15 chars on Linux)
        std::uint32_t    in_flight = 2;               ///< Jobs on the GPU while the next one is recorded
        std::chrono::milliseconds gpu_timeout{ 2000 };   ///< Longer on the GPU than this = reported as hung, here and by an owl::async::Watchdog
    };

    /** Value copy of a thread's counters, safe to read from any thread. */
    struct VKL_REFLECT GpuThreadInfo
    {
        std::string          name;          ///< OS thread name, "-owl" at its end (15 chars at most on Linux)
        int                  tid;           ///< Kernel thread id, as top -H and debuggers show it
        vke::GpuThreadState  state;         ///< What the worker is doing right now
        std::uint64_t        submitted;     ///< Jobs handed to the GPU
        std::uint64_t        completed;     ///< Jobs the GPU finished (done callback ran)
        std::uint64_t        failed;        ///< Jobs whose done callback got an error
        std::uint64_t        hangs;         ///< Submissions that crossed gpu_timeout
        std::size_t          queued;        ///< Waiting for a free command buffer
        std::uint32_t        in_flight;     ///< On the GPU right now
        std::chrono::microseconds last_gpu; ///< Submit -> seen complete, last job
        std::chrono::microseconds max_gpu;  ///< Longest submit -> complete so far
        bool                 has_body;      ///< A loop body is assigned (assign())
    };

    /**
     * A worker thread that owns its own command pool and records + submits
     * GPU jobs in order.
     *
     * Why a thread owns the pool: a VkCommandPool (and every buffer from it)
     * must be used by one thread at a time. One pool per thread needs no lock;
     * only the queue is shared, through GpuQueue.
     *
     * Jobs run in order and each one sees the previous one's writes (the
 * submit waits on the previous ticket), as statements of a CPU thread would.
 *
 * Each submit() gets a Ticket (a timeline value) right away. The worker
     * records the job into a free command buffer, submits it signaling that
     * value, and calls the job's done callback once the GPU has reached it.
     * Resources the job used can be released in that callback: the GPU is
     * finished with them.
     *
     * Unlike a CPU worker, a hung GPU can't be fixed by restarting the thread:
     * the queue holds the work, and a real hang ends in VK_ERROR_DEVICE_LOST
     * for the whole device. So a slow submission is reported (state Hung, hangs
     * counter) and a lost device fails every pending job; the thread never respawns.
     *
     * It is an owl::async::thread: owl::async::threads() lists it with the job it
     * is at, and an owl::async::Watchdog names it when a job, a done or the body
     * takes too long. With nothing to do it sleeps until a submit() or assign().
     */
    class GpuThread;

    /** What assign() accepts: a lambda or function pointer, taking the thread or nothing. */
    template <typename F>
    concept TakesThread = std::invocable<F&, GpuThread&>;
    template <typename F>
    concept TakesNothing = std::invocable<F&> && !TakesThread<F>;

    class GpuThread final : public RefCounted<GpuThread>
    {
    public:
        using Record = unique_function<void(Cmd)>;   // a lambda taking vk::CommandBuffer still fits: Cmd is one
        using Done   = unique_function<void(std::expected<void, vke::JobError>)>;
        using Body   = unique_function<void(GpuThread&)>;

        class Key { Key() = default; friend class GpuThread; };

        GpuThread(Key, ref_ptr<GpuContext> ctx, GpuThreadDesc desc, vk::UniqueCommandPool pool,
                  std::vector<vk::UniqueCommandBuffer> cmds, vk::UniqueSemaphore timeline);
        ~GpuThread();

        GpuThread(const GpuThread&) = delete;               // the worker holds 'this'
        auto operator=(const GpuThread&) -> GpuThread& = delete;

        [[nodiscard]] static auto create(ref_ptr<GpuContext> ctx, GpuThreadDesc desc)
            -> std::expected<ref_ptr<GpuThread>, vk::Result>;

        /** Same, with the name as its own argument: GpuThread::create(ctx, "decoder") -> thread "decoder-owl". */
        [[nodiscard]] static auto create(ref_ptr<GpuContext> ctx, std::string_view name, GpuThreadDesc desc = {})
            -> std::expected<ref_ptr<GpuThread>, vk::Result>
        {
            desc.name = name;
            return create(std::move(ctx), desc);
        }

        /**
         * The jthread way: one owner, and the thread stops and joins when that
         * owner leaves its scope. gpu_threads() and owl::async::threads()
         * still list it: both observe, and neither keeps it alive.
         */
        [[nodiscard]] static auto create_unique(ref_ptr<GpuContext> ctx, GpuThreadDesc desc)
            -> std::expected<unique_ref<GpuThread>, vk::Result>;

        [[nodiscard]] static auto create_unique(ref_ptr<GpuContext> ctx, std::string_view name, GpuThreadDesc desc = {})
            -> std::expected<unique_ref<GpuThread>, vk::Result>
        {
            desc.name = name;
            return create_unique(std::move(ctx), desc);
        }

        /**
         * Gives the thread a new block of code to run on every pass of its loop,
         * at most once per 'period', and drops the old one. The swap happens on
         * the worker between two passes: the old body is never cut in the middle,
         * and it is destroyed on the worker (its captures die there).
         * Accepts a lambda or a plain function, with a GpuThread& parameter or none:
         *
         *     worker->assign([](vkl::GpuThread& self) { self.submit(...); });
         *     worker->assign(&poll_decoder);              // void poll_decoder()
         */
        template <TakesThread F>
        void assign(F body, std::chrono::milliseconds period = std::chrono::milliseconds{ 16 })
        {
            set_body(Body{ std::move(body) }, period);
        }
        template <TakesNothing F>
        void assign(F body, std::chrono::milliseconds period = std::chrono::milliseconds{ 16 })
        {
            set_body(Body{ [fn = std::move(body)](GpuThread&) mutable { fn(); } }, period);
        }
        void clear_body() { set_body(Body{}, std::chrono::milliseconds{ 0 }); }

        /**
         * ref_ptr hook: the last reference may drop on the worker itself (a done
         * callback or the body held it). A thread can't join itself, so then the
         * reaper, an owl::async::Worker, does the join + destruction once the worker returns.
         */
        static void destroy(const GpuThread* self) noexcept;

        /** Queues a job; thread-safe. The buffer is already begun: record commands only. */
        [[nodiscard]] auto submit(Record record, Done done = {}) -> std::expected<Ticket, vke::JobError>;

        /** Blocks the caller until the GPU has finished 'ticket' (any thread). */
        [[nodiscard]] auto wait(Ticket ticket, std::chrono::nanoseconds timeout) const
            -> std::expected<void, vke::JobError>;

        [[nodiscard]] auto finished(Ticket ticket) const -> bool;
        [[nodiscard]] auto timeline() const noexcept -> vk::Semaphore { return timeline_.get(); }
        [[nodiscard]] auto info() const -> GpuThreadInfo;

    private:
        struct Job
        {
            Ticket ticket;
            Record record;
            Done   done;
        };

        struct InFlight
        {
            Ticket                                ticket;
            Done                                  done;
            std::chrono::steady_clock::time_point since;
            bool                                  reported;   // hang already counted for this one
        };

        struct Slot
        {
            vk::UniqueCommandBuffer cmd;
            std::optional<InFlight> job;    // empty = free
            KeepList                keep;   // what the job's cmd.keep() holds; cleared when its ticket is reached
        };

        void set_body(Body body, std::chrono::milliseconds period);
        void tick();
        void run(const std::stop_token& stop);
        [[nodiscard]] auto next_job(const std::stop_token& stop) -> std::optional<Job>;
        void execute(Job job);
        [[nodiscard]] auto record(Slot& slot, Record& body) -> bool;
        [[nodiscard]] auto in_order(Ticket ticket) -> vk::SubmitInfo2;
        [[nodiscard]] auto signal_only(Ticket ticket) -> vk::Result;
        void collect();
        void check_hang();
        void drain();
        void lose_device();
        void finish(Ticket ticket, Done& done, std::expected<void, vke::JobError> result);
        [[nodiscard]] auto oldest() const -> std::uint64_t;
        void update_state();

        // Declaration order is destruction order reversed: the thread is joined
        // in ~GpuThread before any of these die.
        ref_ptr<GpuContext>       ctx_;        // first: the device outlives every handle below
        std::string               name_;
        std::chrono::milliseconds timeout_;
        vk::UniqueCommandPool     pool_;
        std::vector<Slot>         slots_;      // after pool_: buffers are freed into it first; worker-only
        vk::UniqueSemaphore       timeline_;
        vk::SemaphoreSubmitInfo   wait_info_;     // worker-only scratch for in_order()
        vk::SemaphoreSubmitInfo   signal_info_;

        Body                                  body_;        // worker-only: the running block of code
        std::chrono::milliseconds             period_;
        std::chrono::steady_clock::time_point next_tick_;

        mutable owl::async::mutex<std::jthread> mutex_;
        std::optional<Body>         new_body_   OWL_GUARDED_BY(mutex_);   // set by assign(), taken between passes
        std::chrono::milliseconds   new_period_ OWL_GUARDED_BY(mutex_);
        std::condition_variable_any wake_;     // _any: waits on the mutex itself, and takes the stop_token
        std::deque<Job>             queue_      OWL_GUARDED_BY(mutex_);
        std::uint64_t               next_       OWL_GUARDED_BY(mutex_);   // last ticket handed out
        bool                        accepting_  OWL_GUARDED_BY(mutex_);

        std::atomic<vke::GpuThreadState> state_;
        std::atomic<int>                 tid_;
        std::atomic<std::uint64_t>       submitted_;
        std::atomic<std::uint64_t>       completed_;
        std::atomic<std::uint64_t>       failed_;
        std::atomic<std::uint64_t>       hangs_;
        std::atomic<std::uint32_t>       in_flight_;   // mirror of the busy slots, for info()
        std::atomic<std::int64_t>        last_gpu_us_;
        std::atomic<std::int64_t>        max_gpu_us_;
        std::atomic<bool>                has_body_;
        bool                             lost_;   // worker-only

        owl::async::thread<std::jthread> thread_;   // last: starts once everything above exists
    };

    /** Sole owner of a GpuThread: stop + join at the end of its scope, like std::jthread. */
    using unique_thread_ptr = unique_ref<GpuThread>;

    /**
     * A ticket plus the thread whose timeline it belongs to. Holding the thread
     * keeps it alive: waiting stays valid even if global::worker was replaced.
     */
    struct JobHandle
    {
        ref_ptr<GpuThread> thread;
        Ticket             ticket;

        [[nodiscard]] auto wait(std::chrono::nanoseconds timeout) const -> std::expected<void, vke::JobError>
        {
            return thread->wait(ticket, timeout);
        }
        [[nodiscard]] auto finished() const -> bool { return thread->finished(ticket); }
    };

    /**
     * Every live GpuThread, for a debug panel. Threads register on creation and
     * leave in their destructor, so the list is never stale. All GpuThreads must
     * be destroyed before main returns (they hold the GpuContext anyway).
     */
    [[nodiscard]] auto gpu_threads() -> std::vector<GpuThreadInfo>;
}
