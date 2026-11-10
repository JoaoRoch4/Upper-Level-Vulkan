// The one file that includes FFmpeg (kept out of the unity build: C headers
// full of macros). Everything here fills FFmpeg's AVVulkanDeviceContext from
// what GpuContext already knows about the device.
#include <vkl/ffmpeg.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <array>
#include <bit>
#include <format>
#include <utility>

extern "C"
{
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vulkan.h>
#include <libavutil/version.h>
}

namespace vkl::ffmpeg
{
    namespace
    {
        auto error(int code, std::string_view what) -> Error
        {
            std::array<char, AV_ERROR_MAX_STRING_SIZE> text{};
            static_cast<void>(av_strerror(code, text.data(), text.size()));
            return Error{ code, std::format("{}: {}", what, text.data()) };
        }

        /** vkl's lock for the queue family FFmpeg is about to submit to. */
        auto queue_of(AVHWDeviceContext* device, std::uint32_t family) -> GpuQueue&
        {
            auto&     ctx   = *static_cast<GpuContext*>(device->user_opaque);   // set in create(); Device keeps it alive
            GpuQueue* video = ctx.video_queue();
            return video != nullptr && video->family() == family ? *video : ctx.queue();
        }

        // One queue per family in vkl, so 'index' is always 0
        void lock_queue(AVHWDeviceContext* device, std::uint32_t family, std::uint32_t /*index*/)
        {
            queue_of(device, family).acquire();
        }

        void unlock_queue(AVHWDeviceContext* device, std::uint32_t family, std::uint32_t /*index*/)
        {
            queue_of(device, family).release();
        }

        /** One AVVulkanDeviceQueueFamily: FFmpeg's C enums hold combined bits, so the flags are cast in. */
        auto family(std::uint32_t index, vk::QueueFlags flags, vk::VideoCodecOperationFlagsKHR codecs) -> AVVulkanDeviceQueueFamily
        {
            return AVVulkanDeviceQueueFamily{
                .idx        = static_cast<int>(index),
                .num        = 1,   // vkl creates one queue per family
                .flags      = static_cast<VkQueueFlagBits>(static_cast<VkQueueFlags>(flags)),
                .video_caps = static_cast<VkVideoCodecOperationFlagBitsKHR>(static_cast<VkVideoCodecOperationFlagsKHR>(codecs)),
            };
        }
    }

    Device::Device(ref_ptr<GpuContext> ctx, AVBufferRef* device) noexcept
        : ctx_{ std::move(ctx) }
        , device_{ device }
    {
    }

    Device::Device(Device&& other) noexcept
        : ctx_{ std::move(other.ctx_) }
        , device_{ std::exchange(other.device_, nullptr) }
    {
    }

    auto Device::operator=(Device&& other) noexcept -> Device&
    {
        if (this != &other)
        {
            av_buffer_unref(&device_);   // null-safe
            ctx_    = std::move(other.ctx_);
            device_ = std::exchange(other.device_, nullptr);
        }
        return *this;
    }

    /** FFmpeg's context goes first; ctx_ (the Vulkan device) only after it. */
    Device::~Device()
    {
        av_buffer_unref(&device_);
    }

    auto Device::create(ref_ptr<GpuContext> ctx) -> std::expected<Device, Error>
    {
        AVBufferRef* buffer = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_VULKAN);
        if (buffer == nullptr) return std::unexpected{ error(AVERROR(ENOMEM), "av_hwdevice_ctx_alloc") };
        GpuContext& gpu = *ctx;
        Device      device{ std::move(ctx), buffer };   // from here on the destructor releases it

        // A hardware device buffer's data IS its AVHWDeviceContext (FFmpeg's documented layout)
        auto* hw    = std::bit_cast<AVHWDeviceContext*>(buffer->data);
        auto* vkctx = static_cast<AVVulkanDeviceContext*>(hw->hwctx);
        hw->user_opaque = &gpu;   // read back by lock_queue: the Device's ref_ptr keeps it alive

        vkctx->get_proc_addr = vkGetInstanceProcAddr;   // volk's pointer, by value (its address is the variable's)
        vkctx->inst          = c(gpu.instance());
        vkctx->phys_dev      = c(gpu.gpu());
        vkctx->act_dev       = c(gpu.device());
        // The chain head is copied; its pNext still points into GpuContext, which outlives FFmpeg's context
        vkctx->device_features            = c(gpu.features());
        vkctx->enabled_inst_extensions    = gpu.instance_extensions().data();
        vkctx->nb_enabled_inst_extensions = static_cast<int>(gpu.instance_extensions().size());
        vkctx->enabled_dev_extensions     = gpu.device_extensions().data();
        vkctx->nb_enabled_dev_extensions  = static_cast<int>(gpu.device_extensions().size());

        // Preferred first: the graphics family (also compute and transfer), then the decode family
        const auto families = gpu.gpu().getQueueFamilyProperties();
        vkctx->qf[vkctx->nb_qf++] = family(gpu.queue_family(), families.at(gpu.queue_family()).queueFlags, {});
        if (const auto& video = gpu.setup().video_family; video && *video != gpu.queue_family())
            vkctx->qf[vkctx->nb_qf++] = family(*video, vk::QueueFlagBits::eVideoDecodeKHR, gpu.setup().video_codecs);

#if FF_API_VULKAN_SYNC_QUEUES
        // FFmpeg 9 deprecates these hooks for VK_KHR_internally_synchronized_queues, which drivers
        // don't ship yet. Without them FFmpeg would guard the queue with a mutex of its own, and
        // FFmpeg and vkl submitting from two threads would race on the same VkQueue.
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wdeprecated-declarations"
        vkctx->lock_queue   = lock_queue;
        vkctx->unlock_queue = unlock_queue;
    #pragma GCC diagnostic pop
#endif

        if (const int r = av_hwdevice_ctx_init(buffer); r < 0) return std::unexpected{ error(r, "av_hwdevice_ctx_init") };
        APP_LOG("[ffmpeg] Vulkan device shared: {} queue famil{}", vkctx->nb_qf, vkctx->nb_qf == 1 ? "y" : "ies");
        return device;
    }
}
