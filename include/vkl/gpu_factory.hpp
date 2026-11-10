#pragma once
#include "deletion_queue.hpp"
#include "gpu_queue.hpp"
#include "ref_ptr.hpp"
#include "vk_types.hpp"
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vke
{
    enum class Vendor : std::uint32_t   // values are the PCI vendor IDs the driver reports
    {
        Unknown = 0,
        Amd     = 0x1002,
        Nvidia  = 0x10DE,
        Intel   = 0x8086,
    };

    enum class GpuError : std::uint8_t
    {
        NoLoader,
        ApiTooOld,
        NoInstance,
        NoGpu,
        NoSuitableGpu,
        DeviceFailed,
        AllocatorFailed,
    };

    constexpr auto to_string(GpuError e) noexcept -> std::string_view
    {
        switch (e)
        {
            case GpuError::NoLoader:        return "Vulkan loader (libvulkan) not found";
            case GpuError::ApiTooOld:       return "Vulkan loader older than requested";
            case GpuError::NoInstance:      return "vkCreateInstance failed";
            case GpuError::NoGpu:           return "no Vulkan GPU found";
            case GpuError::NoSuitableGpu:   return "no GPU meets the requirements";
            case GpuError::DeviceFailed:    return "vkCreateDevice failed";
            case GpuError::AllocatorFailed: return "VMA allocator creation failed";
        }
        std::unreachable();
    }
}

namespace vkl
{
    struct CmdSlot;   // cmd.hpp: needs this header, so only a declaration here

    /**
     * Everything the device was created with, decided once in GpuFactory::build.
     * A library that shares the device (FFmpeg's AVVulkanDeviceContext) must be
     * told exactly this: which extensions and features are on, which queues exist.
     */
    struct DeviceSetup
    {
        vke::Api                        api{ vke::Api::v1_3 };
        std::vector<std::string>        instance_extensions;
        std::vector<std::string>        device_extensions;
        vk::PhysicalDeviceFeatures      core{};             // texture compression families
        bool                            ycbcr{};            // samplerYcbcrConversion: NV12 and friends (video)
        bool                            shader_objects{};
        std::optional<std::uint32_t>    video_family;       // decode queue family, when GpuFactory::video found one
        vk::VideoCodecOperationFlagsKHR video_codecs{};     // what that family decodes
    };

    /**
     * The feature structs of a DeviceSetup, linked: features2 -> 1.1 -> 1.2 -> 1.3 (-> shader object).
     * The same chain creates the device and later describes it, so the two can't disagree.
     * Pinned: it points into itself.
     */
    struct FeatureChain
    {
        explicit FeatureChain(const DeviceSetup& setup) noexcept;
        FeatureChain(const FeatureChain&) = delete;
        auto operator=(const FeatureChain&) -> FeatureChain& = delete;
        FeatureChain(FeatureChain&&) = delete;
        auto operator=(FeatureChain&&) -> FeatureChain& = delete;
        ~FeatureChain() = default;

        vk::PhysicalDeviceFeatures2               features2;
        vk::PhysicalDeviceVulkan11Features        v11;
        vk::PhysicalDeviceVulkan12Features        v12;
        vk::PhysicalDeviceVulkan13Features        v13;
        vk::PhysicalDeviceShaderObjectFeaturesEXT shader_object;
    };

    /**
     * Free one-shot pool + buffer + fence triples for CmdBuffer. Taking one
     * is a vector pop under a mutex; a slot is recorded by one CmdBuffer at
     * a time, which is all a pool's external synchronization asks for.
     */
    class CmdCache
    {
    public:
        CmdCache() noexcept;
        ~CmdCache();   // out of line: CmdSlot is complete only in cmd.cpp
        CmdCache(const CmdCache&) = delete;
        auto operator=(const CmdCache&) -> CmdCache& = delete;

        [[nodiscard]] auto take(vk::Device device, std::uint32_t family) -> std::expected<std::unique_ptr<CmdSlot>, vk::Result>;
        void give(std::unique_ptr<CmdSlot> slot) noexcept;

    private:
        Mutex                                 mutex_;
        std::vector<std::unique_ptr<CmdSlot>> free_ VKL_GUARDED_BY(mutex_);
    };

    class GpuContext final : public RefCounted<GpuContext>
    {
    public:
        class Key { Key() = default; friend class GpuFactory; };   // passkey: only the factory can make one

