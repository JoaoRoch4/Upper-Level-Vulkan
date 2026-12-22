#include <vkl/gpu_thread.hpp>
#include "gpu_watch.hpp"
#include "job_label.hpp"
#include <vkl/os_thread.hpp>
#include <vkl/diagnosis.hpp>
#include <vkl/debug.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <owl/async/worker.h>
#include <algorithm>
#include <exception>
#include <ranges>

namespace
{
    using vkl::CmdUsage;
    using vkl::PoolFlag;
    using vkl::Access;
    using vkl::Stage;
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;

    /**
     * How often the worker looks at the timeline while jobs are on the GPU.
     * A new job wakes it at once (condition variable); only GPU completion is
     * polled, because a CPU thread can't sleep on a semaphore and a condition
     * variable together. 1 ms is a reading of one counter: noise on the CPU.
     */
    constexpr auto poll = 1ms;


    using vkl::one_time;

    /** Microseconds as a plain integer, for the atomic counters. */
    constexpr auto micros(Clock::duration d) noexcept -> std::int64_t
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(d).count();
    }
    static_assert(micros(2ms) == 2000);

    /** Maps a wait result; anything but success and timeout means the device is gone. */
    constexpr auto to_job_result(vk::Result r) noexcept -> std::expected<void, vke::JobError>
    {
        switch (r)
        {
            case vk::Result::eSuccess: return {};
            case vk::Result::eTimeout: return std::unexpected{ vke::JobError::Timeout };
            default:                   return std::unexpected{ vke::JobError::DeviceLost };
        }
    }
    static_assert(to_job_result(vk::Result::eSuccess).has_value());
    static_assert(to_job_result(vk::Result::eErrorDeviceLost).error() == vke::JobError::DeviceLost);

    /** Live threads. Plain function static: every GpuThread dies before main returns. */
    struct Registry
    {
        owl::async::mutex<std::jthread> mutex{ "the GPU threads' list" };
        std::vector<const vkl::GpuThread*> live OWL_GUARDED_BY(mutex);
    };

    auto registry() -> Registry&
    {
        static Registry r;
        return r;
    }
}

namespace vkl
{
    GpuThread::GpuThread(Key, ref_ptr<GpuContext> ctx, GpuThreadDesc desc, vk::UniqueCommandPool pool,
                         std::vector<vk::UniqueCommandBuffer> cmds, vk::UniqueSemaphore timeline)
        : ctx_{ std::move(ctx) }
        , name_{ os::thread_name(desc.name) }
        , timeout_{ desc.gpu_timeout }
        , pool_{ std::move(pool) }
        , slots_{}
        , timeline_{ std::move(timeline) }
        , wait_info_{}
        , signal_info_{}
        , body_{}
        , period_{ 0 }
        , next_tick_{}
        , mutex_{ "a GPU thread's queue" }
        , new_body_{}
        , new_period_{ 0 }
        , wake_{}
        , queue_{}
        , next_{ 0 }
        , accepting_{ true }
        , state_{ vke::GpuThreadState::Starting }
        , tid_{ 0 }
        , submitted_{ 0 }
        , completed_{ 0 }
        , failed_{ 0 }
        , hangs_{ 0 }
        , in_flight_{ 0 }
        , last_gpu_us_{ 0 }
        , max_gpu_us_{ 0 }
        , has_body_{ false }
        , lost_{ false }
        , thread_{}
    {
        if (name_.size() < desc.name.size() + os::thread_mark.size()) APP_LOG("[gpu-thread] name '{}' cut to '{}' (OS limit)", desc.name, name_);

        slots_.reserve(cmds.size());
        for (auto& cmd : cmds) slots_.push_back(Slot{ std::move(cmd), std::nullopt, KeepList{} });

        {
            const owl::async::lock lock{ registry().mutex };
            registry().live.push_back(this);
        }
        // Started last, in the body: every member above is ready when run() begins
        thread_ = owl::async::thread<std::jthread>::create(desc.name, [this](const std::stop_token& stop) { run(stop); });
    }

    /**
     * Stops taking jobs, lets the worker finish what it holds (queued jobs get
     * JobError::Stopped, jobs on the GPU are waited for), then leaves the registry.
     */
    GpuThread::~GpuThread()
    {
        thread_.finish();   // asks it to die, which wakes the condition variable (its wait holds the token), and joins

        const owl::async::lock lock{ registry().mutex };
        std::erase(registry().live, this);
    }

