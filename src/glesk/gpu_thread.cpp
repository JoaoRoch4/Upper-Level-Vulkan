#include "context_state.hpp"
#include "../gpu_watch.hpp"
#include "../job_label.hpp"
#include "../vkg/gl.hpp"
#include <vkl/os_thread.hpp>
#include <algorithm>
#include <exception>
#include <format>

namespace glesk
{
    using vkg::detail::gl;
    using namespace std::chrono_literals;

    namespace
    {
        using Clock = std::chrono::steady_clock;

        /**
         * How often the worker looks at the oldest fence while jobs are on the GPU.
         * A new job wakes it at once; the fence is polled, because a thread can't
         * sleep on a fence and a condition variable together.
         */
        constexpr std::chrono::nanoseconds poll = 1ms;

        constexpr auto gl_error_name(GLenum error) noexcept -> std::string_view
        {
            switch (error)
            {
                case GL_INVALID_ENUM:                  return "GL_INVALID_ENUM";
                case GL_INVALID_VALUE:                 return "GL_INVALID_VALUE";
                case GL_INVALID_OPERATION:             return "GL_INVALID_OPERATION";
                case GL_INVALID_FRAMEBUFFER_OPERATION: return "GL_INVALID_FRAMEBUFFER_OPERATION";
                case GL_OUT_OF_MEMORY:                 return "GL_OUT_OF_MEMORY";
                case GL_CONTEXT_LOST:                  return "GL_CONTEXT_LOST";
                default:                               return "unknown GL error";
            }
        }
        static_assert(gl_error_name(0x0502) == "GL_INVALID_OPERATION");

        /** Every pending GL error, by name; empty = none. Bounded: a lost context repeats itself forever. */
        auto pending_gl_errors() -> std::string
        {
            std::string names;
            for (int i = 0; i < 8; ++i)
            {
                const GLenum error = gl().GetError();
                if (error == GL_NO_ERROR) break;
                if (!names.empty()) names += ", ";
                names += gl_error_name(error);
            }
            return names;
        }
    }

    /**
     * The context is made here, on the caller's thread, so a failure comes back
     * as an error instead of a dead worker. It is not current when create()
     * returns: the worker takes it, for good.
     */
    auto GpuThread::create(GpuThreadDesc desc) -> Result<std::unique_ptr<GpuThread>>
    {
        auto context = Context::create(std::move(desc.context));
        if (!context) return std::unexpected{ std::move(context.error()) };
        return std::make_unique<GpuThread>(Key{}, std::move(*context), desc);
    }

    GpuThread::GpuThread(Key, Context context, const GpuThreadDesc& desc)
        : context_{ std::move(context) }
        , name_{ vkl::os::thread_name(desc.name) }
        , max_in_flight_{ std::max(desc.in_flight, 1U) }   // 0 would never run anything
        , timeout_{ desc.gpu_timeout }
        , mutex_{ "a GPU thread's queue" }
        , info_{ .name = name_ }
        , thread_{ owl::async::thread<std::jthread>::create(desc.name, [this](const std::stop_token& stop) { run(stop); }) }
    {
    }

    /** The thread's own destructor would do, but the join must come before any member dies: said out loud. */
    GpuThread::~GpuThread()
    {
        thread_.finish();   // asks it to die, which wakes the condition variable (its wait holds the token), and joins
    }

    auto GpuThread::post(Job job) -> Result<Ticket>
    {
        const owl::async::lock lock{ mutex_ };
        if (refusing_) return std::unexpected{ Error{ .kind = *refusing_, .message = std::format("{} takes no more jobs", name_) } };
        job.ticket = Ticket{ ++info_.submitted };
        const Ticket ticket = job.ticket;
        queue_.push_back(std::move(job));
        changed_.notify_all();   // waiters share it: notify_one could wake one of them instead of the worker
        return ticket;
    }

    auto GpuThread::wait(Ticket ticket, std::chrono::nanoseconds timeout) const -> Result<void>
    {
        const owl::async::lock lock{ mutex_ };
        if (vkl::os::current_thread_id() == info_.tid)
            return std::unexpected{ Error{ .kind = ErrorKind::WrongThread, .message = std::format("wait() inside a job of {}", name_) } };
        const bool there = changed_.wait_for(mutex_, timeout, [&]() OWL_REQUIRES(mutex_) { return info_.finished >= ticket.value; });
        if (there) return {};
        return std::unexpected{ Error{ .kind = ErrorKind::Timeout, .message = std::format("{}: job {} not done yet", name_, ticket.value) } };
    }

