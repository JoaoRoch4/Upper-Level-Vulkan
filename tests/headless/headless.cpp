// Headless smoke test: no window, no SDL.
// Creates the GPU context, uploads a texture, then makes two deliberate mistakes
// and checks that the validation messenger catches each one by name.
#include <boost/ut.hpp>
#include <vkl/barrier.hpp>
#include <vkl/log.hpp>
#include "../common/validation_gate.hpp"
#include <vkl/blit.hpp>
#include <vkl/build.hpp>
#include <vkl/command_pool.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/gpu_thread.hpp>
#include <vkl/make.hpp>
#include <vkl/os_thread.hpp>
#include <vkl/cmd.hpp>
#include <vkl/texture_factory.hpp>
#include <vkl/vk_names.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <istream>
#include <stdexcept>
#include <thread>
#include <vector>
#include <cstdint>
#include <format>
#include <optional>
#include <expected>
#include <source_location>
#include <string_view>
#include <type_traits>

namespace
{
    using vkl::Access;
    using vkl::BufferUsage;
    using vkl::Layout;
    using vkl::ImageUsage;
    using vkl::Stage;

    constexpr std::uint32_t side = 64;

    /** 64x64 RGBA checkerboard generated entirely at compile time: 16 KB baked into the binary. */
    consteval auto make_checker() -> std::array<std::uint8_t, std::size_t{ side } * side * 4U>
    {
        std::array<std::uint8_t, std::size_t{ side } * side * 4U> px{};
        for (std::size_t y = 0; y < side; ++y)
        {
            for (std::size_t x = 0; x < side; ++x)
            {
                const bool         dark  = ((x / 8U) + (y / 8U)) % 2U == 0U;   // 8x8 squares
                const std::uint8_t value = dark ? std::uint8_t{ 40 } : std::uint8_t{ 220 };
                const std::size_t  i     = (y * side + x) * 4U;                // RGBA texel start
                px[i + 0] = value;
                px[i + 1] = value;
                px[i + 2] = value;
                px[i + 3] = 255;
            }
        }
        return px;
    }
    constexpr auto checker = make_checker();
    static_assert(checker[3] == 255 && checker[0] == 40, "first texel: opaque dark square");

    namespace ut = boost::ut;

    /**
     * One check. Prints [PASS]/[FAIL] like the log always did, and reports to
     * ut, which counts it in the current test case and, on a failure, prints
     * the file:line and, for a 'ut::that % a == b' condition, both values.
     */
    class Checker
    {
    public:
        template <typename Cond>
        void expect(const Cond& cond, std::string_view what, std::source_location where = std::source_location::current())
        {
            const bool ok = static_cast<bool>(cond);
            vkl::println("{} {}", ok ? "[PASS]" : "[FAIL]", what);
            if (!ok) ++failures_;
            ut::expect(cond, where) << what;
        }

        /** A check that can't run here; says so instead of passing or failing. */
        static void skip(std::string_view what, std::string_view why) { vkl::println("[SKIP] {} ({})", what, why); }

        [[nodiscard]] auto failures() const noexcept -> int { return failures_; }

    private:
        int failures_ = 0;
    };

    auto errors() -> std::uint32_t { return vkl::debug::stats().errors; }

    /**
     * GpuThread: 4 producer threads queue 32 jobs while the main thread
     * submits on the same queue through submit_now. Any missing lock shows up
     * as a threading error from the validation layer; any lost ticket hangs
     * the wait (ctest's timeout catches it).
     */
    auto run_gpu_thread(Checker& check) -> void
    {
        using namespace std::chrono_literals;
        const std::uint32_t before = errors();
        constexpr std::uint32_t jobs      = 32;
        constexpr std::uint32_t producers = 4;

        auto worker = vkl::GpuThread::create(vkl::global::gpu, { .name = "test-gpu-worker-1", .in_flight = 2 });
        auto out    = vkl::global::alloc->create_buffer({
            .size   = jobs * sizeof(std::uint32_t),
            .usage  = BufferUsage::eTransferDst,
            .memory = vke::Memory::Readback,
            .name   = "gpu thread output",
        });
        auto pool = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::OneShot);
        check.expect(worker.has_value() && out.has_value() && pool.has_value(), "gpu thread + readback buffer");
        if (!worker || !out || !pool) return;
        vkl::GpuThread& gpu = **worker;

