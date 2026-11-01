#include "gpu_factory.hpp"
#include "loader.hpp"
#include "log.hpp"
#include <algorithm>
#include <array>
#include <optional>

namespace
{
    constexpr std::string_view validation_layer = "VK_LAYER_KHRONOS_validation";

    /** Effective API version: highest enum value the reported version covers. */
    constexpr auto to_api(std::uint32_t version) noexcept -> std::optional<vke::Api>
    {
        if (VK_API_VERSION_MAJOR(version) > 1) return vke::Api::v1_4;   // future-proof: newest we know
        switch (VK_API_VERSION_MINOR(version))
        {
            case 0: case 1: return std::nullopt;                         // too old for this engine
            case 2:         return vke::Api::v1_2;
            case 3:         return vke::Api::v1_3;
            default:        return vke::Api::v1_4;
        }
    }

    /** Maps the PCI vendor ID; unknown IDs fall back instead of creating an invalid enum. */
    constexpr auto to_vendor(std::uint32_t id) noexcept -> vke::Vendor
    {
        switch (id)
        {
            case 0x1002: return vke::Vendor::Amd;
            case 0x10DE: return vke::Vendor::Nvidia;
            case 0x8086: return vke::Vendor::Intel;
            default:     return vke::Vendor::Unknown;
        }
    }

    /** True if the validation layer is installed; requesting a missing layer fails vkCreateInstance. */
    auto has_validation_layer() -> bool
    {
        const auto [result, layers] = vk::enumerateInstanceLayerProperties();
        return result == vk::Result::eSuccess && std::ranges::any_of(layers, [](const vk::LayerProperties& l) {
            return std::string_view{ l.layerName.data() } == validation_layer;
        });
    }

    auto has_swapchain(vk::PhysicalDevice gpu) -> bool
    {
        const auto [result, exts] = gpu.enumerateDeviceExtensionProperties();
        return result == vk::Result::eSuccess && std::ranges::any_of(exts, [](const vk::ExtensionProperties& e) {
            return std::string_view{ e.extensionName.data() } == VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        });
    }

    /** Index of the first queue family that supports graphics. */
    auto find_graphics_queue(vk::PhysicalDevice gpu) -> std::optional<std::uint32_t>
    {
        for (std::uint32_t i = 0; const auto& family : gpu.getQueueFamilyProperties())   // C++20 init in range-for
        {
            if (family.queueFlags & vk::QueueFlagBits::eGraphics) return i;
            ++i;
        }
        return std::nullopt;
    }

    struct Candidate
    {
        vk::PhysicalDevice gpu;
        vke::Api           api;
        std::uint32_t      queue;
        std::uint32_t      score;
    };

    /**
     * Rejects GPUs below min_api, without graphics, or without swapchain when needed.
     * Effective version is the lower of loader and device version.
     */
    auto rate(vk::PhysicalDevice gpu, vke::Api min_api, vke::Api loader_api, bool needs_swapchain)
        -> std::optional<Candidate>
    {
        const auto props = gpu.getProperties();
        const auto api   = to_api(std::min(props.apiVersion, std::to_underlying(loader_api)));
        const auto queue = find_graphics_queue(gpu);
        if (!api || *api < min_api || !queue) return std::nullopt;   // scoped enums compare directly
        if (needs_swapchain && !has_swapchain(gpu)) return std::nullopt;

        const std::uint32_t score = props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu   ? 1000U
                                  : props.deviceType == vk::PhysicalDeviceType::eIntegratedGpu ? 100U
                                                                                                : 1U;
        return Candidate{ gpu, *api, *queue, score };
    }
}

namespace vkl
{
    GpuContext::GpuContext(Key, vk::UniqueInstance instance, vk::PhysicalDevice gpu, vk::UniqueDevice device,
                           vke::Api api, vke::Vendor vendor, std::uint32_t queue_family) noexcept
        : instance_{ std::move(instance) }
        , gpu_{ gpu }
        , device_{ std::move(device) }
        , api_{ api }
        , vendor_{ vendor }
        , queue_family_{ queue_family }
    {
    }

    /** Defaults: Vulkan 1.3, validation only in debug builds, no window output. */
    GpuFactory::GpuFactory()
        : app_name_{ "app" }
        , min_api_{ vke::Api::v1_3 }
#ifdef NDEBUG
        , validation_{ false }
#else
        , validation_{ true }
#endif
        , instance_exts_{}
        , present_{ false }
    {
    }

