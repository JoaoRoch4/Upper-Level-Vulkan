#pragma once
#include "annotations.hpp"
#include "deletion_queue.hpp"
#include "gpu_queue.hpp"
#include "ref_ptr.hpp"
#include "vk_types.hpp"
#include <expected>
#include <memory>
#include <mutex>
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
        owl::async::mutex<std::jthread> mutex_;
        std::vector<std::unique_ptr<CmdSlot>> free_ OWL_GUARDED_BY(mutex_);
    };

    /** The GPU the vkl would pick, and what it needs to know about it. */
    struct GpuChoice
    {
        vk::PhysicalDevice gpu;
        std::uint32_t      index;          ///< Position in vkEnumeratePhysicalDevices, how window toolkits name a GPU
        vke::Api           api;            ///< The lower of what the loader and the GPU support
        std::uint32_t      queue_family;   ///< First family that draws
    };

    /**
     * The VkInstance with its debug messenger.
     *
     * GpuFactory::build makes one and keeps it inside the context. On its
     * own (GpuFactory::build_instance) it is for a toolkit that insists on
     * creating the VkDevice itself, like Qt's QVulkanWindow: the toolkit
     * works on this instance, and GpuContext::adopt takes its device.
     */
    class GpuInstance final : public RefCounted<GpuInstance>
    {
    public:
        class Key { Key() = default; friend class GpuFactory; };

        GpuInstance(Key, vk::UniqueInstance instance, vk::UniqueDebugUtilsMessengerEXT messenger, vke::Api api,
                    std::vector<const char*> extensions, bool validation) noexcept;

        [[nodiscard]] auto handle() const noexcept -> vk::Instance { return instance_.get(); }
        [[nodiscard]] auto api() const noexcept -> vke::Api { return api_; }
        [[nodiscard]] auto validation() const noexcept -> bool { return validation_; }   ///< The validation layer is on
        [[nodiscard]] auto extensions() const noexcept OWL_LIFETIMEBOUND -> std::span<const char* const> { return extensions_; }

        /** The best GPU that reaches 'min_api' (discrete before integrated), and can present when 'present' asks. */
        [[nodiscard]] auto best_gpu(vke::Api min_api, bool present) const -> std::expected<GpuChoice, vke::GpuError>;

    private:
        vk::UniqueInstance               instance_;    // declared first so it is destroyed last
        vk::UniqueDebugUtilsMessengerEXT messenger_;
        vke::Api                         api_;
        std::vector<const char*>         extensions_;   // names with static storage
        bool                             validation_;
    };

    /**
     * What a VkDevice must have been created with for the vkl to work on it:
     * a pNext chain of feature structs and the extensions that go with them.
     * GpuFactory uses it, and so does whoever creates a device to be adopted.
     */
    class DeviceNeeds
    {
    public:
        DeviceNeeds(vk::PhysicalDevice gpu, vke::Api api);
        DeviceNeeds(const DeviceNeeds&) = delete;   // the structs point at each other
        auto operator=(const DeviceNeeds&) -> DeviceNeeds& = delete;
        ~DeviceNeeds() = default;

        /** Head of the chain. 'tail' (may be null) goes after the last struct; valid while this object lives. */
        [[nodiscard]] auto features(void* tail = nullptr) noexcept OWL_LIFETIMEBOUND -> void*;
        [[nodiscard]] auto extensions() const noexcept OWL_LIFETIMEBOUND -> const std::vector<const char*>& { return extensions_; }
        [[nodiscard]] auto shader_objects() const noexcept -> bool { return shader_objects_; }

    private:
        vk::PhysicalDeviceVulkan11Features          features11_;
        vk::PhysicalDeviceVulkan12Features          features12_;
        vk::PhysicalDeviceVulkan13Features          features13_;
        vk::PhysicalDeviceVulkan14Features          features14_;
        vk::PhysicalDeviceShaderObjectFeaturesEXT   shader_object_features_;
        std::vector<const char*>                    extensions_;
        vke::Api                                    api_;
        bool                                        shader_objects_;
    };

    /** A VkDevice somebody else made and will destroy. */
    struct AdoptDesc
    {
        GpuChoice  gpu;                      ///< The GPU it was made from; queue_family: the family of its queue 0 to use
        vk::Device device;                   ///< Created with DeviceNeeds' features and extensions
        bool       shader_objects = false;   ///< DeviceNeeds::shader_objects(), if its extension was turned on
    };

    class GpuContext final : public RefCounted<GpuContext>
    {
    public:
        class Key { Key() = default; friend class GpuFactory; friend class GpuContext; };   // passkey: only build and adopt

        /** The device, destroyed with the context only when the context made it. */
        class DeviceOwner
        {
        public:
            DeviceOwner(vk::Device device, bool owned) noexcept : device_{ device }, owned_{ owned } {}
            DeviceOwner(DeviceOwner&& other) noexcept
                : device_{ other.device_ }, owned_{ std::exchange(other.owned_, false) } {}
            auto operator=(DeviceOwner&&) -> DeviceOwner& = delete;
            ~DeviceOwner() { if (owned_) device_.destroy(); }

            [[nodiscard]] auto get() const noexcept -> vk::Device { return device_; }

        private:
            vk::Device device_;
            bool       owned_;
        };

        GpuContext(Key, ref_ptr<GpuInstance> instance, const GpuChoice& gpu, DeviceOwner device, vke::Vendor vendor,
                   bool shader_objects) noexcept;

        /**
         * Works on a device the caller owns: the vkl allocates, records and
         * submits on it, and never destroys it. Drop every vkl object and the
         * context before the device goes, and keep a reference to 'instance'
         * until after it: Vulkan wants the instance destroyed last.
         *
         * Queue 0 of the family is shared with the owner. Hold queue().lock()
         * around whatever the owner submits if any GpuThread uses the context.
         */
        [[nodiscard]] static auto adopt(ref_ptr<GpuInstance> instance, const AdoptDesc& desc)
            -> std::expected<ref_ptr<GpuContext>, vke::GpuError>;

        [[nodiscard]] auto instance() const noexcept -> vk::Instance { return instance_->handle(); }
        [[nodiscard]] auto gpu() const noexcept -> vk::PhysicalDevice { return gpu_; }
        [[nodiscard]] auto device() const noexcept -> vk::Device { return device_.get(); }
        [[nodiscard]] auto api() const noexcept -> vke::Api { return api_; }
        [[nodiscard]] auto vendor() const noexcept -> vke::Vendor { return vendor_; }
        [[nodiscard]] auto queue_family() const noexcept -> std::uint32_t { return queue_family_; }
        /** VK_EXT_shader_object is on: vkshd::Objects can bind shaders without pipelines. */
        [[nodiscard]] auto shader_objects() const noexcept -> bool { return shader_objects_; }
        [[nodiscard]] auto deletion() noexcept OWL_LIFETIMEBOUND -> DeletionQueue& { return deletion_; }
        [[nodiscard]] auto queue() noexcept OWL_LIFETIMEBOUND -> GpuQueue& { return queue_; }
        [[nodiscard]] auto cmd_cache() noexcept OWL_LIFETIMEBOUND -> CmdCache& { return cmd_cache_; }

        /** vkDeviceWaitIdle also needs every queue externally synchronized: takes the queue lock. */
        [[nodiscard]] auto wait_idle() -> vk::Result;

    private:
        ref_ptr<GpuInstance> instance_;    // first, so released last: its messenger reports leaks found at vkDestroyDevice
        vk::PhysicalDevice   gpu_;
        DeviceOwner          device_;
        GpuQueue             queue_;       // after device_: the handle comes from it
        DeletionQueue        deletion_;    // after queue_: its final flush still locks the queue
        CmdCache             cmd_cache_;   // after device_: its pools die before the device
        vke::Api           api_;
        vke::Vendor        vendor_;
        std::uint32_t      queue_family_;
        bool               shader_objects_;
    };

    class GpuFactory
    {
    public:
        GpuFactory();

        auto app_name(std::string_view name) OWL_LIFETIMEBOUND -> GpuFactory&;
        auto min_api(vke::Api api) noexcept OWL_LIFETIMEBOUND -> GpuFactory&;
        auto validation(bool enabled) noexcept OWL_LIFETIMEBOUND -> GpuFactory&;        ///< Ignored in Release: no layers there
        auto sync_validation(bool enabled) noexcept OWL_LIFETIMEBOUND -> GpuFactory&;   ///< Hazard detection (barriers); slower
        auto presentation(std::span<const char* const> surface_extensions) OWL_LIFETIMEBOUND -> GpuFactory&;
        /** Core features the vkl doesn't need but somebody on its device does. The ones this GPU lacks stay off. */
        auto optional_features(const vk::PhysicalDeviceFeatures& wanted) noexcept OWL_LIFETIMEBOUND -> GpuFactory&;

        [[nodiscard]] auto build() const -> std::expected<ref_ptr<GpuContext>, vke::GpuError>;
        /** The same on an instance that is already there (build_instance's, made by a factory with the same settings). */
        [[nodiscard]] auto build(ref_ptr<GpuInstance> instance) const -> std::expected<ref_ptr<GpuContext>, vke::GpuError>;

        /** Only the instance, for a toolkit that creates the device: see GpuInstance. */
        [[nodiscard]] auto build_instance() const -> std::expected<ref_ptr<GpuInstance>, vke::GpuError>;

    private:
        std::string              app_name_;
        vke::Api                 min_api_;
        bool                     validation_;
        bool                     sync_validation_;
        std::vector<const char*> instance_exts_;
        bool                     present_;
        vk::PhysicalDeviceFeatures optional_;
    };
}
