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

    class GpuContext final : public RefCounted<GpuContext>
    {
    public:
        class Key { Key() = default; friend class GpuFactory; };   // passkey: only the factory can make one

        GpuContext(Key, vk::UniqueInstance instance, vk::UniqueDebugUtilsMessengerEXT messenger,
                   vk::PhysicalDevice gpu, vk::UniqueDevice device,
                   vke::Api api, vke::Vendor vendor, std::uint32_t queue_family, bool shader_objects) noexcept;

        [[nodiscard]] auto instance() const noexcept -> vk::Instance { return instance_.get(); }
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
        vk::UniqueInstance               instance_;    // declared first so it is destroyed last
        vk::UniqueDebugUtilsMessengerEXT messenger_;   // outlives the device: reports leaks found at vkDestroyDevice
        vk::PhysicalDevice               gpu_;
        vk::UniqueDevice                 device_;
        GpuQueue                         queue_;       // after device_: the handle comes from it
        DeletionQueue                    deletion_;    // after queue_: its final flush still locks the queue
        CmdCache                         cmd_cache_;   // after device_: its pools die before the device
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

        [[nodiscard]] auto build() const -> std::expected<ref_ptr<GpuContext>, vke::GpuError>;

    private:
        std::string              app_name_;
        vke::Api                 min_api_;
        bool                     validation_;
        bool                     sync_validation_;
        std::vector<const char*> instance_exts_;
        bool                     present_;
    };
}