    /**
     * Pool, command buffers and timeline are made here, on the caller's thread,
     * so a failure comes back as an error instead of a dead worker.
     * The worker is the only one to touch them afterwards.
     */
    auto GpuThread::create(ref_ptr<GpuContext> ctx, GpuThreadDesc desc)
        -> std::expected<ref_ptr<GpuThread>, vk::Result>
    {
        const vk::Device    device = ctx->device();
        const std::uint32_t count  = std::max(desc.in_flight, 1U);   // 0 would never run anything

        // Transient: buffers live for one job. ResetCommandBuffer: each slot is reset alone
        auto [pool_result, pool] = device.createCommandPoolUnique(
            { PoolFlag::eTransient | PoolFlag::eResetCommandBuffer, ctx->queue_family() });
        if (failed(pool_result)) return detail::fail(pool_result, "vkCreateCommandPool");

        auto [cmd_result, cmds] = device.allocateCommandBuffersUnique(
            { *pool, vk::CommandBufferLevel::ePrimary, count });
        if (failed(cmd_result)) return detail::fail(cmd_result, "vkAllocateCommandBuffers");

        // Timeline semaphore starting at 0: ticket N is done when the counter reaches N
        vk::SemaphoreTypeCreateInfo type_info{ vk::SemaphoreType::eTimeline, 0 };
        auto [sem_result, timeline] = device.createSemaphoreUnique(vk::SemaphoreCreateInfo{}.setPNext(&type_info));
        if (failed(sem_result)) return detail::fail(sem_result, "vkCreateSemaphore");

        const std::string_view label = desc.name;
        debug::name(device, *pool, "{} pool", label);
        debug::name(device, *timeline, "{} timeline", label);
        for (std::uint32_t i = 0; const auto& cmd : cmds) debug::name(device, *cmd, "{} cmd {}", label, i++);

        return make_ref<GpuThread>(Key{}, std::move(ctx), desc, std::move(pool),
                                   std::move(cmds), std::move(timeline));
    }

    auto GpuThread::create_unique(ref_ptr<GpuContext> ctx, GpuThreadDesc desc)
        -> std::expected<unique_ref<GpuThread>, vk::Result>
    {
        auto shared = create(std::move(ctx), desc);
        if (!shared) return std::unexpected{ shared.error() };
        return unique_thread_ptr::adopt(std::move(*shared));   // the registry holds a plain pointer: not a reference
    }

    /**
     * On any other thread: destroy here (stop, join, drain). On the worker
     * itself, joining would wait forever for the very call we are in, so a
     * reaper thread takes the object; the worker sees the stop request when
     * the current callback returns, drains and exits, and the reaper's join
     * completes (the destructor requests the stop as usual). The reaper is a
     * Worker, not a detached thread: its thread ends once it has served, and one
     * still at it when main returns is waited for.
     */
    void GpuThread::destroy(const GpuThread* self) noexcept
    {
        std::unique_ptr<const GpuThread> owned{ self };
        if (std::this_thread::get_id() != self->thread_.get_id()) return;   // owned dies here, normally

        static owl::async::Worker reaper{ "gpu reaper", std::chrono::milliseconds{ 0 } };
        static_cast<void>(reaper.post([doomed = std::move(owned)]() mutable { doomed.reset(); }));
    }

    /** Hands the new body to the worker; it swaps between passes and drops the old one there. */
    void GpuThread::set_body(Body body, std::chrono::milliseconds period)
    {
        const owl::async::lock lock{ mutex_ };
        new_body_   = std::move(body);
        new_period_ = period;
        wake_.notify_one();   // an idle worker may be sleeping half a timeout: start the new body now
    }

