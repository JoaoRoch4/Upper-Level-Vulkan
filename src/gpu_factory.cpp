#include <vkl/gpu_factory.hpp>
#include <vkl/build.hpp>
#include <vkl/debug.hpp>
#include <vkl/loader.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <optional>

namespace
{
    using vkl::DeviceType;

    using vke::Ext;
    using vke::Layer;
    using vkl::name;

    /** Effective API version: highest enum value the reported version covers. */
    constexpr auto to_api(std::uint32_t version) noexcept -> std::optional<vke::Api>
    {
        if (vk::apiVersionMajor(version) > 1U) return vke::Api::v1_4;   // future-proof: newest we know
        switch (vk::apiVersionMinor(version))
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

    // ── compile-time tests: a wrong mapping breaks the build, not a run on someone's GPU ──
    static_assert(!to_api(vk::ApiVersion11).has_value());
    static_assert(to_api(vk::ApiVersion13) == vke::Api::v1_3);
    static_assert(to_api(vk::makeApiVersion(0U, 1U, 4U, 309U)) == vke::Api::v1_4);   // patch number is ignored
    static_assert(to_vendor(0x10DE) == vke::Vendor::Nvidia);
    static_assert(to_vendor(0xBEEF) == vke::Vendor::Unknown);

    /** True if 'ext' is in an extension list returned by the loader, a layer or a device. */
    auto contains(const std::vector<vk::ExtensionProperties>& exts, Ext ext) -> bool
    {
        const std::string_view wanted = name(ext);
        return std::ranges::any_of(exts, [wanted](const vk::ExtensionProperties& e) {
            return std::string_view{ e.extensionName.data() } == wanted;
        });
    }

    /** True if the validation layer is installed; requesting a missing layer fails vkCreateInstance. */
    auto has_validation_layer() -> bool
    {
        const auto [result, layers] = vk::enumerateInstanceLayerProperties();
        return result == vk::Result::eSuccess && std::ranges::any_of(layers, [](const vk::LayerProperties& l) {
            return std::string_view{ l.layerName.data() } == name(Layer::Validation);
        });
    }

    /** Extensions implemented by the loader/drivers (debug_utils lives here). */
    auto loader_has(Ext ext) -> bool
    {
        const auto [result, exts] = vk::enumerateInstanceExtensionProperties();
        return result == vk::Result::eSuccess && contains(exts, ext);
    }

    /** Extensions implemented by the validation layer itself (layer_settings lives here). */
    auto layer_has(Ext ext) -> bool
    {
        const std::string layer{ name(Layer::Validation) };   // Vulkan-Hpp takes the layer as std::string
        const auto [result, exts] = vk::enumerateInstanceExtensionProperties(layer);
        return result == vk::Result::eSuccess && contains(exts, ext);
    }

    auto has_swapchain(vk::PhysicalDevice gpu) -> bool
    {
        const auto [result, exts] = gpu.enumerateDeviceExtensionProperties();
        return result == vk::Result::eSuccess && contains(exts, Ext::Swapchain);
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

    /** The features that both ask for. The struct is nothing but VkBool32s, so it is compared as an array of them. */
    constexpr auto both(const vk::PhysicalDeviceFeatures& a, const vk::PhysicalDeviceFeatures& b) -> vk::PhysicalDeviceFeatures
    {
        using Flags = std::array<vk::Bool32, sizeof(vk::PhysicalDeviceFeatures) / sizeof(vk::Bool32)>;
        auto       flags = std::bit_cast<Flags>(a);
        const auto other = std::bit_cast<Flags>(b);
        for (std::size_t i = 0; i < flags.size(); ++i) flags[i] &= other[i];
        return std::bit_cast<vk::PhysicalDeviceFeatures>(flags);
    }
    static_assert(both(vk::PhysicalDeviceFeatures{}.setWideLines(vk::True).setLargePoints(vk::True),
                       vk::PhysicalDeviceFeatures{}.setWideLines(vk::True).setMultiViewport(vk::True))
                  == vk::PhysicalDeviceFeatures{}.setWideLines(vk::True));

    struct Candidate
    {
        vkl::GpuChoice choice;
        std::uint32_t  score;
    };

    /**
     * Rejects GPUs below min_api, without graphics, or without swapchain when needed.
     * The version is the device's own: a loader older than it only lacks newer
     * functions of the instance's, and the vkl calls none.
     */
    auto rate(vk::PhysicalDevice gpu, std::uint32_t index, vke::Api min_api, bool needs_swapchain)
        -> std::optional<Candidate>
    {
        const auto props = gpu.getProperties();
        const auto api   = to_api(props.apiVersion);
        const auto queue = find_graphics_queue(gpu);
        if (!api || *api < min_api || !queue) return std::nullopt;   // scoped enums compare directly
        if (needs_swapchain && !has_swapchain(gpu)) return std::nullopt;

        const std::uint32_t score = props.deviceType == DeviceType::eDiscreteGpu   ? 1000U
                                  : props.deviceType == DeviceType::eIntegratedGpu ? 100U
                                                                                   : 1U;
        return Candidate{ { gpu, index, *api, *queue }, score };
    }
}

namespace vkl
{
    GpuInstance::GpuInstance(Key, vk::UniqueInstance instance, vk::UniqueDebugUtilsMessengerEXT messenger, vke::Api api,
                             std::vector<const char*> extensions, bool validation) noexcept
        : instance_{ std::move(instance) }
        , messenger_{ std::move(messenger) }
        , api_{ api }
        , extensions_{ std::move(extensions) }
        , validation_{ validation }
    {
    }

    auto GpuInstance::best_gpu(vke::Api min_api, bool present) const -> std::expected<GpuChoice, vke::GpuError>
    {
        const auto [result, gpus] = instance_->enumeratePhysicalDevices();
        if (result != vk::Result::eSuccess || gpus.empty()) return std::unexpected{ vke::GpuError::NoGpu };

        std::optional<Candidate> best;
        for (std::uint32_t index = 0; const auto gpu : gpus)
        {
            const auto c = rate(gpu, index++, min_api, present);
            if (c && (!best || c->score > best->score)) best = c;
        }
        if (!best) return std::unexpected{ vke::GpuError::NoSuitableGpu };
        return best->choice;
    }

    DeviceNeeds::DeviceNeeds(vk::PhysicalDevice gpu, vke::Api api)
        : features11_{}
        , features12_{}
        , features13_{}
        , features14_{}
        , shader_object_features_{}
        , extensions_{}
        , api_{ api }
        , shader_objects_{ false }
    {
        // SV_VertexID in Slang and HLSL reads BaseVertex, and that takes this feature. Core 1.1 but optional, so ask
        const auto supported = gpu.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features>();
        features11_.shaderDrawParameters = supported.get<vk::PhysicalDeviceVulkan11Features>().shaderDrawParameters;

        // Timeline semaphores (core 1.2, always supported there): GpuThread tickets are timeline values
        features12_.timelineSemaphore = vk::True;

        features13_.dynamicRendering = vk::True;   // render without VkRenderPass objects
        features13_.synchronization2 = vk::True;   // saner barrier API

        // All of these are there wherever 1.4 is
        features14_.pushDescriptor = vk::True;   // what a draw reads goes with its commands, with no pool (vkpipe)
        features14_.maintenance5   = vk::True;
        features14_.maintenance6   = vk::True;

        // Shader objects when the GPU has them (lavapipe, NVIDIA, AMD and Intel on Mesa): vkshd::Objects needs them,
        // nothing else does, so a GPU without them still gets a device
        const auto [result, device_exts] = gpu.enumerateDeviceExtensionProperties();
        shader_objects_ = api_ >= vke::Api::v1_3 && result == vk::Result::eSuccess && contains(device_exts, Ext::ShaderObject);
        shader_object_features_.shaderObject = vk::True;
        if (shader_objects_) extensions_.push_back(name(Ext::ShaderObject));
    }

    auto DeviceNeeds::features(void* tail) noexcept -> void*
    {
        // Only chain what the GPU knows; 1.2 is the floor (to_api rejects older)
        shader_object_features_.pNext = tail;
        features11_.pNext             = shader_objects_ ? static_cast<void*>(&shader_object_features_) : tail;
        features12_.pNext             = &features11_;
        features13_.pNext             = &features12_;
        features14_.pNext             = &features13_;
        if (api_ >= vke::Api::v1_4) return &features14_;
        return api_ >= vke::Api::v1_3 ? static_cast<void*>(&features13_) : static_cast<void*>(&features12_);
    }

    GpuContext::GpuContext(Key, ref_ptr<GpuInstance> instance, const GpuChoice& gpu, DeviceOwner device,
                           vke::Vendor vendor, bool shader_objects) noexcept
        : instance_{ std::move(instance) }
        , gpu_{ gpu.gpu }
        , device_{ std::move(device) }
        , queue_{ device_.get().getQueue(gpu.queue_family, 0), gpu.queue_family }
        , deletion_{ device_.get(), queue_ }
        , cmd_cache_{}
        , api_{ gpu.api }
        , vendor_{ vendor }
        , queue_family_{ gpu.queue_family }
        , shader_objects_{ shader_objects }
    {
    }

    auto GpuContext::adopt(ref_ptr<GpuInstance> instance, const AdoptDesc& desc)
        -> std::expected<ref_ptr<GpuContext>, vke::GpuError>
    {
        if (!instance || !desc.gpu.gpu) return std::unexpected{ vke::GpuError::NoSuitableGpu };
        if (!desc.device) return std::unexpected{ vke::GpuError::DeviceFailed };
        loader::load_device(desc.device);

        const auto props = desc.gpu.gpu.getProperties();
        APP_LOG("[gpu] {} | Vulkan {} | queue {} | device made elsewhere", std::string_view{ props.deviceName.data() },
                version(desc.gpu.api), desc.gpu.queue_family);
        return make_ref<GpuContext>(Key{}, std::move(instance), desc.gpu, DeviceOwner{ desc.device, false },
                                    to_vendor(props.vendorID), desc.shader_objects);
    }

    auto GpuContext::wait_idle() -> vk::Result
    {
        const auto lock = queue_.lock();   // nobody may submit while the device drains
        return device_.get().waitIdle();
    }

    /** Defaults: Vulkan 1.4 (the user, 2026-12-26: "E usa vulkan 1.4"), validation + sync validation in debug builds, no window output. */
    GpuFactory::GpuFactory()
        : app_name_{ "app" }
        , min_api_{ vke::Api::v1_4 }
        , validation_{ build::debug }        // compile-time constant instead of an #ifdef NDEBUG block
        , sync_validation_{ build::debug }
        , instance_exts_{}
        , present_{ false }
        , optional_{}
    {
    }

    auto GpuFactory::app_name(std::string_view name) -> GpuFactory&        { app_name_ = name;           return *this; }
    auto GpuFactory::min_api(vke::Api api) noexcept -> GpuFactory&         { min_api_ = api;             return *this; }
    auto GpuFactory::validation(bool enabled) noexcept -> GpuFactory&      { validation_ = enabled;      return *this; }
    auto GpuFactory::sync_validation(bool enabled) noexcept -> GpuFactory& { sync_validation_ = enabled; return *this; }

    /** Enables window output: surface extensions on the instance, swapchain on the device. */
    auto GpuFactory::presentation(std::span<const char* const> surface_extensions) -> GpuFactory&
    {
        instance_exts_.assign(surface_extensions.begin(), surface_extensions.end());
        present_ = true;
        return *this;
    }

    auto GpuFactory::optional_features(const vk::PhysicalDeviceFeatures& wanted) noexcept -> GpuFactory& { optional_ = wanted; return *this; }

    auto GpuFactory::build_instance() const -> std::expected<ref_ptr<GpuInstance>, vke::GpuError>
    {
        if (!loader::init()) return std::unexpected{ vke::GpuError::NoLoader };   // no-op if SDL already did it

        // Since 1.1 a loader takes any version, and passes a newer device's functions on: only its own are of its version
        if (vk::enumerateInstanceVersion().value < vk::ApiVersion11) return std::unexpected{ vke::GpuError::ApiTooOld };
        constexpr vke::Api newest = vke::Api::v1_4;

        // ── debug tooling: decided at compile time, then checked against what is installed ──
        // 'build::debug && ...' is a constant false in Release, so the queries are compiled away
        const bool layer       = build::debug && validation_ && has_validation_layer();
        const bool debug_utils = build::debug && loader_has(Ext::DebugUtils);
        if (build::debug && validation_ && !layer) APP_LOG("[gpu] validation layer not installed, continuing without it");

        // Sync validation: layer_settings on current layers, validation_features on older ones
        enum class SyncVia : std::uint8_t { None, LayerSettings, ValidationFeatures };
        const SyncVia sync = !(layer && sync_validation_)           ? SyncVia::None
                           : layer_has(Ext::LayerSettings)         ? SyncVia::LayerSettings
                           : layer_has(Ext::ValidationFeatures)    ? SyncVia::ValidationFeatures
                                                                    : SyncVia::None;

        std::vector<const char*> extensions = instance_exts_;
        if (debug_utils) extensions.push_back(name(Ext::DebugUtils));
        if (sync == SyncVia::LayerSettings) extensions.push_back(name(Ext::LayerSettings));
        if (sync == SyncVia::ValidationFeatures) extensions.push_back(name(Ext::ValidationFeatures));

        // Both sync structs are prepared; only the chosen one is linked into the chain.
        // static: the layer reads these through pointers during vkCreateInstance
        static constexpr vk::Bool32 enabled = vk::True;
        static constexpr std::array<vk::ValidationFeatureEnableEXT, 1> sync_feature{
            vk::ValidationFeatureEnableEXT::eSynchronizationValidation };

        const vk::LayerSettingEXT sync_setting{ name(Layer::Validation), "validate_sync",
                                                vk::LayerSettingTypeEXT::eBool32, 1, &enabled };
        const vk::LayerSettingsCreateInfoEXT layer_settings{ sync_setting };
        const auto validation_features = vk::ValidationFeaturesEXT{}.setEnabledValidationFeatures(sync_feature);

        const void* sync_struct = sync == SyncVia::LayerSettings      ? static_cast<const void*>(&layer_settings)
                                : sync == SyncVia::ValidationFeatures ? static_cast<const void*>(&validation_features)
                                                                      : nullptr;

        // pNext chain: instance -> messenger info -> sync struct.
        // The messenger in pNext also reports problems inside vkCreateInstance/vkDestroyInstance.
        vk::DebugUtilsMessengerCreateInfoEXT messenger_info = debug::messenger_info();
        messenger_info.setPNext(sync_struct);

        constexpr std::array layers{ name(Layer::Validation) };
        const vk::ApplicationInfo app{ app_name_.c_str(), 1, "vkl", 1, std::to_underlying(newest) };
        vk::InstanceCreateInfo instance_info{ {}, &app };
        instance_info.setPEnabledExtensionNames(extensions);
        if (layer) instance_info.setPEnabledLayerNames(layers);
        instance_info.setPNext(debug_utils ? static_cast<const void*>(&messenger_info) : sync_struct);

        auto [inst_result, instance] = vk::createInstanceUnique(instance_info);
        if (inst_result != vk::Result::eSuccess)
        {
            APP_LOG("[gpu] createInstance: {}", vk::to_string(inst_result));
            return std::unexpected{ vke::GpuError::NoInstance };
        }
        loader::load_instance(*instance);

        // Long-lived messenger: covers everything between instance creation and destruction
        vk::UniqueDebugUtilsMessengerEXT messenger{};
        if (debug_utils)
        {
            auto [m_result, m] = instance->createDebugUtilsMessengerEXTUnique(debug::messenger_info());
            if (m_result == vk::Result::eSuccess) messenger = std::move(m);
            else APP_LOG("[gpu] debug messenger: {}", vk::to_string(m_result));
        }
        APP_LOG("[gpu] validation={} sync_validation={} debug_utils={}", layer,
                sync == SyncVia::LayerSettings      ? "layer_settings"
                : sync == SyncVia::ValidationFeatures ? "validation_features"
                                                      : "off",
                debug_utils);

        return make_ref<GpuInstance>(GpuInstance::Key{}, std::move(instance), std::move(messenger), newest,
                                     std::move(extensions), layer);
    }

    /**
     * Creates instance, picks the best GPU and creates the device.
     * Every enum in the context is filled from what the driver reports,
     * so the caller never guesses versions or vendors.
     */
    auto GpuFactory::build() const -> std::expected<ref_ptr<GpuContext>, vke::GpuError>
    {
        auto instance = build_instance();
        if (!instance) return std::unexpected{ instance.error() };
        return build(std::move(*instance));
    }

    auto GpuFactory::build(ref_ptr<GpuInstance> instance) const -> std::expected<ref_ptr<GpuContext>, vke::GpuError>
    {
        if (!instance) return std::unexpected{ vke::GpuError::NoInstance };
        const auto best = instance->best_gpu(min_api_, present_);
        if (!best) return std::unexpected{ best.error() };

        // Explicit count + pointer: with a lone float, overload resolution picks the raw ctor
        // and the 1.0F silently lands in queueCount (uint32_t) instead of the priority array
        const float priority = 1.0F;
        const vk::DeviceQueueCreateInfo queue_info{ {}, best->queue_family, 1, &priority };

        DeviceNeeds needs{ best->gpu, best->api };
        std::vector<const char*> device_extensions = needs.extensions();
        if (present_) device_extensions.push_back(name(Ext::Swapchain));

        vk::DeviceCreateInfo device_info{ {}, queue_info };
        vk::PhysicalDeviceFeatures2 core{ both(best->gpu.getFeatures(), optional_) };
        device_info.setPNext(needs.features(&core));
        device_info.setPEnabledExtensionNames(device_extensions);

        const auto [dev_result, device] = best->gpu.createDevice(device_info);
        if (dev_result != vk::Result::eSuccess)
        {
            APP_LOG("[gpu] createDevice: {}", vk::to_string(dev_result));
            return std::unexpected{ vke::GpuError::DeviceFailed };
        }
        loader::load_device(device);

        const auto props = best->gpu.getProperties();
        debug::name(device, device.getQueue(best->queue_family, 0), "queue (family {})", best->queue_family);
        debug::name(device, device, "device: {}", std::string_view{ props.deviceName.data() });
        APP_LOG("[gpu] {} | Vulkan {} | queue {}{}", std::string_view{ props.deviceName.data() },
                version(best->api), best->queue_family, needs.shader_objects() ? " | shader objects" : "");

        return make_ref<GpuContext>(GpuContext::Key{}, std::move(instance), *best,
                                    GpuContext::DeviceOwner{ device, true }, to_vendor(props.vendorID),
                                    needs.shader_objects());
    }
}