        const auto names = vkl::gpu_threads();
        check.expect(names.size() == 1 && names.front().name == vkl::os::thread_name("test-gpu-worker-1")
                         && names.front().name.starts_with("vkl-"), "registry lists it: vkl- prefix, cut to the OS limit");

        // What the OS itself reports (debuggers and top read the same file): Linux only
        if (const std::filesystem::path comm = std::format("/proc/self/task/{}/comm", names.front().tid); std::filesystem::exists(comm))
        {
            std::string os_name;
            std::getline(std::ifstream{ comm } >> std::ws, os_name);
            check.expect(os_name == names.front().name, std::format("the kernel sees the thread as '{}'", os_name));
        }

        // Job i writes the value i+1 into word i, then makes the write visible to the host
        const vk::Buffer dst = (*out)->buffer();
        const auto fill = [dst](std::uint32_t i) {
            return [dst, i](vk::CommandBuffer cmd) {
                cmd.fillBuffer(dst, vk::DeviceSize{ i } * 4U, 4U, i + 1U);
                const vk::MemoryBarrier2 to_host{ Stage::type::eAllTransfer, Access::eCopyWrite,
                                                  Stage::type::eHost, Access::type::eHostRead };
                cmd.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(to_host));
            };
        };

        std::atomic<std::uint32_t> done_ok{ 0 };
        std::vector<vkl::Ticket>   tickets(jobs);
        {
            std::vector<std::jthread> threads;
            for (std::uint32_t p = 0; p < producers; ++p)
            {
                threads.emplace_back([&, p] {
                    for (std::uint32_t i = p; i < jobs; i += producers)
                    {
                        auto t = gpu.submit(fill(i), [&done_ok](std::expected<void, vke::JobError> r) {
                            if (r) done_ok.fetch_add(1);
                        });
                        if (t) tickets[i] = *t;
                    }
                });
            }
            // Meanwhile, the main thread uses the same queue from another pool
            for (int k = 0; k < 8; ++k) static_cast<void>((*pool)->submit_now([](vk::CommandBuffer) {}));
        }   // producers joined

        const vkl::Ticket last = *std::ranges::max_element(tickets);
        check.expect(last.value == jobs, "tickets are 1..32, none lost");
        check.expect(gpu.wait(last, 5s).has_value(), "wait(last ticket) returns");

        // The done callback of the last job may still be running on the worker: give it a moment
        for (int i = 0; i < 100 && done_ok.load() < jobs; ++i) std::this_thread::sleep_for(1ms);
        check.expect(done_ok.load() == jobs, "every done callback ran with success");

        std::array<std::uint32_t, jobs> words{};
        std::memcpy(words.data(), (*out)->mapped().data(), sizeof(words));
        bool all = true;
        for (std::uint32_t i = 0; i < jobs; ++i) all = all && words[i] == i + 1U;
        check.expect(all, "the GPU wrote what every job recorded");

        // A record function that throws: the job fails, the ticket still completes
        std::expected<void, vke::JobError> bad_result{};
        auto bad = gpu.submit([](vk::CommandBuffer) { throw std::runtime_error{ "boom" }; },
                              [&bad_result](std::expected<void, vke::JobError> r) { bad_result = r; });
        auto after = gpu.submit(fill(0));
        check.expect(bad && after && gpu.wait(*after, 5s).has_value(), "a throwing job doesn't stall later tickets");
        check.expect(gpu.finished(*bad), "the failed job's ticket was signaled anyway");
        for (int i = 0; i < 100 && bad_result.has_value(); ++i) std::this_thread::sleep_for(1ms);
        check.expect(!bad_result && bad_result.error() == vke::JobError::Record, "done got JobError::Record");

        // The last done callback runs on the worker's next pass: let it get there
        for (int i = 0; i < 100 && vkl::gpu_threads().front().completed < jobs + 1U; ++i) std::this_thread::sleep_for(1ms);
        const auto info = vkl::gpu_threads().front();
        check.expect(info.completed == jobs + 1U && info.failed == 1U, std::format(
            "stats: {} completed, {} failed, max {} us on the GPU", info.completed, info.failed, info.max_gpu.count()));

        // Destroy with jobs still queued: each gets a callback, none is forgotten
        std::atomic<std::uint32_t> answered{ 0 };
        for (std::uint32_t i = 0; i < 64; ++i)
            static_cast<void>(gpu.submit(fill(i % jobs), [&answered](auto) { answered.fetch_add(1); }));
        *worker = nullptr;
        check.expect(answered.load() == 64U, "destroyed with 64 queued: 64 callbacks (done or Stopped)");
        check.expect(vkl::gpu_threads().empty(), "registry empty after destruction");
        check.expect(ut::that % errors() == before, "gpu thread: zero validation errors (threading + sync)");
    }

    /** Tells the test when the last reference to it is gone. */
    class Probe final : public vkl::RefCounted<Probe>
    {
    public:
        explicit Probe(std::atomic<bool>& dead) noexcept : dead_{ dead } {}
        ~Probe() { dead_.store(true); }
        Probe(const Probe&) = delete;
        auto operator=(const Probe&) -> Probe& = delete;

    private:
        std::atomic<bool>& dead_;
    };

    template <typename Pred>
    auto eventually(Pred pred) -> bool   // polls up to 2 s: worker-side effects land on its next pass
    {
        using namespace std::chrono_literals;
        for (int i = 0; i < 2000 && !pred(); ++i) std::this_thread::sleep_for(1ms);
        return pred();
    }

    std::atomic<int> plain_ticks{ 0 };
    void plain_body() { plain_ticks.fetch_add(1); }   // a plain function: assign() takes it as void(*)()

    /** Cmd, CmdBuffer, keep(), assign(), RefSlot and the self-release path. */
    auto run_cmd_api(Checker& check) -> void
    {
        using namespace std::chrono_literals;
        const std::uint32_t before = errors();
        constexpr std::array<std::uint32_t, 8> data{ 1, 2, 3, 5, 8, 13, 21, 34 };

        auto device = vkl::global::alloc->create_buffer({ .size = sizeof(data),
            .usage = BufferUsage::eTransferSrc | BufferUsage::eTransferDst, .memory = vke::Memory::GpuOnly, .name = "cmd device" });
        auto back = vkl::global::alloc->create_buffer({ .size = sizeof(data),
            .usage = BufferUsage::eTransferDst, .memory = vke::Memory::Readback, .name = "cmd readback" });
        check.expect(device.has_value() && back.has_value(), "cmd api buffers");
        if (!device || !back) return;

        // ── CmdBuffer: no arguments, upload creates and keeps its own staging ──
        std::atomic<bool> probe_dead{ false };
        {
            vkl::CmdBuffer cmd;
            check.expect(cmd.status() == vk::Result::eSuccess, "CmdBuffer cmd; records on the global device");
            check.expect(cmd.upload(data, *device).has_value(), "cmd.upload(array, buffer)");
            cmd.copy(**device, **back);
            cmd.to_host();
            cmd.keep(vkl::make_ref<Probe>(probe_dead));
            vkl::Pending pending = std::move(cmd).submit();
            check.expect(!probe_dead.load(), "keep(): alive while the GPU may run");
            check.expect(pending.wait().has_value() && probe_dead.load(), "keep(): released after wait()");
        }
        std::array<std::uint32_t, 8> got{};
        std::memcpy(got.data(), (*back)->mapped().data(), sizeof(got));
        check.expect(got == data, "upload -> copy -> to_host round trip");

        {
            std::atomic<bool> dead{ false };
            {
                vkl::CmdBuffer cmd;
                cmd.fill(**back, 7U);
                cmd.keep(vkl::make_ref<Probe>(dead));
                auto pending = std::move(cmd).submit();
            }   // ~Pending waits
            check.expect(dead.load(), "Pending destructor waits and releases");
        }

        // ── assign(): a lambda, then a plain function; the old body is dropped ──
        auto worker = vkl::GpuThread::create(vkl::global::gpu, { .name = "body-test" });
        check.expect(worker.has_value(), "worker for assign()");
        if (!worker) return;
        std::atomic<int>  lambda_ticks{ 0 };
        std::atomic<bool> body_dead{ false };
        (*worker)->assign([&lambda_ticks, held = vkl::make_ref<Probe>(body_dead)](vkl::GpuThread&) { lambda_ticks.fetch_add(1); },
                          1ms);
        check.expect(eventually([&] { return lambda_ticks.load() >= 5; }), "assign(lambda): runs every period");
        (*worker)->assign(&plain_body, 1ms);
        check.expect(eventually([&] { return body_dead.load(); }), "assign(fn ptr): old body and its captures dropped");
        check.expect(eventually([] { return plain_ticks.load() >= 5; }), "assign(void(*)()): the new body runs");

        // A body that submits jobs to its own thread
        std::atomic<int> from_body{ 0 };
        const vk::Buffer target = (*back)->buffer();
        (*worker)->assign([&from_body, target](vkl::GpuThread& self) {
            static_cast<void>(self.submit([target](vkl::Cmd cmd) { cmd.fillBuffer(target, 0, 4, 9U); },
                                          [&from_body](auto r) { if (r) from_body.fetch_add(1); }));
        }, 1ms);
        check.expect(eventually([&] { return from_body.load() >= 3; }), "body submits to its own thread");
        (*worker)->clear_body();
        check.expect(eventually([&] { return !(*worker)->info().has_body; }), "clear_body()");

        // ── last reference dropped on the worker itself (inside a done callback) ──
        {
            vkl::ref_ptr<vkl::GpuThread> self_ref = *worker;   // copy for the callback
            static_cast<void>((*worker)->submit([](vkl::Cmd) {}, [held = std::move(self_ref)](auto) {}));
        }
        *worker = nullptr;   // now only the done callback (on the worker) owns it
        check.expect(eventually([] {
            const auto all = vkl::gpu_threads();
            return std::ranges::none_of(all, [](const vkl::GpuThreadInfo& t) { return t.name == vkl::os::thread_name("body-test"); });
        }), "last reference released on its own worker: destroyed, no deadlock");

        // ── global worker: replace while a job handle holds the old one ──
        auto previous = vkl::global::start_worker("global-1");   // name as its own argument
        check.expect(previous.has_value() && !*previous, "start_worker: installed, nothing before it");
        auto job = vkl::global::submit([target](vkl::Cmd cmd) { cmd.fillBuffer(target, 0, 4, 1U); });
        check.expect(job.has_value(), "global::submit: no thread argument");
        auto old = vkl::global::start_worker({ .name = "global-2" });   // old owner handed back
        check.expect(old.has_value() && *old && (*old)->info().name == "vkl-global-1", "exchange hands the old worker back");
        check.expect(job.has_value() && job->wait(2s).has_value(), "handle still waits on the replaced worker");
        *old = nullptr;
        job = std::unexpected{ vke::JobError::Stopped };   // drop the last reference to global-1
        auto taken = vkl::global::worker.take();
        check.expect(taken && !vkl::global::worker, "take(): ownership out, slot empty");
        taken = nullptr;
        check.expect(vkl::gpu_threads().empty(), "every worker gone");
        check.expect(ut::that % errors() == before, "cmd api: zero validation errors");
    }

    /** vram_unique_ptr and unique_thread_ptr: one owner, gone at the end of its scope. */
    auto run_unique(Checker& check) -> void
    {
        using namespace std::chrono_literals;
        const std::uint32_t before = errors();
        vkl::Allocator&     alloc  = *vkl::global::alloc;
        const std::uint32_t base   = alloc.allocation_count();   // VMA's own count: the GPU heap tracker

        // ── vram_unique_ptr: scope = lifetime, moves don't touch the counter ──
        {
            auto buffer = alloc.create_buffer_unique({ .size = 4096, .usage = BufferUsage::eTransferDst,
                                                       .memory = vke::Memory::GpuOnly, .name = "unique vram" });
            check.expect(buffer.has_value() && alloc.allocation_count() == base + 1, "create_buffer_unique: one VMA allocation");
            if (!buffer) return;
            vkl::vram_unique_ptr<vkl::GpuBuffer> moved = std::move(*buffer);
            check.expect(!*buffer && moved && moved->ref_count() == 1, "move: old owner empty, still exactly one reference");
        }
        check.expect(ut::that % alloc.allocation_count() == base, "end of scope: VMA allocation freed");

        // keep(unique): ownership goes to the command buffer, dies after the GPU is done
        {
            auto buffer = alloc.create_buffer_unique({ .size = 256, .usage = BufferUsage::eTransferDst,
                                                       .memory = vke::Memory::GpuOnly, .name = "unique kept" });
            if (!buffer) return;
            vkl::CmdBuffer cmd;
            cmd.fill(**buffer, 3U);
            cmd.keep(std::move(*buffer));
            auto pending = std::move(cmd).submit();
            check.expect(alloc.allocation_count() == base + 1, "keep(unique): alive while submitted");
            check.expect(pending.wait().has_value() && alloc.allocation_count() == base, "keep(unique): freed after wait()");
        }

        // share(): explicit hand-over to ref counting
        {
            auto image = alloc.create_image_unique({ .extent = { 8, 8 }, .format = vk::Format::eR8G8B8A8Unorm,
                                                     .usage = ImageUsage::eSampled, .name = "unique image" });
            if (!image) return;
            vkl::ref_ptr<vkl::GpuImage> shared = std::move(*image).share();
            vkl::ref_ptr<vkl::GpuImage> copy   = shared;
            check.expect(!*image && shared->ref_count() == 2, "share(): ref_ptr owners from here on");
        }
        check.expect(ut::that % alloc.allocation_count() == base, "shared image freed with its last ref_ptr");

        // ── unique_thread_ptr: observed by the registry, owned by one variable ──
        auto named = [](std::string_view n) {
            return std::ranges::any_of(vkl::gpu_threads(), [n](const vkl::GpuThreadInfo& t) { return t.name == vkl::os::thread_name(n); });
        };
        {
            auto thread = vkl::GpuThread::create_unique(vkl::global::gpu, "unique-thread");
            check.expect(thread.has_value() && named("unique-thread"), "unique_thread_ptr: listed by the registry");
            if (!thread) return;
            check.expect((*thread)->ref_count() == 1, "registry observes: it holds no reference");
            auto ticket = (*thread)->submit([](vkl::Cmd) {});
            check.expect(ticket && (*thread)->wait(*ticket, 2s).has_value(), "runs jobs like any GpuThread");
        }   // stop + join here, like std::jthread
        check.expect(!named("unique-thread"), "end of scope: stopped, joined, gone from the registry");

        // The owner reset from the thread's own body: no self-join, the reaper does it
        {
            auto thread = vkl::GpuThread::create_unique(vkl::global::gpu, { .name = "self-reset" });
            if (!thread) return;
            vkl::unique_thread_ptr owner = std::move(*thread);
            vkl::GpuThread*        raw   = owner.get();
            raw->assign([&owner](vkl::GpuThread&) { owner.reset(); }, 1ms);   // only the body touches 'owner' now
            check.expect(eventually([&] { return !named("self-reset"); }), "reset from its own body: destroyed, no deadlock");
        }
        check.expect(ut::that % errors() == before, "unique owners: zero validation errors");
    }

    struct FailingInfo {};
}