    auto GpuFactory::app_name(std::string_view name) -> GpuFactory&   { app_name_ = name;      return *this; }
    auto GpuFactory::min_api(vke::Api api) noexcept -> GpuFactory&    { min_api_ = api;        return *this; }
    auto GpuFactory::validation(bool enabled) noexcept -> GpuFactory& { validation_ = enabled; return *this; }

    /** Enables window output: surface extensions on the instance, swapchain on the device. */
    auto GpuFactory::presentation(std::span<const char* const> surface_extensions) -> GpuFactory&
    {
        instance_exts_.assign(surface_extensions.begin(), surface_extensions.end());
        present_ = true;
        return *this;
    }

    /**
     * Creates instance, picks the best GPU and creates the device.
     * Every enum in the context is filled from what the driver reports,
     * so the caller never guesses versions or vendors.
     */
    auto GpuFactory::build() const -> std::expected<ref_ptr<GpuContext>, vke::GpuError>
    {
        if (!loader::init()) return std::unexpected{ vke::GpuError::NoLoader };   // no-op if SDL already did it

        const auto loader_api = to_api(vk::enumerateInstanceVersion().value);
        if (!loader_api || *loader_api < min_api_) return std::unexpected{ vke::GpuError::ApiTooOld };

        constexpr std::array<const char*, 1> layers{ validation_layer.data() };
        const vk::ApplicationInfo app{ app_name_.c_str(), 1, "vkl", 1, std::to_underlying(*loader_api) };
        vk::InstanceCreateInfo instance_info{ {}, &app };
        instance_info.setPEnabledExtensionNames(instance_exts_);

        if (validation_ && has_validation_layer()) instance_info.setPEnabledLayerNames(layers);
        else if (validation_) APP_LOG("[gpu] validation requested but layer not installed, continuing without it");

        auto [inst_result, instance] = vk::createInstanceUnique(instance_info);
        if (inst_result != vk::Result::eSuccess)
        {
            APP_LOG("[gpu] createInstance: {}", vk::to_string(inst_result));
            return std::unexpected{ vke::GpuError::NoInstance };
        }
        loader::load_instance(*instance);

        auto [gpus_result, gpus] = instance->enumeratePhysicalDevices();
        if (gpus_result != vk::Result::eSuccess || gpus.empty()) return std::unexpected{ vke::GpuError::NoGpu };

        std::optional<Candidate> best;
        for (const auto gpu : gpus)
        {
            const auto c = rate(gpu, min_api_, *loader_api, present_);
            if (c && (!best || c->score > best->score)) best = c;
        }
        if (!best) return std::unexpected{ vke::GpuError::NoSuitableGpu };

        // Explicit count + pointer: with a lone float, overload resolution picks the raw ctor
        // and the 1.0F silently lands in queueCount (uint32_t) instead of the priority array
        const float priority = 1.0F;
        const vk::DeviceQueueCreateInfo queue_info{ {}, best->queue, 1, &priority };

        vk::PhysicalDeviceVulkan13Features features13{};
        features13.dynamicRendering = vk::True;   // render without VkRenderPass objects
        features13.synchronization2 = vk::True;   // saner barrier API

        constexpr std::array<const char*, 1> device_exts{ VK_KHR_SWAPCHAIN_EXTENSION_NAME };
        vk::DeviceCreateInfo device_info{ {}, queue_info };
        if (best->api >= vke::Api::v1_3) device_info.setPNext(&features13);   // only chain what the GPU knows
        if (present_) device_info.setPEnabledExtensionNames(device_exts);

        auto [dev_result, device] = best->gpu.createDeviceUnique(device_info);
        if (dev_result != vk::Result::eSuccess)
        {
            APP_LOG("[gpu] createDevice: {}", vk::to_string(dev_result));
            return std::unexpected{ vke::GpuError::DeviceFailed };
        }
        loader::load_device(*device);

        const auto props = best->gpu.getProperties();
        APP_LOG("[gpu] {} | Vulkan {}.{} | queue {}", std::string_view{ props.deviceName.data() },
                VK_API_VERSION_MAJOR(std::to_underlying(best->api)),
                VK_API_VERSION_MINOR(std::to_underlying(best->api)), best->queue);

        return make_ref<GpuContext>(GpuContext::Key{}, std::move(instance), best->gpu, std::move(device),
                                    best->api, to_vendor(props.vendorID), best->queue);
    }
}