    auto GpuThread::finished(Ticket ticket) const -> bool
    {
        const owl::async::lock lock{ mutex_ };
        return info_.finished >= ticket.value;
    }

    auto GpuThread::info() const -> GpuThreadInfo
    {
        const owl::async::lock lock{ mutex_ };
        return info_;
    }

    // ───────────── worker side ─────────────

    /** Never touches thread_: it may still be being assigned while this already runs. */
    void GpuThread::run(const std::stop_token& stop)
    {
        {
            const owl::async::lock lock{ mutex_ };
            info_.tid = vkl::os::current_thread_id();
        }
        {
            const auto current = context_.make_current();
            Worker     worker;   // after current: what jobs hold() dies with the context still current
            if (!current) lose(current.error().message);

            vkl::detail::GpuWatch watch{ timeout_ };
            while (!stop.stop_requested())
            {
                collect();
                watch.follow(in_flight_.empty() ? 0 : in_flight_.front().job.ticket.value);
                if (auto job = next_job(stop)) execute(std::move(*job), worker);
            }
            drain();
        }
        eglReleaseThread();   // EGL's own per-thread state
    }

    /**
     * Waits for work. Every slot on the GPU: sleeps on the oldest fence.
     * Otherwise on the condition variable, waking to poll the fence only if there
     * is one. Queued jobs are left alone once asked to stop: drain() answers them.
     */
    auto GpuThread::next_job(const std::stop_token& stop) -> std::optional<Job>
    {
        if (in_flight_.size() >= max_in_flight_)
        {
            static_cast<void>(reached(in_flight_.front().fence, poll));   // collect() looks at it again
            return std::nullopt;
        }
        const owl::async::lock lock{ mutex_ };
        const auto      has_job = [this]() OWL_REQUIRES(mutex_) { return !queue_.empty(); };
        if (in_flight_.empty()) changed_.wait(mutex_, stop, has_job);
        else changed_.wait_for(mutex_, stop, poll, has_job);
        if (queue_.empty() || stop.stop_requested()) return std::nullopt;

        Job job = std::move(queue_.front());
        queue_.pop_front();
        info_.state = lost_ ? ThreadState::Lost : ThreadState::Busy;
        return job;
    }

    /**
     * Runs the work and puts a fence behind its commands. A failed job goes the
     * same way: it may have issued commands before failing, and its done must
     * not overtake the one before.
     */
    void GpuThread::execute(Job job, Worker& worker)
    {
        if (lost_)
        {
            finish(std::move(job), std::unexpected{ Error{ .kind = ErrorKind::Lost, .message = name_ } });
            return;
        }
        context_.state_->last_error.clear();
        const owl::async::Busy busy{ vkl::detail::JobLabel<"job ">{ job.ticket.value } };
        Result<void>           outcome;
        try
        {
            outcome = job.work(worker);
        }
        catch (const std::exception& e)   // one bad job must not kill the worker
        {
            outcome = std::unexpected{ Error{ .kind = ErrorKind::Threw, .message = e.what() } };
        }
        catch (...)
        {
            outcome = std::unexpected{ Error{ .kind = ErrorKind::Threw, .message = "not a std::exception" } };
        }

        // Always read, so the next job never inherits this one's errors; the job's own error says more
        if (std::string errors = pending_gl_errors(); !errors.empty() && outcome)
            outcome = std::unexpected{ Error{ .kind = ErrorKind::GlError, .message = std::move(errors), .output = context_.state_->last_error } };

        const GLsync fence = gl().FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        in_flight_.push_back(InFlight{ .job = std::move(job), .outcome = std::move(outcome), .fence = fence, .since = Clock::now(), .reported = false });
        {
            const owl::async::lock lock{ mutex_ };
            info_.in_flight = static_cast<std::uint32_t>(in_flight_.size());
        }
        // Null: out of memory or a lost context. reached() would then call the job done with no proof
        if (fence == nullptr) lose("glFenceSync failed");
    }

