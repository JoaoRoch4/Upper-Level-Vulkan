#include <vkl/loader.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_meta.hpp>
#include <mutex>

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE   // defines the global vk:: dispatcher; exactly one .cpp

namespace
{
    std::once_flag g_once;
    bool           g_ok{ false };
}

namespace vkl::loader
{
    /**
     * Loads the Vulkan loader once per process; later calls are no-ops.
     * Pass SDL's vkGetInstanceProcAddr so SDL and volk share one libvulkan.
     * Without it, volk dlopens libvulkan.so.1 by itself.
     */
    auto init(PFN_vkGetInstanceProcAddr custom) -> bool
    {
        std::call_once(g_once, [custom] {
            if (custom != nullptr)
            {
                volkInitializeCustom(custom);
                g_ok = true;
            }
            else
            {
                g_ok = result(volkInitialize()) == vk::Result::eSuccess;
            }
            if (g_ok) dispatcher().init(vkGetInstanceProcAddr);   // volk's pointer feeds Vulkan-Hpp
            APP_LOG("[loader] volk {}", g_ok ? "ready" : "failed: no libvulkan");
        });
        return g_ok;
    }

    /** Instance-level functions only; device functions come later, straight from the driver. */
    void load_instance(vk::Instance instance)
    {
        volkLoadInstanceOnly(c(instance));
        dispatcher().init(instance);
    }

    /**
     * Device functions fetched with vkGetDeviceProcAddr: calls skip the loader trampoline.
     * Global table: valid for a single VkDevice (use volkLoadDeviceTable for more).
     */
    void load_device(vk::Device device)
    {
        volkLoadDevice(c(device));
        dispatcher().init(device);
    }
}