/** Fails like a driver out of memory would: make()'s error path, without hurting the real device. */
template <>
struct vkl::Create<FailingInfo>
{
    static constexpr std::string_view command = "vkCreateFence";
    static auto call(vk::Device, const FailingInfo&) { return vk::ResultValue<vk::UniqueFence>{ vk::Result::eErrorOutOfDeviceMemory, {} }; }
};

namespace
{
    /** First VKL_TRY keeps its value, the second returns the error: the 'return 1' is never reached. */
    auto try_twice(vk::Device device) -> std::expected<int, vk::Result>
    {
        VKL_TRY(auto fence, vkl::make(device, vk::FenceCreateInfo{}, "VKL_TRY fence"));
        static_cast<void>(fence);
        VKL_TRY(auto never, vkl::make(device, FailingInfo{}, "never created"));
        static_cast<void>(never);
        return 1;
    }

    /** make(): handle type from the Info, failure recorded at the caller's line, VKL_TRY propagation. */
    auto run_make(Checker& check) -> void
    {
        const vk::Device    device = vkl::global::gpu->device();
        const std::uint32_t before = errors();

        auto fence = vkl::make(device, vk::FenceCreateInfo{ vk::FenceCreateFlagBits::eSignaled }, "make test fence {}", 1);
        static_assert(std::is_same_v<decltype(fence)::value_type, vk::UniqueFence>, "the Info's type picks the handle");
        check.expect(fence.has_value() && device.getFenceStatus(**fence) == vk::Result::eSuccess, "make: signaled fence, owned by a Unique handle");

        const std::uint32_t line   = std::source_location::current().line() + 1;
        const auto          broken = vkl::make(device, FailingInfo{}, "never named");
        const auto          last   = vkl::detail::last_failure();
        check.expect(!broken && broken.error() == vk::Result::eErrorOutOfDeviceMemory, "make: the call's error comes back");
        check.expect(last.has_value() && last->command == "vkCreateFence" && last->where.line() == line
                         && std::string_view{ last->where.file_name() }.ends_with("headless.cpp"),
                     std::format("make: failure recorded at the caller's line ({}), C name from the type", line));

        const auto tried = try_twice(device);
        check.expect(!tried && tried.error() == vk::Result::eErrorOutOfDeviceMemory, "VKL_TRY: value kept, error returned to the caller");
        check.expect(ut::that % errors() == before, "make/VKL_TRY: zero validation errors");
    }