    /** Whether the GPU is past the fence. The flush bit sends the commands off: unflushed, they might never start. */
    auto GpuThread::reached(GLsync fence, std::chrono::nanoseconds timeout) -> bool
    {
        const GLenum answer = gl().ClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, static_cast<GLuint64>(std::max(timeout, 0ns).count()));
        if (answer == GL_WAIT_FAILED)
        {
            lose("glClientWaitSync failed");
            return false;
        }
        return answer != GL_TIMEOUT_EXPIRED;
    }

    /** The oldest job leaves the GPU, with this outcome. */
    void GpuThread::retire(Result<void> outcome)
    {
        InFlight job = std::move(in_flight_.front());
        in_flight_.pop_front();   // before done: it may submit the next one
        if (job.fence != nullptr) gl().DeleteSync(job.fence);
        const auto gpu = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - job.since);
        {
            const owl::async::lock lock{ mutex_ };
            info_.in_flight = static_cast<std::uint32_t>(in_flight_.size());
            info_.last_gpu  = gpu;
            info_.max_gpu   = std::max(info_.max_gpu, gpu);
        }
        finish(std::move(job.job), std::move(outcome));
    }

    /** Retires what the GPU has finished, oldest first, and reports the one it is stuck on. */
    void GpuThread::collect()
    {
        while (!in_flight_.empty() && !lost_ && reached(in_flight_.front().fence, 0ns))
        {
            // After a reset every fence reads as signaled, whether its commands ran or not: ask
            if (context_.state_->reset_status != nullptr && context_.state_->reset_status() != GL_NO_ERROR)
            {
                lose("the GPU was reset");
                break;
            }
            retire(std::move(in_flight_.front().outcome));
        }

        const bool late = !in_flight_.empty() && Clock::now() - in_flight_.front().since > timeout_;
        const bool news = late && !in_flight_.front().reported;
        if (news)
        {
            in_flight_.front().reported = true;
            context_.state_->tell(Severity::High, "hang", 0,
                                  std::format("job {} has been on the GPU for more than {}", in_flight_.front().job.ticket.value, timeout_));
        }
        const owl::async::lock lock{ mutex_ };
        if (news) ++info_.hangs;
        if (lost_) info_.state = ThreadState::Lost;
        else if (late) info_.state = ThreadState::Hung;
        else info_.state = in_flight_.empty() ? ThreadState::Idle : ThreadState::Busy;
    }

    /** Stopping: waits for what is on the GPU, then answers every queued job. Still in order. */
    void GpuThread::drain()
    {
        {
            const owl::async::lock lock{ mutex_ };
            if (!refusing_) refusing_ = ErrorKind::Stopped;   // a done running below can't add to the queue
        }
        while (!in_flight_.empty() && !lost_)
        {
            const bool there = reached(in_flight_.front().fence, timeout_);
            if (lost_) break;
            if (there) retire(std::move(in_flight_.front().outcome));
            else retire(std::unexpected{ Error{ .kind = ErrorKind::Timeout, .message = std::format("{} stopped with the job still on the GPU", name_) } });
        }
        std::deque<Job> left;
        {
            const owl::async::lock lock{ mutex_ };
            left.swap(queue_);
        }
        for (Job& job : left) finish(std::move(job), std::unexpected{ Error{ .kind = ErrorKind::Stopped, .message = name_ } });
    }

    /** Runs done, destroys the job here on the worker, and only then counts it as finished. */
    void GpuThread::finish(Job job, Result<void> outcome)
    {
        const bool          ok     = outcome.has_value();
        const std::uint64_t ticket = job.ticket.value;
        auto&               state  = *context_.state_;
        if (job.done)
        {
            const owl::async::Busy busy{ vkl::detail::JobLabel<"the done of job ">{ ticket } };
            try
            {
                job.done(std::move(outcome));
            }
            catch (const std::exception& e)
            {
                state.tell(Severity::High, "done", 0, std::format("the done of job {} threw: {}", ticket, e.what()));
            }
            catch (...)
            {
                state.tell(Severity::High, "done", 0, std::format("the done of job {} threw", ticket));
            }
        }
        else if (!ok && outcome.error().kind != ErrorKind::Stopped)   // nobody is listening: don't let it pass in silence
            state.tell(Severity::High, "job", 0, std::format("job {}: {}", ticket, outcome.error().report()));
        if (!lost_) static_cast<void>(pending_gl_errors());   // done may call GL too: not the next job's fault
        job = Job{};   // captures die here, before anyone waiting is told

        const owl::async::lock lock{ mutex_ };
        info_.finished = ticket;
        if (!ok) ++info_.failed;
        changed_.notify_all();
    }

    /** The context is gone, for good: whatever is on the GPU fails now, and later jobs as they come. */
    void GpuThread::lose(std::string_view why)
    {
        if (lost_) return;
        lost_ = true;
        context_.state_->tell(Severity::High, "lost", 0, why);
        {
            const owl::async::lock lock{ mutex_ };
            refusing_   = ErrorKind::Lost;
            info_.state = ThreadState::Lost;
        }
        while (!in_flight_.empty()) retire(std::unexpected{ Error{ .kind = ErrorKind::Lost, .message = std::string{ why } } });
    }
}