    /**
     * Worker side, start of every pass: take a newly assigned body (the old one
     * is destroyed right here, between passes), then run the current one if its
     * period has elapsed. The body runs without any lock: it may submit() or
     * assign() on this same thread.
     */
    void GpuThread::tick()
    {
        std::optional<Body> incoming;
        {
            const owl::async::lock lock{ mutex_ };
            if (new_body_)
            {
                incoming = std::exchange(new_body_, std::nullopt);
                period_  = new_period_;
            }
        }
        if (incoming)
        {
            body_      = std::move(*incoming);   // the old block of code is released here
            next_tick_ = Clock::now();
            has_body_.store(static_cast<bool>(body_), std::memory_order_relaxed);
        }

        if (!body_ || Clock::now() < next_tick_) return;
        next_tick_ = Clock::now() + period_;
        const owl::async::Busy busy{ "the loop's body" };
        try
        {
            body_(*this);
        }
        catch (const std::exception& e)
        {
            APP_LOG("[gpu-thread] {}: body threw: {}", name_, e.what());   // one bad pass, keep looping
        }
        catch (...)
        {
            APP_LOG("[gpu-thread] {}: body threw an unknown exception", name_);
        }
    }

    /**
     * Tickets are handed out under the same lock that orders the queue, and the
     * single worker pops in FIFO order: timeline values are submitted strictly
     * increasing, which the spec requires for signal operations.
     */
    auto GpuThread::submit(Record record, Done done) -> std::expected<Ticket, vke::JobError>
    {
        const owl::async::lock lock{ mutex_ };
        if (!accepting_)
        {
            // state_, not lost_: lost_ belongs to the worker thread
            const bool lost = state_.load(std::memory_order_relaxed) == vke::GpuThreadState::DeviceLost;
            return std::unexpected{ lost ? vke::JobError::DeviceLost : vke::JobError::Stopped };
        }

        const Ticket ticket{ ++next_ };
        queue_.push_back(Job{ ticket, std::move(record), std::move(done) });
        wake_.notify_one();
        return ticket;
    }

    /**
     * vkWaitSemaphores needs no external sync: any number of threads can wait.
     * Waiting on a value not submitted yet is legal for a timeline (wait-before-signal).
     */
    auto GpuThread::wait(Ticket ticket, std::chrono::nanoseconds timeout) const -> std::expected<void, vke::JobError>
    {
        const vk::Semaphore sem = timeline_.get();
        const vk::SemaphoreWaitInfo info{ {}, sem, ticket.value };
        return to_job_result(ctx_->device().waitSemaphores(info, static_cast<std::uint64_t>(timeout.count())));
    }

    auto GpuThread::finished(Ticket ticket) const -> bool
    {
        const auto [result, value] = ctx_->device().getSemaphoreCounterValue(timeline_.get());
        return result == vk::Result::eSuccess && value >= ticket.value;
    }

    auto GpuThread::info() const -> GpuThreadInfo
    {
        std::size_t queued = 0;
        {
            const owl::async::lock lock{ mutex_ };
            queued = queue_.size();
        }
        return GpuThreadInfo{
            .name      = name_,
            .tid       = tid_.load(std::memory_order_relaxed),
            .state     = state_.load(std::memory_order_relaxed),
            .submitted = submitted_.load(std::memory_order_relaxed),
            .completed = completed_.load(std::memory_order_relaxed),
            .failed    = failed_.load(std::memory_order_relaxed),
            .hangs     = hangs_.load(std::memory_order_relaxed),
            .queued    = queued,
            .in_flight = in_flight_.load(std::memory_order_relaxed),
            .last_gpu  = std::chrono::microseconds{ last_gpu_us_.load(std::memory_order_relaxed) },
            .max_gpu   = std::chrono::microseconds{ max_gpu_us_.load(std::memory_order_relaxed) },
            .has_body  = has_body_.load(std::memory_order_relaxed),
        };
    }

    // ───────────── worker side ─────────────

    /**
     * The loop: retire finished jobs, tell the registry which one the GPU is at,
     * run the body, record the next job if a buffer is free, report a slow GPU.
     * With nothing to do it sleeps in next_job(), idle to the watchdog.
     */
    void GpuThread::run(const std::stop_token& stop)
    {
        tid_.store(static_cast<int>(os::current_thread_id()), std::memory_order_relaxed);
        state_.store(vke::GpuThreadState::Idle, std::memory_order_relaxed);

        detail::GpuWatch watch{ timeout_ };
        while (!stop.stop_requested() && !lost_)
        {
            collect();
            if (lost_) break;
            watch.follow(oldest());
            tick();

            if (auto job = next_job(stop)) execute(std::move(*job));
            check_hang();
        }
        drain();
        body_ = Body{};   // the last body's captures die on the worker, like every replaced one
        has_body_.store(false, std::memory_order_relaxed);
    }

