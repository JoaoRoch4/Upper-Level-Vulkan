#include <vkl/swapchain.hpp>
#include <vkl/diagnosis.hpp>
#include <vkl/debug.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <algorithm>
#include <array>
#include <limits>
#include <span>

namespace
{
    using vkl::Alpha;
    using vkl::ImageUsage;
    using Caps = vk::SurfaceCapabilitiesKHR;
    using Mode = vk::PresentModeKHR;

    constexpr auto max_u32 = std::numeric_limits<std::uint32_t>::max();

    constexpr auto to_vk(vke::PresentMode m) noexcept -> Mode
    {
        switch (m)
        {
            case vke::PresentMode::Fifo:      return Mode::eFifo;
            case vke::PresentMode::Mailbox:   return Mode::eMailbox;
            case vke::PresentMode::Immediate: return Mode::eImmediate;
        }
        std::unreachable();
    }

    /**
     * BGRA8 is what Wayland compositors scan out natively, RGBA8 what the
     * others have; otherwise take the first offered. sRGB formats encode what
     * a shader writes; UNORM ones are for shaders that write encoded colors.
     */
    constexpr auto pick_format(std::span<const vk::SurfaceFormatKHR> formats, bool encoded) -> vk::SurfaceFormatKHR
    {
        constexpr std::array linear_out{ vk::Format::eB8G8R8A8Srgb, vk::Format::eR8G8B8A8Srgb };
        constexpr std::array encoded_out{ vk::Format::eB8G8R8A8Unorm, vk::Format::eR8G8B8A8Unorm };
        for (const vk::Format wanted : encoded ? encoded_out : linear_out)
        {
            for (const vk::SurfaceFormatKHR& f : formats)
            {
                if (f.format == wanted && f.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) return f;
            }
        }
        return formats.front();
    }

    static_assert([] {
        // SurfaceFormatKHR has no setters: both offered, in the order a driver may list them.
        std::array<vk::SurfaceFormatKHR, 2> offered{};
        offered[0].format = vk::Format::eB8G8R8A8Unorm;
        offered[1].format = vk::Format::eB8G8R8A8Srgb;
        return pick_format(offered, false).format == vk::Format::eB8G8R8A8Srgb
            && pick_format(offered, true).format == vk::Format::eB8G8R8A8Unorm;
    }());

    /** Requested mode if available; FIFO is the only one the spec guarantees. */
    auto pick_mode(const std::vector<Mode>& modes, vke::PresentMode wanted) -> Mode
    {
        const Mode mode = to_vk(wanted);
        return std::ranges::contains(modes, mode) ? mode : Mode::eFifo;   // C++23
    }

    /**
     * X11/Win32 dictate the size via currentExtent.
     * Wayland reports UINT32_MAX: the app chooses, clamped to the allowed range.
     */
    constexpr auto pick_extent(const Caps& caps, vk::Extent2D wanted) noexcept -> vk::Extent2D
    {
        if (caps.currentExtent.width != max_u32) return caps.currentExtent;
        return { std::clamp(wanted.width, caps.minImageExtent.width, caps.maxImageExtent.width),
                 std::clamp(wanted.height, caps.minImageExtent.height, caps.maxImageExtent.height) };
    }

    /**
     * One above the minimum so the CPU rarely waits on the compositor;
     * max 0 means unlimited.
     */
    constexpr auto pick_image_count(const Caps& caps) noexcept -> std::uint32_t
    {
        const std::uint32_t wanted = caps.minImageCount + 1U;
        return caps.maxImageCount == 0U ? wanted : std::min(wanted, caps.maxImageCount);
    }

    /** First supported mode, in order of preference. */
    constexpr auto pick_alpha(const Caps& caps) noexcept -> Alpha
    {
        constexpr std::array order{ Alpha::eOpaque, Alpha::ePreMultiplied,
                                    Alpha::ePostMultiplied, Alpha::eInherit };
        for (const Alpha bit : order)
        {
            if (caps.supportedCompositeAlpha & bit) return bit;
        }
        return Alpha::eOpaque;
    }

    // ── compile-time tests ──
    // Returned-only structs have no setters:
    // an immediately-invoked constexpr lambda builds one anyway
    constexpr Caps wayland_caps = [] {
        Caps caps{};
        caps.minImageCount = 2;
        caps.maxImageCount = 0;   // 0 = no upper limit
        // Named type: '= { a, b }' is ambiguous
        // (Extent2D also assigns from the C VkExtent2D)
        caps.currentExtent           = vk::Extent2D{ max_u32, max_u32 };   // Wayland: "you choose"
        caps.minImageExtent          = vk::Extent2D{ 1, 1 };
        caps.maxImageExtent          = vk::Extent2D{ 4096, 4096 };
        caps.supportedCompositeAlpha = Alpha::ePreMultiplied;
        return caps;
    }();

