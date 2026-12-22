#pragma once
// The whole of OpenGL ES 3.2 and its extensions come with glesk (the user, 2026-12-22: "Mas você não vai
// incluir o GLEs no include?"): inside a job, plain glEnable(...) works, linked by the vkl::glesk target.
// Not EGL: its header brings X11's macros (None, Status, Always), and Context is there so nobody needs it.
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>   // after gl32.h: it needs its types
#include <vkg/vkg.hpp>
#include <vkl/annotations.hpp>
#include <vkl/build.hpp>
#include <vkl/function.hpp>
#include <owl/async/mutex.h>
#include <owl/async/thread.h>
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
#include <type_traits>
#include <utility>
#include <vector>

/**
 * glesk: for OpenGL ES what vkl is for Vulkan, on top of vkg (the user,
 * 2026-12-22: "Da mesma forma que tem glk faça glesk"). vkg has the objects
 * (buffers, textures, shaders, pipelines) but expects somebody's context to be
 * current. glesk brings the context, a thread that owns it, and the driver's
 * messages:
 *
 *   auto gpu = glesk::GpuThread::create({ .name = "astc" });     // thread "astc-owl"
 *   (*gpu)->submit(
 *       [](glesk::Worker&) -> vkg::Result<vkg::Buffer> { ... dispatch ...; return blocks; },
 *       [](glesk::Result<vkg::Buffer> blocks) { ... blocks->read() ... });   // the GPU is done: no wait
 *
 * A job may mix vkg with GL's own functions (glEnable, glDispatchCompute...).
 * No Vulkan and no Qt here: it links libvkg.a, EGL and GLES, nothing else.
 */
namespace glesk
{
    // ───────────── errors ─────────────

    enum class ErrorKind : std::uint8_t
    {
        Display,       ///< No EGL display, or no config that can do GLES 3
        Context,       ///< The driver refused a GLES 3.2 context
        Current,       ///< eglMakeCurrent failed: the context is current on another thread
        Functions,     ///< vkg::init found GL functions missing
        Job,           ///< The work returned a vkg error (its report is in 'output')
        Threw,         ///< The work threw an exception
        GlError,       ///< The work left a GL error behind: some command was ignored
        Stopped,       ///< Queued when the thread stopped; never ran
        Timeout,       ///< The GPU didn't get there in time
        Lost,          ///< The GPU was reset: every object of this context is gone
        WrongThread,   ///< wait() on the worker itself: it would wait for its own next step
    };

    [[nodiscard]] constexpr auto to_string(ErrorKind kind) noexcept -> std::string_view
    {
        switch (kind)
        {
            case ErrorKind::Display:     return "no EGL display";
            case ErrorKind::Context:     return "no GLES 3.2 context";
            case ErrorKind::Current:     return "context not made current";
            case ErrorKind::Functions:   return "GL functions missing";
            case ErrorKind::Job:         return "job failed";
            case ErrorKind::Threw:       return "job threw";
            case ErrorKind::GlError:     return "GL error";
            case ErrorKind::Stopped:     return "thread stopped before the job ran";
            case ErrorKind::Timeout:     return "timed out waiting for the GPU";
            case ErrorKind::Lost:        return "context lost";
            case ErrorKind::WrongThread: return "wrong thread";
        }
        std::unreachable();
    }

    struct Error
    {
        ErrorKind   kind;
        std::string message;
        std::string output{};   ///< vkg's report, or the driver's own words

        [[nodiscard]] auto report() const -> std::string;
    };

    template <typename T>
    using Result = std::expected<T, Error>;

    // ───────────── the driver's messages (KHR_debug, core in GLES 3.2) ─────────────

    enum class Severity : std::uint8_t
    {
        Note,     ///< Chatter: where a buffer was placed, which path a shader took
        Low,
        Medium,
        High,     ///< GL errors, undefined behavior; also what glesk itself has to say
    };

    [[nodiscard]] constexpr auto to_string(Severity severity) noexcept -> std::string_view
    {
        switch (severity)
        {
            case Severity::Note:   return "note";
            case Severity::Low:    return "low";
            case Severity::Medium: return "medium";
            case Severity::High:   return "high";
        }
        std::unreachable();
    }