    /**
     * Waits for work. With a free buffer: sleeps on the condition variable
     * (a submit wakes it; polls while the GPU has work, or until the body's next
     * pass). With every buffer on the GPU: sleeps on the oldest one's ticket.
     */
    auto GpuThread::next_job(const std::stop_token& stop) -> std::optional<Job>
    {
        const bool has_free = std::ranges::any_of(slots_, [](const Slot& s) { return !s.job; });
        if (!has_free)
        {
            const std::uint64_t         first = oldest();
            const vk::Semaphore         sem   = timeline_.get();
            const vk::SemaphoreWaitInfo info{ {}, sem, first };
            const vk::Result r = ctx_->device().waitSemaphores(info, std::chrono::nanoseconds{ poll }.count());
            if (r != vk::Result::eSuccess && r != vk::Result::eTimeout) lose_device();
            return std::nullopt;   // collect() on the next pass frees the slot
        }

        const owl::async::lock lock{ mutex_ };
        // A new body also wakes it: assign() should take effect now, not after half a timeout
        // The condition variable calls the predicate with the lock held; the
        // annotation tells the analysis so (it checks every lambda on its own)
        const auto ready = [this]() OWL_REQUIRES(mutex_) { return !queue_.empty() || new_body_.has_value(); };
        const bool on_gpu = in_flight_.load(std::memory_order_relaxed) > 0;
        if (!on_gpu && !body_) wake_.wait(mutex_, stop, ready);
        else
        {
            Clock::duration sleep = on_gpu ? Clock::duration{ poll } : Clock::duration::max();
            if (body_) sleep = std::max(Clock::duration::zero(), std::min(sleep, next_tick_ - Clock::now()));   // wake for the body's next pass
            wake_.wait_for(mutex_, stop, sleep, ready);
        }
        if (queue_.empty()) return std::nullopt;   // timed out or stopping

        Job job = std::move(queue_.front());
        queue_.pop_front();
        return job;
    }

    /**
     * Records into a free buffer and submits it, signaling the job's ticket.
     * A job that failed to record still signals its ticket (an empty submit),
     * so whoever waits on it is released and later tickets stay in order.
     */
    void GpuThread::execute(Job job)
    {
        state_.store(vke::GpuThreadState::Busy, std::memory_order_relaxed);
        const owl::async::Busy busy{ detail::JobLabel<"recording job ">{ job.ticket.value } };
        Slot& slot = *std::ranges::find_if(slots_, [](const Slot& s) { return !s.job; });   // next_job checked one exists

        if (!record(slot, job.record))
        {
            if (failed(signal_only(job.ticket))) lose_device();
            finish(job.ticket, job.done, std::unexpected{ vke::JobError::Record });
            return;
        }

        // Counted as in flight BEFORE the submit: the GPU may finish (and a waiter
        // wake up) before submit() even returns, and info() must never show a
        // reached ticket that was not counted as submitted (reflect-cpp's dump
        // of GpuThreadInfo showed exactly that: 4 waited for, 3 submitted)
        slot.job = InFlight{ job.ticket, Done{}, Clock::now(), false };
        submitted_.fetch_add(1, std::memory_order_relaxed);
        in_flight_.fetch_add(1, std::memory_order_relaxed);

        const vk::CommandBufferSubmitInfo cmd_info{ *slot.cmd };
        const vk::Result r = ctx_->queue().submit(in_order(job.ticket).setCommandBufferInfos(cmd_info));
        if (r == vk::Result::eSuccess)
        {
            slot.job->done = std::move(job.done);
            return;
        }

        // Not on the GPU after all: undo the bookkeeping, release what the job kept
        slot.job.reset();
        slot.keep.clear();
        submitted_.fetch_sub(1, std::memory_order_relaxed);
        in_flight_.fetch_sub(1, std::memory_order_relaxed);
        if (r == vk::Result::eErrorDeviceLost)
        {
            finish(job.ticket, job.done, std::unexpected{ vke::JobError::DeviceLost });
            lose_device();
            return;
        }
        APP_LOG("[gpu-thread] {}: submit failed: {}", name_, vk::to_string(r));
        if (failed(signal_only(job.ticket))) lose_device();
        finish(job.ticket, job.done, std::unexpected{ vke::JobError::Submit });
    }

