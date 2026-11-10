#include <vkl/gpu_factory.hpp>
#include <vkl/build.hpp>
#include <vkl/debug.hpp>
#include <vkl/loader.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <algorithm>
#include <array>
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

    /** The first queue family with video decode, and the codecs it decodes. */
    struct VideoFamily
    {
        std::uint32_t                   family;
        vk::VideoCodecOperationFlagsKHR codecs;
    };

    auto find_decode_family(vk::PhysicalDevice gpu) -> std::optional<VideoFamily>
    {
        using Chain = vk::StructureChain<vk::QueueFamilyProperties2, vk::QueueFamilyVideoPropertiesKHR>;
        for (std::uint32_t i = 0; const Chain& chain : gpu.getQueueFamilyProperties2<Chain>())
        {
            if (chain.get<vk::QueueFamilyProperties2>().queueFamilyProperties.queueFlags & vk::QueueFlagBits::eVideoDecodeKHR)
                return VideoFamily{ i, chain.get<vk::QueueFamilyVideoPropertiesKHR>().videoCodecOperations };
            ++i;
        }
        return std::nullopt;
    }

    /** C strings for C APIs, pointing into 'names' (which must not change afterwards). */
    auto c_strings(const std::vector<std::string>& names) -> std::vector<const char*>
    {
        std::vector<const char*> out;
        out.reserve(names.size());
        for (const std::string& n : names) out.push_back(n.c_str());
        return out;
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

        const std::uint32_t score = props.deviceType == DeviceType::eDiscreteGpu   ? 1000U
                                  : props.deviceType == DeviceType::eIntegratedGpu ? 100U
                                                                                   : 1U;
        return Candidate{ gpu, *api, *queue, score };
    }
}

namespace vkl
{
    /**
     * 1.2 is the floor (to_api rejects older): the 1.3 struct is chained only on
     * a 1.3 device, and shader objects need 1.3 too.
     */
    FeatureChain::FeatureChain(const DeviceSetup& setup) noexcept
        : features2{}
        , v11{}
        , v12{}
        , v13{}
        , shader_object{}
    {
        features2.features         = setup.core;
        v11.samplerYcbcrConversion = setup.ycbcr ? vk::True : vk::False;
        v12.timelineSemaphore      = vk::True;   // GpuThread tickets are timeline values
        v13.dynamicRendering       = vk::True;   // render without VkRenderPass objects
        v13.synchronization2       = vk::True;   // saner barrier API
        shader_object.shaderObject = vk::True;

        features2.pNext = &v11;
        v11.pNext       = &v12;
        if (setup.api >= vke::Api::v1_3) v12.pNext = &v13;
        if (setup.shader_objects) v13.pNext = &shader_object;
    }

    GpuContext::GpuContext(Key, vk::UniqueInstance instance, vk::UniqueDebugUtilsMessengerEXT messenger,
                           vk::PhysicalDevice gpu, vk::UniqueDevice device,
                           vke::Vendor vendor, std::uint32_t queue_family, DeviceSetup setup)
        : instance_{ std::move(instance) }
        , messenger_{ std::move(messenger) }
        , gpu_{ gpu }
        , device_{ std::move(device) }
        , queue_{ device_->getQueue(queue_family, 0), queue_family }
        // A decode family of its own got one queue at device creation; sharing the graphics family, it's queue_
        , video_queue_{ setup.video_family && *setup.video_family != queue_family
                            ? std::make_unique<GpuQueue>(device_->getQueue(*setup.video_family, 0), *setup.video_family)
                            : nullptr }
        , deletion_{ device_.get(), queue_ }
        , cmd_cache_{}
        , vendor_{ vendor }
        , queue_family_{ queue_family }
        , setup_{ std::move(setup) }
        , instance_names_{ c_strings(setup_.instance_extensions) }
        , device_names_{ c_strings(setup_.device_extensions) }
        , features_{ setup_ }
    {
    }

    auto GpuContext::wait_idle() -> vk::Result
    {
        const auto lock = queue_.lock();   // nobody may submit while the device drains
        return device_->waitIdle();
    }

    /** Defaults: Vulkan 1.3, validation + sync validation in debug builds, no window output. */
    GpuFactory::GpuFactory()
        : app_name_{ "app" }
        , min_api_{ vke::Api::v1_3 }
        , validation_{ build::debug }        // compile-time constant instead of an #ifdef NDEBUG block
        , sync_validation_{ build::debug }
        , instance_exts_{}
        , present_{ false }
        , video_{ false }
    {
    }

    auto GpuFactory::app_name(std::string_view name) -> GpuFactory&        { app_name_ = name;           return *this; }
    auto GpuFactory::min_api(vke::Api api) noexcept -> GpuFactory&         { min_api_ = api;             return *this; }
    auto GpuFactory::validation(bool enabled) noexcept -> GpuFactory&      { validation_ = enabled;      return *this; }
    auto GpuFactory::sync_validation(bool enabled) noexcept -> GpuFactory& { sync_validation_ = enabled; return *this; }
    auto GpuFactory::video(bool enabled) noexcept -> GpuFactory&           { video_ = enabled;           return *this; }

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
        const vk::ApplicationInfo app{ app_name_.c_str(), 1, "vkl", 1, std::to_underlying(*loader_api) };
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

