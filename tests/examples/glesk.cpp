// glesk end to end on Mesa's llvmpipe (no window, no Vulkan):
//   context:  made without a display server, current for one scope, one thread at a time;
//   thread:   jobs in order, a value from work handed to done when the GPU is finished, objects held for later jobs;
//   errors:   a vkg error, an exception and a GL error each fail one job, and the thread goes on;
//   stopping: every accepted job is answered once, and everything it captured dies on the worker;
//   hang:     a job slower than gpu_timeout is reported, by the thread and by the stl's watchdog;
//   together: two threads and this one's context use vkg at the same time.
#include <glesk/glesk.hpp>
#include <vkl/log.hpp>
#include <vkl/os_thread.hpp>
#include <owl/async/registry.h>
#include <owl/async/watchdog.h>
#include <EGL/egl.h>
#include <atomic>
#include <algorithm>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using namespace std::chrono_literals;

    std::atomic<int> failures = 0;   // the done callbacks run on the workers

    void expect(bool ok, std::string_view what)
    {
        vkl::println("{} {}", ok ? "[PASS]" : "[FAIL]", what);
        if (!ok) ++failures;
    }

    template <typename T, typename E>
    auto ok(const std::expected<T, E>& result) -> bool
    {
        if (!result) vkl::println("{}", result.error().report());
        return result.has_value();
    }

    using Compute = vkg::pipeline<vkg::kind::compute>;

    // What vkc writes for a compute shader: its reflection in comments, then GLSL ES
    constexpr auto double_gles = R"(// vkg 1
// vkg stage compute
// vkg local_size 64 1 1
// vkg binding values storage_buffer 0 Values
#version 320 es
layout(local_size_x = 64) in;
layout(std430, binding = 0) buffer Values { uint v[]; } values;
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i < uint(values.v.length())) values.v[i] *= 2u;
}
)";

    // One triangle over the whole target, with a slow fragment shader. A draw, not a dispatch: llvmpipe runs
    // compute inside the call itself, and only rasterizes on its own threads, as a GPU would.
    constexpr auto cover_gles = R"(// vkg 1
// vkg stage vertex
#version 320 es
void main() { gl_Position = vec4(float(gl_VertexID & 1) * 4.0 - 1.0, float(gl_VertexID >> 1) * 4.0 - 1.0, 0.0, 1.0); }
)";
    constexpr auto slow_gles = R"(// vkg 1
