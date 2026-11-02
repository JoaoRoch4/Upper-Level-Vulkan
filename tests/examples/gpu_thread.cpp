// Example: upload data to device memory from a worker thread, read it back,
// and release every temporary buffer at the moment the GPU is done with it.
//
//   main thread                 worker "uploader"               GPU
//   ───────────                 ─────────────────               ───
//   fill staging (CPU)
//   submit(upload) ──ticket 1──► record copy staging->device ──► copy
//   submit(readback) ─ticket 2─► record copy device->readback ─► waits ticket 1, copy
//   wait(ticket 2) ◄──────────────────────────────────────────── signals 2
//                               done(1): staging released
#include <vkl/gpu_global.hpp>
#include <vkl/log.hpp>
#include <vkl/gpu_thread.hpp>
#include <vkl/vk_names.hpp>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>

namespace
{
    using vkl::Access;
    using vkl::BufferUsage;
    using vkl::Stage;
    using namespace std::chrono_literals;

    constexpr std::uint32_t count = 1024;
    constexpr vk::DeviceSize bytes = count * sizeof(std::uint32_t);

    /** Squares 0..1023, computed at compile time: the expected result is known before running. */
    consteval auto make_squares() -> std::array<std::uint32_t, count>
    {
        std::array<std::uint32_t, count> v{};
        for (std::uint32_t i = 0; i < count; ++i) v[i] = i * i;
        return v;
    }
    constexpr auto squares = make_squares();
    static_assert(squares[1023] == 1046529U);

    /** Prints the error and turns it into the exit code. */
    template <typename T, typename E>
    auto must(std::expected<T, E> value, std::string_view what) -> T
    {
        if (!value)
        {
            vkl::println(stderr, "{} failed", what);
            std::exit(1);
        }
        return std::move(*value);
    }

    auto run() -> int
    {
        auto& alloc = vkl::global::alloc;

        // ── 1. buffers: staging (CPU writes), device (fast, GPU only), readback (CPU reads) ──
        auto staging  = must(alloc->create_buffer({ .size = bytes, .usage = BufferUsage::eTransferSrc,
                                                    .memory = vke::Memory::Upload, .name = "staging" }), "staging");
        auto device   = must(alloc->create_buffer({ .size = bytes,
                                                    .usage = BufferUsage::eTransferSrc | BufferUsage::eTransferDst,
                                                    .memory = vke::Memory::GpuOnly, .name = "device data" }), "device");
        auto readback = must(alloc->create_buffer({ .size = bytes, .usage = BufferUsage::eTransferDst,
                                                    .memory = vke::Memory::Readback, .name = "readback" }), "readback");

        // The CPU part of an upload happens before the job: the record lambda only records
        std::memcpy(staging->mapped().data(), squares.data(), bytes);

        // ── 2. the worker: its own pool, 2 command buffers in flight ──
        auto worker = must(vkl::GpuThread::create(vkl::global::gpu, { .name = "uploader" }), "worker");

        // ── 3. job 1: staging -> device ──
        // record takes raw handles (it runs once, before the GPU starts);
        // done owns the staging ref_ptr: the buffer dies right after the GPU used it
        const vk::Buffer src = staging->buffer();
        const vk::Buffer dst = device->buffer();
        auto upload = worker->submit(
            [src, dst](vk::CommandBuffer cmd) { cmd.copyBuffer(src, dst, vk::BufferCopy{ 0, 0, bytes }); },
            [staging = std::move(staging)](std::expected<void, vke::JobError> r) mutable {
                vkl::println("[done 1] upload {}, staging released", r ? "ok" : vke::to_string(r.error()));
                staging = nullptr;   // last reference: retired here, on the worker thread
            });

        // ── 4. job 2: device -> readback ──
        // No barrier against job 1: the thread waits on the previous ticket (eAll),
        // so job 2 already sees job 1's writes. The barrier below is only for the
        // CPU: GPU writes become visible to the host side.
        const vk::Buffer back = readback->buffer();
        auto download = worker->submit([dst, back](vk::CommandBuffer cmd) {
            cmd.copyBuffer(dst, back, vk::BufferCopy{ 0, 0, bytes });
            const vk::MemoryBarrier2 to_host{ Stage::eCopy, Access::eCopyWrite,
                                              Stage::type::eHost, Access::type::eHostRead };
            cmd.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(to_host));
        });

        if (!upload || !download)
        {
            vkl::println(stderr, "submit refused");
            return 1;
        }
        vkl::println("tickets: upload {}, readback {}", upload->value, download->value);

        // ── 5. the main thread was free all this time; now it needs the result ──
        if (auto waited = worker->wait(*download, 2s); !waited)
        {
            vkl::println(stderr, "wait: {}", vke::to_string(waited.error()));
            return 1;
        }

        std::array<std::uint32_t, count> result{};
        std::memcpy(result.data(), readback->mapped().data(), bytes);
        const bool same = result == squares;
        vkl::println("readback {}: result[1023] = {}", same ? "matches" : "DIFFERS", result[1023]);

        const vkl::GpuThreadInfo info = worker->info();
        vkl::println("{}: {} submitted, max {} us on the GPU", info.name, info.submitted, info.max_gpu.count());
        return same ? 0 : 1;
    }   // worker destroyed first (declared last): joins, then the buffers go
}

auto main() -> int
{
    if (!vkl::global::init(vkl::GpuFactory{}.app_name("vkl gpu thread example")))
    {
        vkl::println(stderr, "no Vulkan 1.3 GPU");
        return 1;
    }
    const int code = run();
    vkl::global::shutdown();   // every GPU object above is already gone
    return code;
}