    /**
     * reset -> begin -> body -> end. The body may throw (it's user code): one
     * bad job must not kill the worker, as in ManagedThread. The buffer is
     * reset again on its next use, so a half-recorded one is harmless.
     */
    auto GpuThread::record(Slot& slot, Record& body) -> bool
    {
        const vk::CommandBuffer cmd = *slot.cmd;
        if (failed(cmd.reset()) || failed(cmd.begin(one_time))) return false;
        bool ok = true;
        try
        {
            body(Cmd{ cmd, &slot.keep });   // cmd.keep() lands in this slot's list
        }
        catch (const std::exception& e)
        {
            APP_LOG("[gpu-thread] {}: record threw: {}", name_, e.what());
            ok = false;
        }
        catch (...)
        {
            APP_LOG("[gpu-thread] {}: record threw an unknown exception", name_);
            ok = false;
        }
        if (ok) finish_writes(cmd);   // memory this job wrote may be reused by any later submission
        ok = ok && !failed(cmd.end());
        if (!ok) slot.keep.clear();   // nothing of this job reaches the GPU: release now
        return ok;
    }

    /**
     * Wait for the previous ticket, signal this one. Submissions on one queue
     * start in order but may overlap, and give no memory dependency: two jobs
     * writing the same buffer are a write-after-write hazard (sync validation
     * caught exactly that). Waiting on the timeline with eAll makes every
     * write of job N-1 visible to job N, like statements of one CPU thread.
     * The infos live in members: SubmitInfo2 only keeps pointers to them.
     */
    auto GpuThread::in_order(Ticket ticket) -> vk::SubmitInfo2
    {
        // eAll on both: "every command of the previous job" -> "any command of this one"
        wait_info_   = vk::SemaphoreSubmitInfo{ timeline_.get(), ticket.value - 1U, Stage::eAll };
        signal_info_ = vk::SemaphoreSubmitInfo{ timeline_.get(), ticket.value, Stage::eAll };
        auto info = vk::SubmitInfo2{}.setSignalSemaphoreInfos(signal_info_);
        if (ticket.value > 1U) info.setWaitSemaphoreInfos(wait_info_);   // ticket 1 has no predecessor
        return info;
    }

    /** A submit with no commands, only wait + signal: keeps the timeline moving past a failed job. */
    auto GpuThread::signal_only(Ticket ticket) -> vk::Result
    {
        return ctx_->queue().submit(in_order(ticket));
    }

    /** Reads the counter once; every job at or below it is done: run its callback. */
    void GpuThread::collect()
    {
        const auto [result, reached] = ctx_->device().getSemaphoreCounterValue(timeline_.get());
        if (failed(result))
        {
            lose_device();
            return;
        }

        const auto now = Clock::now();
        for (Slot& slot : slots_)
        {
            if (!slot.job || slot.job->ticket.value > reached) continue;

            const std::int64_t gpu = micros(now - slot.job->since);
            last_gpu_us_.store(gpu, std::memory_order_relaxed);
            if (gpu > max_gpu_us_.load(std::memory_order_relaxed)) max_gpu_us_.store(gpu, std::memory_order_relaxed);   // only this thread writes it

            const Ticket ticket = slot.job->ticket;
            Done         done   = std::move(slot.job->done);
            slot.job.reset();   // free before the callback: it may queue the next job
            slot.keep.clear();  // GPU is past this job: what cmd.keep() held goes now
            in_flight_.fetch_sub(1, std::memory_order_relaxed);
            finish(ticket, done, {});
        }
        update_state();
    }

    /** The lowest ticket on the GPU, which finishes first (submission order); 0 with none. */
    auto GpuThread::oldest() const -> std::uint64_t
    {
        std::uint64_t first = 0;
        for (const Slot& slot : slots_)
            if (slot.job && (first == 0 || slot.job->ticket.value < first)) first = slot.job->ticket.value;
        return first;
    }

    /** Idle with nothing on the GPU, Hung while a reported job is still there, Busy otherwise. */
    void GpuThread::update_state()
    {
        if (lost_) return;   // final
        const bool busy = std::ranges::any_of(slots_, [](const Slot& s) { return s.job.has_value(); });
        const bool hung = std::ranges::any_of(slots_, [](const Slot& s) { return s.job && s.job->reported; });
        const auto next = hung ? vke::GpuThreadState::Hung : busy ? vke::GpuThreadState::Busy : vke::GpuThreadState::Idle;
        state_.store(next, std::memory_order_relaxed);
    }