    static_assert(pick_image_count(wayland_caps) == 3U);
    static_assert(pick_extent(wayland_caps, { 8000, 600 }).width == 4096U, "Wayland: app size is clamped");
    static_assert(pick_extent(wayland_caps, { 8000, 600 }).height == 600U);
    static_assert(pick_alpha(wayland_caps) == Alpha::ePreMultiplied);
}

namespace vkl
{
    Swapchain::Swapchain(Key, ref_ptr<GpuContext> ctx, const SwapchainDesc& desc) noexcept
        : ctx_{ std::move(ctx) }
        , surface_{ desc.surface }
        , mode_{ desc.mode }
        , encoded_{ desc.encoded }
        , swapchain_{}
        , format_{ vk::Format::eUndefined }
        , present_mode_{ Mode::eFifo }
        , extent_{}
        , states_{}
        , views_{}
        , present_ready_{}
    {
    }

    /** The GPU may still be presenting; handles are destroyed only after it goes idle. */
    Swapchain::~Swapchain()
    {
        if (failed(ctx_->wait_idle())) APP_LOG("[swap] waitIdle failed during destruction");
    }

    /** Checks the queue can present to this surface, then builds the first swapchain. */
    auto Swapchain::create(ref_ptr<GpuContext> ctx, const SwapchainDesc& desc)
        -> std::expected<ref_ptr<Swapchain>, vk::Result>
    {
        const auto [support_result, supported] = ctx->gpu().getSurfaceSupportKHR(ctx->queue_family(), desc.surface);
        if (failed(support_result)) return detail::fail(support_result, "vkGetPhysicalDeviceSurfaceSupportKHR");
        if (supported == vk::False) return std::unexpected{ vk::Result::eErrorIncompatibleDisplayKHR };

        auto swapchain = make_ref<Swapchain>(Key{}, std::move(ctx), desc);
        if (auto built = swapchain->build(desc.extent); !built) return std::unexpected{ built.error() };
        return swapchain;
    }

    /** Simple and safe: nothing in flight may still use the old images or semaphores. */
    auto Swapchain::recreate(vk::Extent2D extent) -> std::expected<void, vk::Result>
    {
        if (const vk::Result r = ctx_->wait_idle(); failed(r)) return detail::fail(r, "vkDeviceWaitIdle");
        return build(extent);
    }

    /** Same as recreate(extent), switching the present mode first (VSync on/off at runtime). */
    auto Swapchain::recreate(vk::Extent2D extent, vke::PresentMode mode) -> std::expected<void, vk::Result>
    {
        mode_ = mode;
        return recreate(extent);
    }