    /** Views into the driver's strings: valid during the callback only. */
    struct Message
    {
        Severity         severity;
        std::string_view type;      ///< "error", "performance", "undefined behavior"...
        std::uint32_t    id;        ///< The driver's number for this message
        std::string_view text;
        std::string_view thread;    ///< OS name of the thread whose GL call caused it
    };

    using OnMessage = vkl::unique_function<void(const Message&)>;

    // ───────────── the context ─────────────

    struct ContextDesc
    {
        bool      debug = vkl::build::debug;   ///< Ask the driver for messages (Debug builds: on)
        Severity  least = Severity::Low;       ///< Anything below this is dropped
        OnMessage on_message{};                ///< Empty: one line on stderr
    };

    class Context;

    /**
     * The context is current on this thread for as long as this lives; then
     * whatever was current before (Qt's, or nothing) is put back. Stays on the
     * thread that made it.
     */
    class [[nodiscard]] Current
    {
    public:
        ~Current();
        Current(Current&& other) noexcept;
        auto operator=(Current&&) -> Current&      = delete;
        Current(const Current&)                    = delete;
        auto operator=(const Current&) -> Current& = delete;

    private:
        friend class Context;
        struct Before;
        explicit Current(std::unique_ptr<Before> before) noexcept;
        std::unique_ptr<Before> before_;   // null = moved from
    };

    /**
     * A GLES 3.2 context of its own, with no window (a 1x1 pbuffer nobody draws
     * into). Off Android it uses Mesa's surfaceless display, so it needs no X11
     * or Wayland; on Android, the default display, which Qt shares.
     *
     * One thread at a time, like every GL context: make_current() on a second
     * thread is an error, not a race. Destroy it after its Current.
     */
    class Context
    {
    public:
        [[nodiscard]] static auto create(ContextDesc desc = {}) -> Result<Context>;
        ~Context();
        Context(Context&& other) noexcept;
        auto operator=(Context&& other) noexcept -> Context&;
        Context(const Context&)                    = delete;
        auto operator=(const Context&) -> Context& = delete;

        [[nodiscard]] auto make_current() const -> Result<Current>;

        struct State;   ///< Private to src/glesk (public in name only: the driver's callback is a free function)

    private:
        friend class GpuThread;
        explicit Context(std::unique_ptr<State> state) noexcept;
        std::unique_ptr<State> state_;   // a stable address: the driver's callback holds it
    };

    // ───────────── the thread ─────────────

    /**
     * What a job gets: only the worker makes one, so holding it proves the
     * context is current. hold() keeps an object for later jobs (a pipeline,
     * a texture reused every time) and destroys it on the worker, with the
     * context still current. GL deletes nothing without one.
     */
    class Worker
    {
    public:
        /** Lives until the thread stops; the reference is for jobs of this thread. */
        template <std::move_constructible T>
        auto hold(T value) -> T&
        {
            auto owned = std::make_shared<T>(std::move(value));
            T&   held  = *owned;
            held_.push_back(std::move(owned));   // shared_ptr<void> remembers how to delete a T
            return held;
        }

        ~Worker()
        {
            while (!held_.empty()) held_.pop_back();   // newest first: it may use an older one
        }
        Worker(const Worker&)                    = delete;
        auto operator=(const Worker&) -> Worker& = delete;

    private:
        friend class GpuThread;
        Worker() = default;
        std::vector<std::shared_ptr<void>> held_;
    };

    namespace detail
    {
        /** A job may return nothing, a value, or either one in a Result: this is the value. */
        template <typename R>
        struct value_of { using type = R; };
        template <typename T, typename E>
        struct value_of<std::expected<T, E>> { using type = T; };

        [[nodiscard]] auto job_error(const vkg::Error& error) -> Error;
        [[nodiscard]] inline auto job_error(Error error) -> Error { return error; }

        template <typename W>
        concept TakesWorker = std::invocable<W&, Worker&>;

        template <typename W>
        concept Work = TakesWorker<W> || std::invocable<W&>;

