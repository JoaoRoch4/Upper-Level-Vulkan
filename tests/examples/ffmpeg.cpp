// Example: FFmpeg and vkl on one Vulkan device.
//
//   FFmpeg (libavutil)                        vkl
//   ──────────────────                        ───
//   AVHWDeviceContext = vkl's device          GpuFactory{}.video(true): decode queue when the GPU has one
//   av_hwframe_transfer_data: CPU -> VkImage  lock_queue -> GpuQueue's mutex (one lock for both)
//   AVVkFrame: image, layout, timeline sem    wait the semaphore, barrier from FFmpeg's layout, copy out
//
// What decoding would hand over is the same AVVkFrame; lavapipe has no video
// queue, so here FFmpeg uploads the frame itself (its transfer path) and vkl
// reads it back. A GpuThread submits on the same queue the whole time: without
// FFmpeg locking vkl's mutex, the validation layer reports a threading error.
#include <boost/ut.hpp>
#include <vkl/barrier.hpp>
#include <vkl/cmd.hpp>
#include <vkl/debug.hpp>
#include <vkl/ffmpeg.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/gpu_thread.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <optional>
#include <bit>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

extern "C"
{
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vulkan.h>
}

namespace
{
    namespace ut = boost::ut;
    using namespace std::chrono_literals;

    constexpr int side = 64;

    struct FrameFree
    {
        void operator()(AVFrame* f) const noexcept { av_frame_free(&f); }
    };
    struct BufferFree
    {
        void operator()(AVBufferRef* b) const noexcept { av_buffer_unref(&b); }
    };
    using Frame  = std::unique_ptr<AVFrame, FrameFree>;
    using Buffer = std::unique_ptr<AVBufferRef, BufferFree>;

    /** The texel FFmpeg is given at (x, y): position in red/green, a constant in blue. */
    constexpr auto texel(int x, int y, int channel) -> std::uint8_t
    {
        constexpr std::array<int, 4> base{ 0, 0, 0x5A, 0xFF };
        const int value = channel == 0 ? x * 4 : channel == 1 ? y * 4 : base.at(static_cast<std::size_t>(channel));
        return static_cast<std::uint8_t>(value);
    }
    static_assert(texel(63, 0, 0) == 252 && texel(0, 0, 3) == 255);

    /** An RGBA frames context of side x side on FFmpeg's (= vkl's) device. */
    auto make_frames(AVBufferRef* device) -> Buffer
    {
        Buffer frames{ av_hwframe_ctx_alloc(device) };
        if (!frames) return nullptr;
        auto* fc      = std::bit_cast<AVHWFramesContext*>(frames->data);   // a frames buffer's data IS the context
        fc->format    = AV_PIX_FMT_VULKAN;
        fc->sw_format = AV_PIX_FMT_RGBA;
        fc->width     = side;
        fc->height    = side;
        if (av_hwframe_ctx_init(frames.get()) < 0) return nullptr;
        return frames;
    }

    /** CPU frame -> FFmpeg's upload into a VkImage of its pool. */
    auto upload(AVBufferRef* frames, const AVFrame& cpu) -> Frame
    {
        Frame gpu{ av_frame_alloc() };
        if (!gpu || av_hwframe_get_buffer(frames, gpu.get(), 0) < 0) return nullptr;
        if (av_hwframe_transfer_data(gpu.get(), &cpu, 0) < 0) return nullptr;
        return gpu;
    }

    /**
     * Reads FFmpeg's image with vkl: lock the frame, wait for FFmpeg's last
     * submission on its timeline semaphore, barrier from the layout FFmpeg
     * left, copy out; then tell FFmpeg the new layout and access.
     */
    auto read_back(AVBufferRef* frames, AVFrame& gpu_frame) -> std::vector<std::byte>
    {
        auto* fc   = std::bit_cast<AVHWFramesContext*>(frames->data);
        auto* vkfc = static_cast<AVVulkanFramesContext*>(fc->hwctx);
        auto* vkf  = std::bit_cast<AVVkFrame*>(gpu_frame.data[0]);   // a Vulkan AVFrame's data[0] IS its AVVkFrame

        auto readback = vkl::global::alloc->create_buffer({ .size = side * side * 4, .usage = vkl::BufferUsage::eTransferDst,
                                                            .memory = vke::Memory::Readback, .name = "ffmpeg readback" });
        if (!readback) return {};

        vkfc->lock_frame(fc, vkf);
        const vk::Device         device = vkl::global::gpu->device();
        const vk::Semaphore      sem{ vkf->sem[0] };
        const vk::SemaphoreWaitInfo wait{ {}, sem, vkf->sem_value[0] };
        const bool               done   = device.waitSemaphores(wait, std::chrono::nanoseconds{ 2s }.count()) == vk::Result::eSuccess;

        vkl::CmdBuffer cmd;
        // FFmpeg's layout is whatever its last use left: a raw barrier from it, every earlier write made visible
        vkl::transition(cmd, vk::Image{ vkf->img[0] },
                        vkl::Transition{ .from       = static_cast<vk::ImageLayout>(vkf->layout[0]),
                                         .to         = vkl::Layout::eCopySrc,
                                         .src_stage  = vkl::Stage::eAll,
                                         .src_access = vk::AccessFlagBits2::eMemoryWrite,
                                         .dst_stage  = vkl::Stage::eCopy,
                                         .dst_access = vkl::Access::eCopyRead });
        cmd.copyImageToBuffer(vk::Image{ vkf->img[0] }, vkl::Layout::eCopySrc, (*readback)->buffer(),
                              vk::BufferImageCopy{ 0, 0, 0, vkl::color_layer, {}, { side, side, 1 } });
        cmd.to_host();
        const bool copied = std::move(cmd).run().has_value();
        vkf->layout[0] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;   // FFmpeg's next use starts from here
        vkf->access[0] = VK_ACCESS_2_TRANSFER_READ_BIT;
        vkfc->unlock_frame(fc, vkf);

        if (!done || !copied) return {};
        const auto mapped = (*readback)->mapped();
        return { mapped.begin(), mapped.end() };
    }