        GpuContext(Key, vk::UniqueInstance instance, vk::UniqueDebugUtilsMessengerEXT messenger,
                   vk::PhysicalDevice gpu, vk::UniqueDevice device,
                   vke::Vendor vendor, std::uint32_t queue_family, DeviceSetup setup);

        [[nodiscard]] auto instance() const noexcept -> vk::Instance { return instance_.get(); }
        [[nodiscard]] auto gpu() const noexcept -> vk::PhysicalDevice { return gpu_; }
        [[nodiscard]] auto device() const noexcept -> vk::Device { return device_.get(); }
        [[nodiscard]] auto api() const noexcept -> vke::Api { return setup_.api; }
        [[nodiscard]] auto vendor() const noexcept -> vke::Vendor { return vendor_; }
        [[nodiscard]] auto queue_family() const noexcept -> std::uint32_t { return queue_family_; }
        /** VK_EXT_shader_object is on: vkshd::Objects can bind shaders without pipelines. */
        [[nodiscard]] auto shader_objects() const noexcept -> bool { return setup_.shader_objects; }

        /** How the device was made: extensions, features, queues (for libraries that share it). */
        [[nodiscard]] auto setup() const noexcept -> const DeviceSetup& { return setup_; }
        /** The enabled features as one chain, exactly as passed to vkCreateDevice. */
        [[nodiscard]] auto features() const noexcept -> const vk::PhysicalDeviceFeatures2& { return features_.features2; }
        [[nodiscard]] auto instance_extensions() const noexcept -> std::span<const char* const> { return instance_names_; }
        [[nodiscard]] auto device_extensions() const noexcept -> std::span<const char* const> { return device_names_; }
        /**
         * The decode queue (GpuFactory::video on a GPU with a decode family of
         * its own); null otherwise. Same rules as queue(): every submit locks it.
         */
        [[nodiscard]] auto video_queue() noexcept -> GpuQueue* { return video_queue_.get(); }
        [[nodiscard]] auto deletion() noexcept -> DeletionQueue& { return deletion_; }
        [[nodiscard]] auto queue() noexcept -> GpuQueue& { return queue_; }
        [[nodiscard]] auto cmd_cache() noexcept -> CmdCache& { return cmd_cache_; }

        /** vkDeviceWaitIdle also needs every queue externally synchronized: takes the queue lock. */
        [[nodiscard]] auto wait_idle() -> vk::Result;

    private:
        vk::UniqueInstance               instance_;    // declared first so it is destroyed last
        vk::UniqueDebugUtilsMessengerEXT messenger_;   // outlives the device: reports leaks found at vkDestroyDevice
        vk::PhysicalDevice               gpu_;
        vk::UniqueDevice                 device_;
        GpuQueue                         queue_;       // after device_: the handle comes from it
        std::unique_ptr<GpuQueue>        video_queue_; // null without a separate decode family
        DeletionQueue                    deletion_;    // after queue_: its final flush still locks the queue
        CmdCache                         cmd_cache_;   // after device_: its pools die before the device
        vke::Vendor        vendor_;
        std::uint32_t      queue_family_;
        DeviceSetup        setup_;
        std::vector<const char*> instance_names_;   // views into setup_'s strings, for C APIs
        std::vector<const char*> device_names_;
        FeatureChain       features_;               // last: built from setup_
    };

    class GpuFactory
    {
    public:
        GpuFactory();

        auto app_name(std::string_view name) -> GpuFactory&;
        auto min_api(vke::Api api) noexcept -> GpuFactory&;
        auto validation(bool enabled) noexcept -> GpuFactory&;        ///< Ignored in Release: no layers there
        auto sync_validation(bool enabled) noexcept -> GpuFactory&;   ///< Hazard detection (barriers); slower
        auto presentation(std::span<const char* const> surface_extensions) -> GpuFactory&;
        /**
         * Asks for a video decode queue: on a GPU with a decode family, the device
         * gets one queue there, VK_KHR_video_queue + decode_queue, every codec
         * extension the driver has, and samplerYcbcrConversion. Without such a
         * family the device is created as usual (GpuContext::video_queue() is null).
         */
        auto video(bool enabled) noexcept -> GpuFactory&;

        [[nodiscard]] auto build() const -> std::expected<ref_ptr<GpuContext>, vke::GpuError>;

    private:
        std::string              app_name_;
        vke::Api                 min_api_;
        bool                     validation_;
        bool                     sync_validation_;
        std::vector<const char*> instance_exts_;
        bool                     present_;
        bool                     video_;
    };
}