// vkg stage fragment
#version 320 es
precision highp float;
layout(location = 0) out vec4 pixel;
void main()
{
    uint x = uint(gl_FragCoord.x) + uint(gl_FragCoord.y) * 256u;
    for (int n = 0; n < 2000; ++n) x = x * 1664525u + 1013904223u;
    pixel = vec4(float(x & 255u) / 255.0, 0.0, 0.0, 1.0);
}
)";

    auto make_pipeline(std::string text, std::string name) -> vkg::Result<Compute>
    {
        auto shader = vkg::shader<vkg::Stage::compute>::from_text(std::move(text), name);
        if (!shader) return std::unexpected{ shader.error() };
        return Compute::create({ .shader = *shader, .name = name });
    }

    auto make_buffer(std::uint32_t count) -> vkg::Result<vkg::Buffer>
    {
        std::vector<std::uint32_t> values(count);
        std::iota(values.begin(), values.end(), 1U);
        return vkg::Buffer::create({ .size = std::size_t{ count } * 4, .usage = vkg::Usage::storage, .data = std::as_bytes(std::span{ values }) });
    }

    /** Every value is (its place + 1) * times. */
    auto holds(const vkg::Buffer& buffer, std::uint32_t times) -> bool
    {
        const auto                 bytes = buffer.read();
        std::vector<std::uint32_t> values(bytes.size() / 4);
        std::memcpy(values.data(), bytes.data(), bytes.size());
        for (std::size_t i = 0; i < values.size(); ++i)
            if (values[i] != (i + 1) * times) return false;
        return !values.empty();
    }

    /** 1000 values doubled 'times' times on this thread's current context. */
    auto doubles(std::uint32_t times) -> bool
    {
        auto pipe   = make_pipeline(double_gles, "double");
        auto buffer = make_buffer(1000);
        if (!ok(pipe) || !ok(buffer)) return false;
        for (std::uint32_t i = 0; i < times; ++i)
            if (!ok(vkg::use(*pipe).bind("values", *buffer).dispatch(16))) return false;
        return holds(*buffer, 1U << times);
    }

    /** Notes which thread it was destroyed on. */
    struct Probe
    {
        std::shared_ptr<std::vector<std::uint64_t>> died_on;   // only the worker touches it until the join
        ~Probe() { died_on->push_back(vkl::os::current_thread_id()); }
    };

    void test_context()
    {
        auto context = glesk::Context::create();
        if (!ok(context))
        {
            expect(false, "a GLES 3.2 context without a window");
            return;
        }
        expect(eglGetCurrentContext() == EGL_NO_CONTEXT, "create() leaves nothing current on the caller");
        {
            const auto current = context->make_current();
            const EGLContext first = eglGetCurrentContext();
            expect(ok(current) && first != EGL_NO_CONTEXT && doubles(3), "current: vkg compute runs in it");

            // A context is one thread's: the driver refuses the second one, and that comes back as an error
            const auto kind = std::async(std::launch::async, [&context] {
                                  const auto taken = context->make_current();
                                  return taken ? std::optional<glesk::ErrorKind>{} : std::optional{ taken.error().kind };
                              }).get();
            expect(kind == glesk::ErrorKind::Current, "the same context on a second thread: refused");

            auto other = glesk::Context::create();
            expect(ok(other) && eglGetCurrentContext() == first, "making another context gives this one back");
            if (other)
            {
                const auto nested = other->make_current();
                expect(ok(nested) && eglGetCurrentContext() != first && doubles(1), "nested: the inner context is current");
            }
            expect(eglGetCurrentContext() == first, "the outer one is back (as Qt's would be), and its neighbour's end didn't harm it");
            expect(doubles(2), "and still computes");
        }
        expect(eglGetCurrentContext() == EGL_NO_CONTEXT, "end of scope: nothing current");
        const glesk::Context moved = std::move(*context);
        expect(ok(moved.make_current()), "a moved context works");
    }

    void test_jobs()
    {
        auto made = glesk::GpuThread::create({ .name = "jobs" });
        if (!ok(made))
        {
            expect(false, "GpuThread::create");
            return;
        }
        glesk::GpuThread& gpu = **made;

        // The pipeline and the buffer stay on the worker; the jobs reach them through plain pointers
        Compute*     doubling = nullptr;
        vkg::Buffer* values   = nullptr;
        auto setup = gpu.submit([&](glesk::Worker& worker) -> vkg::Result<void> {
            auto pipe = make_pipeline(double_gles, "double");
            if (!pipe) return std::unexpected{ pipe.error() };
            auto buffer = make_buffer(1000);
            if (!buffer) return std::unexpected{ buffer.error() };
            doubling = &worker.hold(std::move(*pipe));
            values   = &worker.hold(std::move(*buffer));
            return {};
        });
        expect(ok(setup) && ok(gpu.wait(*setup, 10s)) && doubling != nullptr, "hold(): a pipeline kept for later jobs");
        if (doubling == nullptr) return;

        std::vector<int> order;
        for (int i = 0; i < 20; ++i)
            static_cast<void>(gpu.submit([&] { return vkg::use(*doubling).bind("values", *values).dispatch(16); },
                                         [&order, i](glesk::Result<void> r) { if (r) order.push_back(i); }));
        bool right = false;
        auto check = gpu.submit([] {}, [&](glesk::Result<void> r) { right = r && holds(*values, 1U << 20U); });
        expect(ok(check) && ok(gpu.wait(*check, 10s)) && right, "20 jobs, each on the previous one's output: x 2^20");
        std::vector<int> expected(20);
        std::iota(expected.begin(), expected.end(), 0);
        expect(order == expected, "every done ran once, in order");

        // A move-only GL object from work to done
        bool handed = false;
        auto value  = gpu.submit(
            [&]() -> vkg::Result<vkg::Buffer> {
                auto buffer = make_buffer(256);
                if (!buffer) return buffer;
                if (auto ran = vkg::use(*doubling).bind("values", *buffer).dispatch(4); !ran) return std::unexpected{ ran.error() };
                return buffer;
            },
            [&handed](glesk::Result<vkg::Buffer> buffer) { handed = buffer && holds(*buffer, 2); });
        expect(ok(value) && ok(gpu.wait(*value, 10s)) && handed, "a buffer returned by work reaches done, finished");

        int  answer = 0;
        auto plain  = gpu.submit([] { return 42; }, [&answer](glesk::Result<int> r) { answer = r.value_or(0); });
        expect(ok(plain) && ok(gpu.wait(*plain, 10s)) && answer == 42, "a plain value too");

        std::optional<glesk::ErrorKind> inside;
        auto self = gpu.submit([&] {
            const auto waited = gpu.wait(glesk::Ticket{ 1000 }, 1h);
            if (!waited) inside = waited.error().kind;
        });
        expect(ok(self) && ok(gpu.wait(*self, 10s)) && inside == glesk::ErrorKind::WrongThread, "wait() inside a job: refused, not a deadlock");
        const auto never = gpu.wait(glesk::Ticket{ 1000 }, 20ms);
        expect(!never && never.error().kind == glesk::ErrorKind::Timeout, "wait() for a job that doesn't exist: Timeout");

        const auto info = gpu.info();
        expect(info.name == "jobs-owl" && info.submitted == 25 && info.finished == 25 && info.failed == 0 && info.in_flight == 0, "info(): 25 jobs, none failed");
    }

    void test_errors()
    {
        std::vector<std::string> told;   // by the worker; read after a wait
        auto made = glesk::GpuThread::create({ .name = "errors",
                                               .context = { .debug = true, .on_message = [&told](const glesk::Message& m) {
                                                               told.push_back(std::string{ m.thread } + " " + std::string{ m.type } + " " + std::string{ m.text });
                                                           } } });
        if (!ok(made))
        {
            expect(false, "GpuThread::create");
            return;
        }
        glesk::GpuThread&         gpu = **made;
        std::vector<glesk::Error> errors;
        const auto                note = [&errors](glesk::Result<void> r) { if (!r) errors.push_back(r.error()); };

        static_cast<void>(gpu.submit([]() -> vkg::Result<void> {
            auto none = vkg::Buffer::create({ .size = 0 });
            if (!none) return std::unexpected{ none.error() };
            return {};
        }, note));
        static_cast<void>(gpu.submit([] { throw std::runtime_error{ "boom" }; }, note));
        static_cast<void>(gpu.submit([] { glEnable(0xBAD); }, note));   // GL's own function: glesk.hpp brings GLES
        bool fine = false;
        auto last = gpu.submit([] { return doubles(2); }, [&fine](glesk::Result<bool> r) { fine = r.value_or(false); });
        expect(ok(last) && ok(gpu.wait(*last, 10s)) && fine, "after three failed jobs the thread still computes, with no error inherited");
        expect(errors.size() == 3, "each failed job told its own done");
        if (errors.size() == 3)
        {
            expect(errors[0].kind == glesk::ErrorKind::Job && errors[0].output.contains("Buffer of 0 bytes"), "a vkg error: Job, with vkg's report");
            expect(errors[1].kind == glesk::ErrorKind::Threw && errors[1].message == "boom", "an exception: Threw, with its text");
            expect(errors[2].kind == glesk::ErrorKind::GlError && errors[2].message == "GL_INVALID_ENUM" && !errors[2].output.empty(),
                   "a GL error nobody checked: GlError, with the driver's words");
            vkl::println("       {}", errors[2].output);
        }
        const auto heard = [&told](std::string_view start) {
            return std::ranges::any_of(told, [start](const std::string& line) { return line.starts_with(start); });
        };
        expect(heard("errors-owl error "), "on_message: the driver's message, with the thread's name");

        auto silent = gpu.submit([] { throw std::runtime_error{ "unheard" }; });
        auto thrower = gpu.submit([] {}, [](glesk::Result<void>) { throw std::runtime_error{ "in done" }; });
        expect(ok(silent) && ok(thrower) && ok(gpu.wait(*thrower, 10s)) && heard("errors-owl job ") && heard("errors-owl done "),
               "a failure with no done, and a done that throws: told to on_message");
        expect(gpu.info().failed == 4, "info(): 4 failed");
    }

    void test_stop()
    {
        const auto               died = std::make_shared<std::vector<std::uint64_t>>();
        std::vector<int>         ran;
        std::vector<int>         stopped;
        std::uint64_t            worker = 0;
        bool                     late_refused = false;
        std::promise<void>       started;
        std::promise<void>       release;
        {
            auto made = glesk::GpuThread::create({ .name = "stop" });
            if (!ok(made))
            {
                expect(false, "GpuThread::create");
                return;
            }
            glesk::GpuThread& gpu = **made;
            for (int i = 0; i < 6; ++i)
            {
                static_cast<void>(gpu.submit(
                    [&, i, probe = std::make_shared<Probe>(died)](glesk::Worker& w) {
                        if (i > 0) return;
                        w.hold(Compute{ *make_pipeline(double_gles, "held") });   // deleted at the end, with the context current
                        started.set_value();
                        release.get_future().wait();   // the destructor below arrives while this job runs
                    },
                    [&, i](glesk::Result<void> r) {
                        if (r) ran.push_back(i);
                        else if (r.error().kind == glesk::ErrorKind::Stopped) stopped.push_back(i);
                        if (i == 5) late_refused = !gpu.submit([] {});
                    }));
            }
            started.get_future().wait();
            worker = gpu.info().tid;
            const auto known = owl::async::threads();
            expect(std::ranges::any_of(known, [worker](const owl::async::ThreadInfo& t) { return t.name == "stop" && static_cast<std::uint64_t>(t.id) == worker && t.busy && t.what == "job 1"; }),
                   "the stl's registry has the thread, at its job");
            // Released a little after the destructor below has asked the worker to stop
            const auto later = std::async(std::launch::async, [&release] {
                std::this_thread::sleep_for(100ms);
                release.set_value();
            });
            made->reset();
        }
        expect(ran == std::vector{ 0 } && stopped == std::vector{ 1, 2, 3, 4, 5 }, "stopping: the running job finishes, the queued ones get Stopped, in order");
        expect(died->size() == 6 && std::ranges::all_of(*died, [worker](std::uint64_t t) { return t == worker; }), "every capture died on the worker");
        expect(late_refused, "a job submitted while stopping: refused");
    }

    void test_hang()
    {
        std::mutex               said_mutex;
        std::vector<std::string> said;   // "<thread>: <what>", written on the watchdog's thread
        const auto               listener = [&](const owl::async::Report& report) {
            const std::scoped_lock lock{ said_mutex };
            if (report.what == owl::async::Report::What::kStalled) said.push_back(report.thread.name + ": " + report.thread.what);
        };
        owl::async::Watchdog watchdog{ owl::async::Watchdog::Listener::ref(listener), 1ms };
        auto made = glesk::GpuThread::create({ .name = "slow", .gpu_timeout = 1ms, .context = { .on_message = [](const glesk::Message&) {} } });
        if (!ok(made))
        {
            expect(false, "GpuThread::create");
            return;
        }
        glesk::GpuThread& gpu   = **made;
        bool              fine  = false;
        auto              ticket = gpu.submit(
            [](glesk::Worker& w) -> vkg::Result<void> {
                auto vertex   = vkg::shader<vkg::Stage::vertex>::from_text(cover_gles, "cover");
                auto fragment = vkg::shader<vkg::Stage::fragment>::from_text(slow_gles, "slow");
                auto color    = vkg::Texture::create({ .width = 256, .height = 256 });
                if (!vertex) return std::unexpected{ vertex.error() };
                if (!fragment) return std::unexpected{ fragment.error() };
                if (!color) return std::unexpected{ color.error() };
                auto target = vkg::Target::create(w.hold(std::move(*color)));
                auto draw   = vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *vertex, .fragment = *fragment });
                if (!target) return std::unexpected{ target.error() };
                if (!draw) return std::unexpected{ draw.error() };
                return vkg::use(w.hold(std::move(*draw))).into(w.hold(std::move(*target))).draw(3);
            },
            [&fine](glesk::Result<void> r) { fine = ok(r); });
        expect(ok(ticket) && ok(gpu.wait(*ticket, 50s)) && fine, "a job slower than gpu_timeout still finishes");
        const auto info = gpu.info();
        expect(info.hangs == 1, "and is reported once as a hang");
        watchdog.stop();
        expect(std::ranges::count(said, "slow: job 1 on the GPU") == 1, "the stl's watchdog names the thread and the job, once");
        vkl::println("       on the GPU for {}", info.max_gpu);
    }

    void test_together()
    {
        auto a = glesk::GpuThread::create({ .name = "a" });
        auto b = glesk::GpuThread::create({ .name = "b" });
        auto c = glesk::Context::create();
        if (!ok(a) || !ok(b) || !ok(c))
        {
            expect(false, "two threads and a context");
            return;
        }
        const auto       here = c->make_current();
        std::atomic<int> good = 0;
        glesk::Ticket    last_a{};
        glesk::Ticket    last_b{};
        const auto       count = [&good](glesk::Result<bool> r) { good += r.value_or(false) ? 1 : 0; };
        const auto       work  = [] { return doubles(4) && vkg::supports(vkg::Format::rgba8); };
        for (int i = 0; i < 10; ++i)
        {
            last_a = (*a)->submit(work, count).value();
            last_b = (*b)->submit(work, count).value();
            // What Qt's render thread does in the app: loads vkg again while the workers use it
            const auto loaded = vkg::init(eglGetProcAddress);
            if (loaded && ok(here) && work()) ++good;
        }
        expect(ok((*a)->wait(last_a, 30s)) && ok((*b)->wait(last_b, 30s)) && good == 30, "two workers and this thread at once, vkg::init included: 30 right answers");
    }
}

auto main() -> int
{
    if (const auto context = glesk::Context::create(); !context && context.error().kind != glesk::ErrorKind::Functions)
    {
        vkl::println("{}[SKIP] everything: no GLES 3.2 here", context.error().report());
        return 0;
    }
    test_context();
    test_jobs();
    test_errors();
    test_stop();
    test_hang();
    test_together();
    vkl::println("{} failures", failures.load());
    return failures == 0 ? 0 : 1;
}