    void run()
    {
        using ut::operator""_test;
        using ut::that;
        const std::uint32_t before = vkl::debug::stats().errors;

        auto device = vkl::ffmpeg::Device::create(vkl::global::gpu);
        "FFmpeg takes vkl's device"_test = [&] {
            ut::expect(device.has_value()) << (device ? "" : device.error().message);
            if (!device) return;
            auto* hw    = std::bit_cast<AVHWDeviceContext*>(device->ref()->data);
            auto* vkctx = static_cast<AVVulkanDeviceContext*>(hw->hwctx);
            ut::expect(vk::Device{ vkctx->act_dev } == vkl::global::gpu->device()) << "the same VkDevice, not a second one";
            const int families = vkl::global::gpu->video_queue() != nullptr ? 2 : 1;
            ut::expect(that % vkctx->nb_qf == families) << "graphics family, plus decode when the GPU has one";
        };
        if (!device) return;

        Buffer frames = make_frames(device->ref());
        "frames context on the shared device"_test = [&] { ut::expect(frames != nullptr); };
        if (!frames) return;

        Frame cpu{ av_frame_alloc() };
        cpu->format = AV_PIX_FMT_RGBA;
        cpu->width  = side;
        cpu->height = side;
        static_cast<void>(av_frame_get_buffer(cpu.get(), 0));
        std::vector<std::byte> expected;
        for (int y = 0; y < side; ++y)
        {
            // linesize may be padded: one row at a time
            const auto row = std::span{ cpu->data[0], static_cast<std::size_t>(cpu->linesize[0]) * side }
                                 .subspan(static_cast<std::size_t>(y * cpu->linesize[0]), side * 4);
            for (int x = 0; x < side; ++x)
                for (int ch = 0; ch < 4; ++ch)
                {
                    row[static_cast<std::size_t>(x * 4 + ch)] = texel(x, y, ch);
                    expected.push_back(std::byte{ texel(x, y, ch) });
                }
        }

        "FFmpeg uploads, vkl reads the same texels"_test = [&] {
            Frame gpu = upload(frames.get(), *cpu);
            ut::expect(gpu != nullptr) << "av_hwframe_transfer_data on vkl's queue";
            if (!gpu) return;
            ut::expect(read_back(frames.get(), *gpu) == expected) << "FFmpeg's VkImage holds the frame";
        };

        "FFmpeg and a GpuThread submit at once"_test = [&] {
            auto worker = vkl::GpuThread::create(vkl::global::gpu, { .name = "ffmpeg-neighbor" });
            auto target = vkl::global::alloc->create_buffer({ .size = 4096, .usage = vkl::BufferUsage::eTransferDst,
                                                              .memory = vke::Memory::GpuOnly, .name = "neighbor fill" });
            ut::expect(worker.has_value() && target.has_value());
            if (!worker || !target) return;
            const vk::Buffer          buffer = (*target)->buffer();
            std::optional<vkl::Ticket> last;
            int                        uploads = 0;
            for (std::uint32_t i = 0; i < 40U; ++i)
            {
                // the worker's thread records and submits this job while FFmpeg submits its upload below
                auto ticket = (*worker)->submit([buffer, i](vkl::Cmd cmd) { cmd.fillBuffer(buffer, 0, vk::WholeSize, i); });
                if (ticket) last = *ticket;
                if (upload(frames.get(), *cpu)) ++uploads;
            }
            ut::expect(last.has_value() && (*worker)->wait(*last, 5s).has_value());
            ut::expect(that % uploads == 40) << "every FFmpeg upload went through";
        };

        "zero validation errors"_test = [&] { ut::expect(that % vkl::debug::stats().errors == before); };
    }
}

auto main() -> int
{
    if (!vkl::global::init(vkl::GpuFactory{}.app_name("vkl ffmpeg example").video(true)))
    {
        vkl::println(stderr, "no Vulkan 1.3 GPU");
        return 1;
    }
    run();   // FFmpeg's frames and device are gone before vkl's device
    vkl::global::shutdown();
    return ut::cfg<ut::override>.run({ .report_errors = true }) ? 1 : 0;
}