    /** TextureFactory, blit_fit, and two deliberate mistakes the validation layer must name. */
    auto run_textures(Checker& check) -> void
    {
        {
            auto textures = vkl::TextureFactory::create(vkl::global::alloc);
            check.expect(textures.has_value(), "texture factory");
            if (!textures) return;

            auto tex = textures->from_rgba(checker, { side, side }, vke::ColorSpace::Srgb, "checker");
            check.expect(tex.has_value(), "upload 64x64 checker to device memory");
            if (!tex) return;
            auto png = textures->load("test.png");   // copied next to the binary by CMake
            check.expect(png.has_value() && (*png)->extent().width == 256U, "decode test.png with stb and upload");

            check.expect(ut::that % errors() == 0U, "clean upload path: zero validation errors");
            check.expect((*tex)->state().current() == vke::Use::ShaderRead, "uploaded texture rests in ShaderRead");

            // blit_fit: 256x256 PNG into a 160x90 target = pillarbox, 90x90 at x=35
            constexpr vk::Extent2D target_size{ 160, 90 };
            static_assert(vkl::fit({ 256, 256 }, target_size) == vkl::Rect{ 35, 0, 90, 90 });

            auto target = vkl::global::alloc->create_image({
                .extent = target_size,
                .format = vk::Format::eR8G8B8A8Unorm,
                .usage  = ImageUsage::eTransferDst | ImageUsage::eSampled,
                .name   = "blit target",
            });
            auto blit_pool = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::OneShot);
            check.expect(png.has_value() && target.has_value() && blit_pool.has_value(), "blit target + pool");
            if (!png || !target || !blit_pool) return;

            // Barriers come from the image states; the target then goes to ShaderRead
            // through the same table (no hand-written Transition anywhere)
            bool read_again_recorded = true;
            const bool blitted = (*blit_pool)->submit_now([&](vk::CommandBuffer cmd) {
                vkl::blit_fit(cmd, (*png)->state(), (*target)->state());
                (*target)->state().use(cmd, vke::Use::ShaderRead);
                read_again_recorded = (*png)->state().use(cmd, vke::Use::ShaderRead);   // already there
            }).has_value();
            check.expect(blitted && errors() == 0, "blit_fit: clear + scaled blit, zero sync errors");
            check.expect((*png)->state().current() == vke::Use::ShaderRead, "blit_fit gives the source back as found");
            check.expect(!read_again_recorded, "read after read: use() records no barrier");

            auto pool    = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::OneShot);
            auto staging = vkl::global::alloc->create_buffer({
                .size   = checker.size(),
                .usage  = BufferUsage::eTransferSrc,
                .memory = vke::Memory::Upload,
                .name   = "hazard staging",
            });
            check.expect(pool.has_value() && staging.has_value(), "test pool + staging buffer");
            if (!pool || !staging) return;

