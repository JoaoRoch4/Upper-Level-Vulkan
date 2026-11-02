// Readable introspection with reflect-cpp: vkl's plain structs printed as JSON,
// field names and enum names included, without a single hand-written printer.
// reflect-cpp reads aggregate fields at compile time (structured bindings +
// source_location tricks), so a new field shows up here with no code change.
#include <vkl/blit.hpp>
#include <vkl/log.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/gpu_thread.hpp>
#include <rfl.hpp>
#include <rfl/json.hpp>
#include <chrono>
#include <string>

namespace
{
    using namespace std::chrono_literals;

    /**
     * GpuThreadInfo as reflect-cpp sees it. Durations become plain integers
     * (microseconds): JSON has no duration type, and the name says the unit.
     */
    struct ThreadView
    {
        std::string         name;
        int                 tid;
        vke::GpuThreadState state;   // printed by name ("idle"), not by number
        std::uint64_t       submitted;
        std::uint64_t       completed;
        std::uint64_t       failed;
        std::uint64_t       hangs;
        std::size_t         queued;
        std::uint32_t       in_flight;
        std::int64_t        last_gpu_us;
        std::int64_t        max_gpu_us;
        bool                has_body;
    };

    auto view(const vkl::GpuThreadInfo& t) -> ThreadView
    {
        return ThreadView{ t.name, t.tid, t.state, t.submitted, t.completed, t.failed, t.hangs, t.queued, t.in_flight,
                           t.last_gpu.count(), t.max_gpu.count(), t.has_body };
    }
}

auto main() -> int
{
    if (!vkl::global::init(vkl::GpuFactory{}.app_name("vkl reflect example"))) return 1;
    {
        // Something to look at: a worker that ran a few jobs
        auto worker = vkl::GpuThread::create(vkl::global::gpu, { .name = "reflect-demo" });
        if (!worker) return 1;
        std::optional<vkl::Ticket> last;
        for (int i = 0; i < 4; ++i)
            if (auto t = (*worker)->submit([](vkl::Cmd) {})) last = *t;
        if (last && !(*worker)->wait(*last, 2s)) return 1;

        // 1. A vkl struct as is: Rect is a plain aggregate
        vkl::println("blit rect   {}", rfl::json::write(vkl::fit({ 1920, 1080 }, { 1280, 1024 })));

        // 2. Debug counters
        vkl::println("validation  {}", rfl::json::write(vkl::debug::stats()));

        // 3. Every live GPU thread, pretty-printed
        std::vector<ThreadView> threads;
        for (const auto& t : vkl::gpu_threads()) threads.push_back(view(t));
        vkl::println("threads     {}", rfl::json::write(threads, rfl::json::pretty));

        // 4. The GPU heap: VMA's own JSON, parsed back into a generic tree and
        //    walked by key, so a test can check numbers instead of eyeballing text
        const std::string vma = vkl::global::alloc->stats_json(false);
        const auto parsed = rfl::json::read<rfl::Generic>(vma);
        if (!parsed) return 1;
        const auto total = parsed->to_object().and_then([](const auto& o) { return o.get("Total"); });
        vkl::println("gpu heap    {}", total ? rfl::json::write(*total) : std::string{ "(no Total)" });
    }
    vkl::global::shutdown();
    return 0;
}