        auto [gpus_result, gpus] = instance->enumeratePhysicalDevices();
        if (gpus_result != vk::Result::eSuccess || gpus.empty()) return std::unexpected{ vke::GpuError::NoGpu };

        std::optional<Candidate> best;
        for (const auto gpu : gpus)
        {
            const auto c = rate(gpu, min_api_, *loader_api, present_);
            if (c && (!best || c->score > best->score)) best = c;
        }
        if (!best) return std::unexpected{ vke::GpuError::NoSuitableGpu };

        // ── what the device gets, decided once: the same DeviceSetup creates it and later describes it ──
        DeviceSetup setup;
        setup.api = best->api;
        setup.instance_extensions.assign(extensions.begin(), extensions.end());
        const auto [ext_result, device_exts] = best->gpu.enumerateDeviceExtensionProperties();
        const auto has = [&](Ext e) { return ext_result == vk::Result::eSuccess && contains(device_exts, e); };

        // Shader objects when the GPU has them (lavapipe, NVIDIA, AMD and Intel on Mesa): vkshd::Objects needs them,
        // nothing else does, so a GPU without them still gets a device
        setup.shader_objects = best->api >= vke::Api::v1_3 && has(Ext::ShaderObject);

        // Compressed texture families the GPU samples (TextureFactory's KTX2 path): on when present, nothing needs them
        const vk::PhysicalDeviceFeatures supported = best->gpu.getFeatures();
        setup.core.textureCompressionBC       = supported.textureCompressionBC;
        setup.core.textureCompressionASTC_LDR = supported.textureCompressionASTC_LDR;
        setup.core.textureCompressionETC2     = supported.textureCompressionETC2;

        std::vector<Ext> wanted;
        if (present_) wanted.push_back(Ext::Swapchain);
        if (setup.shader_objects) wanted.push_back(Ext::ShaderObject);

        // Video decode, asked for: a decode family, its two base extensions and every codec the driver has
        if (video_)
        {
            const std::optional<VideoFamily> decode = find_decode_family(best->gpu);
            if (decode && has(Ext::VideoQueue) && has(Ext::VideoDecodeQueue))
            {
                setup.video_family = decode->family;
                setup.video_codecs = decode->codecs;
                wanted.insert(wanted.end(), { Ext::VideoQueue, Ext::VideoDecodeQueue });
                for (const Ext codec : { Ext::VideoDecodeH264, Ext::VideoDecodeH265, Ext::VideoDecodeAv1, Ext::VideoMaintenance1 })
                    if (has(codec)) wanted.push_back(codec);
                // Decoded frames are YCbCr (NV12, P010): sampling them needs the conversion feature
                const auto v11 = best->gpu.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features>();
                setup.ycbcr    = v11.get<vk::PhysicalDeviceVulkan11Features>().samplerYcbcrConversion == vk::True;
            }
            else APP_LOG("[gpu] video: this GPU has no decode queue family (or no VK_KHR_video_decode_queue)");
        }
        for (const Ext e : wanted) setup.device_extensions.emplace_back(name(e));

        // Explicit count + pointer: with a lone float, overload resolution picks the raw ctor
        // and the 1.0F silently lands in queueCount (uint32_t) instead of the priority array
        const float priority = 1.0F;
        std::vector<vk::DeviceQueueCreateInfo> queues{ vk::DeviceQueueCreateInfo{ {}, best->queue, 1, &priority } };
        if (setup.video_family && *setup.video_family != best->queue)
            queues.emplace_back(vk::DeviceQueueCreateFlags{}, *setup.video_family, 1U, &priority);

        const FeatureChain             features{ setup };
        const std::vector<const char*> device_extensions = c_strings(setup.device_extensions);
        const auto device_info = vk::DeviceCreateInfo{}
                                     .setQueueCreateInfos(queues)
                                     .setPEnabledExtensionNames(device_extensions)
                                     .setPNext(&features.features2);   // Features2 chain: pEnabledFeatures stays null

        auto [dev_result, device] = best->gpu.createDeviceUnique(device_info);
        if (dev_result != vk::Result::eSuccess)
        {
            APP_LOG("[gpu] createDevice: {}", vk::to_string(dev_result));
            return std::unexpected{ vke::GpuError::DeviceFailed };
        }
        loader::load_device(*device);

        const auto props = best->gpu.getProperties();
        debug::name(*device, device->getQueue(best->queue, 0), "queue (family {})", best->queue);
        debug::name(*device, *device, "device: {}", std::string_view{ props.deviceName.data() });
        APP_LOG("[gpu] {} | Vulkan {} | queue {}{}{}", std::string_view{ props.deviceName.data() },
                version(best->api), best->queue, setup.shader_objects ? " | shader objects" : "",
                setup.video_family ? std::format(" | video decode family {} ({})", *setup.video_family,
                                                 vk::to_string(setup.video_codecs))
                                   : std::string{});

        return make_ref<GpuContext>(GpuContext::Key{}, std::move(instance), std::move(messenger), best->gpu,
                                    std::move(device), to_vendor(props.vendorID), best->queue, std::move(setup));
    }
}