        template <TakesWorker W>
        auto call(W& work, Worker& worker) -> decltype(auto) { return work(worker); }
        template <Work W>
            requires(!TakesWorker<W>)
        auto call(W& work, Worker&) -> decltype(auto) { return work(); }

        template <Work W>
        using returned = std::remove_cvref_t<decltype(call(std::declval<W&>(), std::declval<Worker&>()))>;

        template <Work W>
        using job_value = typename value_of<returned<W>>::type;

        template <typename W>
        concept ReturnsNothing = Work<W> && std::is_void_v<returned<W>>;
        template <typename W>
        concept ReturnsValue = Work<W> && !std::is_void_v<returned<W>> && std::same_as<returned<W>, job_value<W>>;
        template <typename W>
        concept ReturnsResult = Work<W> && !std::same_as<returned<W>, job_value<W>>;

        /** Whatever the work returns, as a Result<job_value>: one overload per kind of work. */
        template <ReturnsNothing W>
        auto run(W& work, Worker& worker) -> Result<void>
        {
            call(work, worker);
            return {};
        }
        template <ReturnsValue W>
        auto run(W& work, Worker& worker) -> Result<job_value<W>> { return call(work, worker); }
        template <ReturnsResult W>
        auto run(W& work, Worker& worker) -> Result<job_value<W>>
        {
            return call(work, worker).transform_error([](auto&& error) { return job_error(std::move(error)); });
        }
    }

    enum class ThreadState : std::uint8_t
    {
        Idle,
        Busy,       ///< Running a job, or waiting for the GPU
        Hung,       ///< A job has been on the GPU longer than gpu_timeout
        Lost,       ///< Unrecoverable: every job fails from here on
    };

    /** A job's place in the thread's order. */
    struct Ticket
    {
        std::uint64_t value;
        auto operator<=>(const Ticket&) const = default;
    };

    struct GpuThreadDesc
    {
        std::string_view          name = "gles";         ///< The stl's registry has it as it is; a debugger shows "gles-owl" (15 characters on Linux)
        std::uint32_t             in_flight = 2;         ///< Jobs on the GPU while the next one is prepared
        std::chrono::milliseconds gpu_timeout{ 2000 };   ///< Longer on the GPU than this = reported as hung
        ContextDesc               context{};
    };

    /** A copy of the thread's counters. */
    struct GpuThreadInfo
    {
        std::string               name;
        std::uint64_t             tid = 0;         ///< Kernel thread id
        ThreadState               state = ThreadState::Idle;
        std::uint64_t             submitted = 0;   ///< Jobs accepted
        std::uint64_t             finished = 0;    ///< Jobs whose done has run, failed ones included
        std::uint64_t             failed = 0;
        std::uint64_t             hangs = 0;       ///< Jobs that crossed gpu_timeout
        std::uint32_t             in_flight = 0;   ///< On the GPU now
        std::chrono::microseconds last_gpu{ 0 };   ///< Job issued -> seen finished
        std::chrono::microseconds max_gpu{ 0 };
    };

    /**
     * vkl::GpuThread for GLES: a thread with a context of its own that runs GL
     * jobs in order. The context never leaves it, so no job needs a lock and
     * none disturbs Qt's context.
     *
     * 'work' issues the GL commands; 'done' gets its result once the GPU has
     * finished them (a fence), so reading a buffer there doesn't wait. Both run,
     * and are destroyed with everything they captured, on the worker. done is
     * called exactly once per accepted job, in the order they were submitted.
     *
     * A job that returns an error, throws or leaves a GL error behind fails
     * alone; the thread goes on. A lost context fails every job.
     *
     * It is an owl::async::thread: owl::async::threads() lists it with the job it
     * is at, and an owl::async::Watchdog names it when a job is slow.
     *
     * One owner, like std::jthread: the destructor waits for what is on the GPU
     * (gpu_timeout at most per job) and fails what is still queued with Stopped.
     */
    class GpuThread
    {
    public:
        class Key { Key() = default; friend class GpuThread; };