    /**
     * Queries the surface, creates the new swapchain passing the old one,
     * then rebuilds views and per-image semaphores.
     */
    auto Swapchain::build(vk::Extent2D requested) -> std::expected<void, vk::Result>
    {
        const vk::PhysicalDevice gpu    = ctx_->gpu();
        const vk::Device         device = ctx_->device();

        auto [caps_result, caps] = gpu.getSurfaceCapabilitiesKHR(surface_);
        if (failed(caps_result)) return detail::fail(caps_result, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");

        auto [fmt_result, formats] = gpu.getSurfaceFormatsKHR(surface_);
        if (failed(fmt_result)) return detail::fail(fmt_result, "vkGetPhysicalDeviceSurfaceFormatsKHR");
        if (formats.empty()) return std::unexpected{ vk::Result::eErrorFormatNotSupported };

        auto [mode_result, modes] = gpu.getSurfacePresentModesKHR(surface_);
        if (failed(mode_result)) return detail::fail(mode_result, "vkGetPhysicalDeviceSurfacePresentModesKHR");

        const vk::SurfaceFormatKHR format = pick_format(formats, encoded_);
        const vk::PresentModeKHR   mode   = pick_mode(modes, mode_);
        const vk::Extent2D         extent = pick_extent(caps, requested);
        if (extent.width == 0U || extent.height == 0U)   // minimized: caller retries on the next resize
            return std::unexpected{ vk::Result::eErrorOutOfDateKHR };

        const auto info = vk::SwapchainCreateInfoKHR{}
                              .setSurface(surface_)
                              .setMinImageCount(pick_image_count(caps))
                              .setImageFormat(format.format)
                              .setImageColorSpace(format.colorSpace)
                              .setImageExtent(extent)
                              .setImageArrayLayers(1)
                              // render into it, or blit a decoded video frame in
                              .setImageUsage(ImageUsage::eColorAttachment | ImageUsage::eTransferDst)
                              .setImageSharingMode(vk::SharingMode::eExclusive)        // one queue family only
                              .setPreTransform(caps.currentTransform)
                              .setCompositeAlpha(pick_alpha(caps))
                              .setPresentMode(mode)
                              .setClipped(vk::True)                                    // skip pixels hidden by other windows
                              .setOldSwapchain(swapchain_.get());                      // driver can reuse memory on resize

        auto [sc_result, new_swapchain] = device.createSwapchainKHRUnique(info);
        if (failed(sc_result)) return detail::fail(sc_result, "vkCreateSwapchainKHR");

        // Old views and semaphores belong to the old images: drop them before the old swapchain dies
        present_ready_.clear();
        views_.clear();
        swapchain_ = std::move(new_swapchain);   // the previous swapchain is destroyed here
        debug::name(device, *swapchain_, "swapchain {}x{}", extent.width, extent.height);

        auto [img_result, images] = device.getSwapchainImagesKHR(*swapchain_);
        if (failed(img_result)) return detail::fail(img_result, "vkGetSwapchainImagesKHR");
        states_.clear();
        states_.reserve(images.size());
        views_.reserve(images.size());
        present_ready_.reserve(images.size());
        for (std::uint32_t i = 0; const vk::Image image : images)
        {
            states_.emplace_back(image, extent, format.format, vke::Use::Undefined);

            const auto view_info = vk::ImageViewCreateInfo{}
                                       .setImage(image)
                                       .setViewType(vk::ImageViewType::e2D)
                                       .setFormat(format.format)
                                       .setSubresourceRange(vkl::color_range);
            auto [view_result, view] = device.createImageViewUnique(view_info);
            if (failed(view_result)) return detail::fail(view_result, "vkCreateImageView");

            auto [sem_result, semaphore] = device.createSemaphoreUnique({});
            if (failed(sem_result)) return detail::fail(sem_result, "vkCreateSemaphore");

            debug::name(device, image, "swapchain image {}", i);
            debug::name(device, *view, "swapchain view {}", i);
            debug::name(device, *semaphore, "present_ready {}", i);

            views_.push_back(std::move(view));
            present_ready_.push_back(std::move(semaphore));
            ++i;
        }

        format_       = format.format;
        present_mode_ = mode;
        extent_       = extent;
        APP_LOG("[swap] {}x{}, {} images, {}, {}", extent.width, extent.height, states_.size(),
                vk::to_string(format.format), vk::to_string(mode));
        return {};
    }

    /** Suboptimal still returns a usable index; present() will report it. */
    auto Swapchain::acquire(vk::Semaphore image_ready) -> std::expected<std::uint32_t, vke::SwapStatus>
    {
        const auto [result, index] = ctx_->device().acquireNextImageKHR(
            *swapchain_, std::numeric_limits<std::uint64_t>::max(), image_ready, vk::Fence{});

        switch (result)
        {
            case vk::Result::eSuccess:
            case vk::Result::eSuboptimalKHR:
                // The present engine hands the image back: whatever it held is gone
                states_.at(index).reset(vke::Use::Acquired);
                return index;
            case vk::Result::eErrorOutOfDateKHR: return std::unexpected{ vke::SwapStatus::OutOfDate };
            default:                             return std::unexpected{ vke::SwapStatus::Lost };
        }
    }

    /** Waits on this image's semaphore (signaled by your render submit) and hands it to the compositor. */
    auto Swapchain::present(GpuQueue& queue, std::uint32_t index) -> vke::SwapStatus
    {
        const vk::Semaphore    wait = *present_ready_.at(index);
        const vk::SwapchainKHR sc   = *swapchain_;
        const auto info = vk::PresentInfoKHR{}.setWaitSemaphores(wait).setSwapchains(sc).setImageIndices(index);

        switch (queue.present(info))
        {
            case vk::Result::eSuccess:           return vke::SwapStatus::Ok;
            case vk::Result::eSuboptimalKHR:     return vke::SwapStatus::Suboptimal;
            case vk::Result::eErrorOutOfDateKHR: return vke::SwapStatus::OutOfDate;
            default:                             return vke::SwapStatus::Lost;
        }
    }
}
