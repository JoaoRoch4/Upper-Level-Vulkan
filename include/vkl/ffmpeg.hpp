#pragma once
#include "gpu_factory.hpp"
#include "ref_ptr.hpp"
#include <expected>
#include <string>

// FFmpeg on vkl's device (feature "video": python build.py --features video).
// No FFmpeg header here: the C types stay in src/ffmpeg.cpp and in code that
// includes libavutil itself.
struct AVBufferRef;

namespace vkl::ffmpeg
{
    /** An FFmpeg call that failed: its AVERROR code and what av_strerror says. */
    struct Error
    {
        int         code;
        std::string message;
    };

    /**
     * FFmpeg's Vulkan device (AV_HWDEVICE_TYPE_VULKAN) made of vkl's own
     * instance, device and queues: what FFmpeg decodes or uploads is a VkImage
     * on the same device, with no copy and no second device.
     *
     * FFmpeg is told exactly what the device has (GpuContext::setup()): the
     * extensions, the feature chain, the graphics family and, with
     * GpuFactory::video, the decode family. Every FFmpeg submission locks
     * vkl's GpuQueue, so FFmpeg and vkl can submit from different threads.
     *
     *     auto dev = vkl::ffmpeg::Device::create(vkl::global::gpu);
     *     codec_ctx->hw_device_ctx = av_buffer_ref(dev->ref());
     */
    class Device
    {
    public:
        [[nodiscard]] static auto create(ref_ptr<GpuContext> ctx) -> std::expected<Device, Error>;

        Device(Device&& other) noexcept;
        auto operator=(Device&& other) noexcept -> Device&;
        Device(const Device&) = delete;
        auto operator=(const Device&) -> Device& = delete;
        ~Device();

        /** The AVHWDeviceContext, borrowed: av_buffer_ref() it for AVCodecContext::hw_device_ctx. */
        [[nodiscard]] auto ref() const noexcept -> AVBufferRef* { return device_; }
        [[nodiscard]] auto context() const noexcept -> const ref_ptr<GpuContext>& { return ctx_; }

    private:
        Device(ref_ptr<GpuContext> ctx, AVBufferRef* device) noexcept;

        ref_ptr<GpuContext> ctx_;      // first: the Vulkan device outlives FFmpeg's context
        AVBufferRef*        device_;   // owned: av_buffer_unref in the destructor
    };
}