        [[nodiscard]] static auto create(GpuThreadDesc desc = {}) -> Result<std::unique_ptr<GpuThread>>;
        GpuThread(Key, Context context, const GpuThreadDesc& desc);
        ~GpuThread();
        GpuThread(const GpuThread&)                    = delete;   // the worker holds 'this'
        auto operator=(const GpuThread&) -> GpuThread& = delete;

        /** Queues a job; any thread. Refused (Lost) once the context is gone. */
        template <detail::Work W, std::invocable<Result<detail::job_value<W>>> D>
        auto submit(W work, D done) -> Result<Ticket>
        {
            using T = detail::job_value<W>;
            // One box for both halves: the result waits in it for the GPU. Shared, not
            // moved around: libc++'s std::function (Android) only takes copyable lambdas.
            struct Box
            {
                W work;
                D done;
                std::optional<Result<T>> result{};
            };
            auto box = std::make_shared<Box>(std::move(work), std::move(done));
            return post(Job{ .ticket = {},
                             .work   = [box](Worker& worker) -> Result<void> {
                                 box->result.emplace(detail::run(box->work, worker));
                                 if (!*box->result) return std::unexpected{ std::move(box->result->error()) };
                                 return {};
                             },
                             .done = [box](Result<void> outcome) {
                                 // The outcome also knows what the GPU made of it: its error is the one that counts
                                 if (outcome) box->done(std::move(*box->result));
                                 else box->done(Result<T>{ std::unexpected{ std::move(outcome.error()) } });
                             } });
        }

        /** Without a done, a failure goes to the context's on_message. */
        template <detail::Work W>
        auto submit(W work) -> Result<Ticket>
        {
            auto shared = std::make_shared<W>(std::move(work));
            return post(Job{ .ticket = {},
                             .work   = [shared](Worker& worker) -> Result<void> {
                                 auto result = detail::run(*shared, worker);
                                 if (!result) return std::unexpected{ std::move(result.error()) };
                                 return {};
                             },
                             .done = {} });
        }

        /**
         * Blocks until the job and its done have run. Says nothing about how the
         * job went: that is what done gets.
         */
        [[nodiscard]] auto wait(Ticket ticket, std::chrono::nanoseconds timeout) const -> Result<void>;
        [[nodiscard]] auto finished(Ticket ticket) const -> bool;
        [[nodiscard]] auto info() const -> GpuThreadInfo;

    private:
        struct Job
        {
            Ticket                                       ticket;
            vkl::unique_function<Result<void>(Worker&)>  work;
            vkl::unique_function<void(Result<void>)>     done;   // empty = nobody asked
        };

        /** A job whose commands were issued, with the fence behind them. */
        struct InFlight
        {
            Job                                   job;
            Result<void>                          outcome;
            GLsync                                fence;
            std::chrono::steady_clock::time_point since;
            bool                                  reported;   // its hang was counted
        };

        auto post(Job job) -> Result<Ticket>;
        void run(const std::stop_token& stop);
        [[nodiscard]] auto next_job(const std::stop_token& stop) -> std::optional<Job>;
        void execute(Job job, Worker& worker);
        [[nodiscard]] auto reached(GLsync fence, std::chrono::nanoseconds timeout) -> bool;
        void retire(Result<void> outcome);
        void collect();
        void drain();
        void finish(Job job, Result<void> outcome);
        void lose(std::string_view why);

        // The worker is joined first (~GpuThread), then these die
        Context                   context_;
        std::string               name_;
        std::uint32_t             max_in_flight_;
        std::chrono::milliseconds timeout_;
        std::deque<InFlight>      in_flight_;      // worker-only, oldest first
        bool                      lost_ = false;   // worker-only

        mutable owl::async::mutex<std::jthread> mutex_;
        mutable std::condition_variable_any changed_;   // a job came in, or one finished
        std::deque<Job>                     queue_     OWL_GUARDED_BY(mutex_);
        GpuThreadInfo                       info_      OWL_GUARDED_BY(mutex_);
        std::optional<ErrorKind>            refusing_  OWL_GUARDED_BY(mutex_);   // Stopped or Lost: no more jobs

        owl::async::thread<std::jthread> thread_;   // last: starts once everything above exists
    };
}