            const bool validation = vkl::test::validation_checks();

            // ── mistake 1: claim the image is in TransferDst when it is really ShaderReadOnly ──
            const std::uint32_t before_layout = errors();
            static_cast<void>((*pool)->submit_now([&](vk::CommandBuffer cmd) {
                // Raw, untracked call: the only way left to write a wrong old layout
                vkl::transition(cmd, (*tex)->image(), *vkl::barrier(vke::Use::CopyDst, vke::Use::ShaderRead));
            }));
            if (validation) check.expect(errors() > before_layout, "wrong old layout is reported");
            else Checker::skip("wrong old layout is reported", "no validation layer under wine");

            // ── mistake 2: two copies into the same texels with no barrier between them ──
            const std::uint32_t before_hazard = errors();
            static_cast<void>((*pool)->submit_now([&](vk::CommandBuffer cmd) {
                (*tex)->state().use(cmd, vke::Use::CopyDst);   // correct barrier first
                const vk::BufferImageCopy region{ 0, 0, 0, vkl::color_layer, { 0, 0, 0 }, { side, side, 1 } };
                const vk::Buffer src = (*staging)->buffer();
                const vk::Image  dst = (*tex)->image();
                cmd.copyBufferToImage(src, dst, Layout::eCopyDst, region);
                cmd.copyBufferToImage(src, dst, Layout::eCopyDst, region);   // write-after-write
            }));
            if (validation) check.expect(errors() > before_hazard, "write-after-write hazard is reported (sync validation)");
            else Checker::skip("write-after-write hazard is reported", "no validation layer under wine");
        }   // texture, staging, pools and factory release their references here

    }

    /** DeletionQueue: immediate without a ring, deferred by frame fence with one, defer() outside the lock. */
    auto run_deletion(Checker& check) -> void
    {
        vkl::DeletionQueue& deletion = vkl::global::gpu->deletion();
        check.expect(ut::that % deletion.pending() == std::size_t{ 0 }, "no ring: released objects were destroyed immediately");

        {
            const std::uint32_t before_ring = errors();

            auto pool = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::PerFrame);
            check.expect(pool.has_value(), "per-frame pool");
            if (!pool) return;
            auto ring = vkl::FrameRing::create(*pool, 2);   // attaches: destruction is deferred from here on
            check.expect(ring.has_value(), "frame ring (2 in flight)");
            if (!ring) return;

            auto buffer = vkl::global::alloc->create_buffer({
                .size   = 256,
                .usage  = BufferUsage::eTransferDst,
                .memory = vke::Memory::Upload,
                .name   = "in-flight buffer",
            });
            check.expect(buffer.has_value(), "buffer used by frame 0");
            if (!buffer) return;

            // One frame of the loop: wait -> begin -> (record) -> submit, no swapchain
            const auto frame = [&ring](auto&& record) -> bool {
                if (!ring->wait()) return false;
                auto cmd = ring->begin();
                if (!cmd) return false;
                record(*cmd);
                return ring->submit().has_value();
            };

            // Frame 0 writes the buffer, then the last reference is dropped while the GPU may still run it
            check.expect(frame([&](vk::CommandBuffer cmd) {
                             cmd.fillBuffer((*buffer)->buffer(), 0, vk::WholeSize, 0xABCD1234U);
                         }),
                         "frame 0 submitted");
            *buffer = nullptr;   // last ref_ptr gone: before this change, vmaDestroyBuffer ran right here
            check.expect(ut::that % deletion.pending() == std::size_t{ 1 }, "released mid-flight: buffer waits in the queue");

            // Empty frames until the frame that could reference it has completed
            int frames_needed = 0;
            while (deletion.pending() > 0 && frames_needed < 4)
            {
                if (!frame([](vk::CommandBuffer) {})) break;
                ++frames_needed;
            }
            check.expect(ut::that % deletion.pending() == std::size_t{ 0 }, std::format("freed after {} more frame(s)", frames_needed));

            // defer(): an action that drops the last reference to a GPU object.
            // It must run after its frame, and outside the queue's lock: the
            // dropped buffer calls retire() on the same queue (a deadlock otherwise)
            auto kept = vkl::global::alloc->create_buffer({
                .size   = 256,
                .usage  = BufferUsage::eTransferDst,
                .memory = vke::Memory::Upload,
                .name   = "kept by action",
            });
            bool ran = false;
            check.expect(kept.has_value() && frame([&](vk::CommandBuffer cmd) {
                             cmd.fillBuffer((*kept)->buffer(), 0, vk::WholeSize, 0U);
                             deletion.defer([&ran, buffer = std::move(*kept)]() mutable {
                                 ran    = true;
                                 buffer = nullptr;   // retire() from inside an action
                             });
                         }),
                         "frame with a deferred action");
            check.expect(!ran, "deferred action waits for its frame");
            for (int i = 0; i < 4 && deletion.pending() > 0; ++i)
            {
                if (!frame([](vk::CommandBuffer) {})) break;
            }
            check.expect(ran && deletion.pending() == 0, "action ran, and its buffer was retired without deadlock");
            check.expect(ut::that % errors() == before_ring, "deferred destruction: zero validation errors");
        }   // ring destroyed: detaches and flushes

        check.expect(ut::that % deletion.pending() == std::size_t{ 0 }, "ring destroyed: queue empty, back to immediate mode");

    }

    /** Two rings (two windows): closing one keeps destruction deferred for the other. */
    auto run_two_rings(Checker& check) -> void
    {
        vkl::DeletionQueue& deletion = vkl::global::gpu->deletion();
        {
            // Two rings (two windows): closing one must not switch the queue back to
            // immediate mode while the other may still have the object in flight
            auto pool_a = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::PerFrame);
            auto pool_b = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::PerFrame);
            check.expect(pool_a.has_value() && pool_b.has_value(), "two per-frame pools");
            if (!pool_a || !pool_b) return;
            auto ring_a = std::make_optional(vkl::FrameRing::create(*pool_a, 2));
            auto ring_b = vkl::FrameRing::create(*pool_b, 2);
            check.expect(ring_a->has_value() && ring_b.has_value(), "two frame rings on one device");
            if (!ring_a->has_value() || !ring_b) return;

            auto shared = vkl::global::alloc->create_buffer({
                .size = 256, .usage = BufferUsage::eTransferDst, .memory = vke::Memory::Upload, .name = "shared" });
            check.expect(shared.has_value(), "buffer used by ring b");
            if (!shared) return;
            const auto frame_b = [&ring_b](auto&& record) -> bool {
                if (!ring_b->wait()) return false;
                auto cmd = ring_b->begin();
                if (!cmd) return false;
                record(*cmd);
                return ring_b->submit().has_value();
            };
            check.expect(frame_b([&](vk::CommandBuffer cmd) { cmd.fillBuffer((*shared)->buffer(), 0, vk::WholeSize, 1U); }),
                         "ring b frame submitted");
            *shared = nullptr;
            ring_a.reset();   // window a closes
            check.expect(ut::that % deletion.pending() == std::size_t{ 1 }, "one ring closed: the other still defers destruction");
            for (int i = 0; i < 4 && deletion.pending() > 0; ++i)
            {
                if (!frame_b([](vk::CommandBuffer) {})) break;
            }
            check.expect(ut::that % deletion.pending() == std::size_t{ 0 }, "freed by ring b's frames");
        }

    }

    /**
     * The GPU context is set up once; each part is a ut test case, so a
     * name on the command line runs only that part (vkl_headless make).
     * The device is destroyed last, outside the tests: anything that
     * leaked is reported by vkDestroyDevice as a validation error.
     */
    auto run(Checker& check) -> void
    {
        auto ctx = vkl::global::init(vkl::GpuFactory{}.app_name("vkl headless"));
        check.expect(ctx.has_value(), "GPU context + VMA allocator");
        if (!ctx)
        {
            vkl::println("       reason: {}", vke::to_string(ctx.error()));
            return;
        }

        using ut::operator""_test;
        "textures"_test       = [&] { run_textures(check); };
        "deletion queue"_test = [&] { run_deletion(check); };
        "two rings"_test      = [&] { run_two_rings(check); };
        "gpu thread"_test     = [&] { run_gpu_thread(check); };
        "cmd api"_test        = [&] { run_cmd_api(check); };
        "unique owners"_test  = [&] { run_unique(check); };
        "make"_test           = [&] { run_make(check); };

        const std::uint32_t before_teardown = errors();
        vkl::global::shutdown();
        check.expect(ut::that % errors() == before_teardown, "clean teardown: nothing outlived the device");
    }
}

auto main(int argc, const char** argv) -> int
{
    if constexpr (!vkl::build::debug)
    {
        vkl::println("headless test needs a Debug or RelWithDebInfo build (validation is compiled out)");
        return 0;
    }

    // One argument = a test name (or ut pattern): runs only that part, after the shared setup
    if (argc > 1) ut::cfg<ut::override> = { .filter = argv[1] };

    Checker check;
    run(check);

    const auto stats = vkl::debug::stats();
    vkl::println("\n{} failure(s) | validation messages: {} errors, {} warnings",
                 check.failures(), stats.errors, stats.warnings);
    const bool failed = ut::cfg<ut::override>.run({ .report_errors = true });   // ut's summary: test cases and asserts
    return failed || check.failures() != 0 ? 1 : 0;
}