    /**
     * Counts each submission that crosses gpu_timeout once. The thread keeps
     * waiting: a long compute job is slow, not dead. If it really is a hang,
     * the driver turns it into DEVICE_LOST and collect() sees that.
     */
    void GpuThread::check_hang()
    {
        const auto now = Clock::now();
        for (Slot& slot : slots_)
        {
            if (!slot.job || slot.job->reported || now - slot.job->since <= timeout_) continue;

            slot.job->reported = true;
            hangs_.fetch_add(1, std::memory_order_relaxed);
            state_.store(vke::GpuThreadState::Hung, std::memory_order_relaxed);
            // println, not APP_LOG: a stuck GPU is worth knowing about in Release too
            vkl::println(stderr, "[gpu-thread] {}: ticket {} on the GPU for more than {} ms", name_,
                         slot.job->ticket.value, timeout_.count());
        }
    }

    /**
     * Shutdown: stop accepting, release the queued jobs (their tickets are
     * signaled empty, so waiters wake), then wait for what the GPU holds.
     */
    void GpuThread::drain()
    {
        std::deque<Job> queued;
        std::uint64_t   last_ticket = 0;
        {
            const owl::async::lock lock{ mutex_ };
            accepting_  = false;
            last_ticket = next_;   // read under the lock: -Wthread-safety refused the bare read below
            queued.swap(queue_);
        }

        for (Job& job : queued)
        {
            if (!lost_ && failed(signal_only(job.ticket))) lose_device();
            finish(job.ticket, job.done, std::unexpected{ lost_ ? vke::JobError::DeviceLost : vke::JobError::Stopped });
        }

        if (!lost_)
        {
            const vk::Semaphore         sem = timeline_.get();
            const vk::SemaphoreWaitInfo info{ {}, sem, last_ticket };   // highest ticket ever handed out
            const auto wait = std::chrono::nanoseconds{ timeout_ }.count();
            if (const auto r = to_job_result(ctx_->device().waitSemaphores(info, static_cast<std::uint64_t>(wait))); !r)
                APP_LOG("[gpu-thread] {}: drain: {}", name_, vke::to_string(r.error()));
            collect();
        }

        // Whatever is still on the GPU now never finished (timeout or lost device)
        for (Slot& slot : slots_)
        {
            if (!slot.job) continue;
            finish(slot.job->ticket, slot.job->done, std::unexpected{ lost_ ? vke::JobError::DeviceLost : vke::JobError::Timeout });
            slot.job.reset();
            slot.keep.clear();   // lost device: nothing runs anymore. Timeout: we waited gpu_timeout, give up
            in_flight_.fetch_sub(1, std::memory_order_relaxed);
        }
        if (!lost_) state_.store(vke::GpuThreadState::Stopped, std::memory_order_relaxed);
    }

    /** Device lost is final: no more jobs, and the loop exits into drain(). */
    void GpuThread::lose_device()
    {
        if (lost_) return;
        lost_ = true;
        state_.store(vke::GpuThreadState::DeviceLost, std::memory_order_relaxed);
        vkl::println(stderr, "[gpu-thread] {}: device lost", name_);

        const owl::async::lock lock{ mutex_ };
        accepting_ = false;
    }

    /** Runs a done callback (if any) and counts the outcome; a throwing callback is logged, not fatal. */
    void GpuThread::finish(Ticket ticket, Done& done, std::expected<void, vke::JobError> result)
    {
        (result ? completed_ : failed_).fetch_add(1, std::memory_order_relaxed);
        if (!done) return;
        const owl::async::Busy busy{ detail::JobLabel<"the done of job ">{ ticket.value } };
        try
        {
            done(result);
        }
        catch (...)
        {
            APP_LOG("[gpu-thread] {}: done callback threw", name_);
        }
    }

    auto gpu_threads() -> std::vector<GpuThreadInfo>
    {
        const owl::async::lock lock{ registry().mutex };
        std::vector<GpuThreadInfo> out;
        out.reserve(registry().live.size());
        for (const GpuThread* t : registry().live) out.push_back(t->info());
        return out;
    }
}
