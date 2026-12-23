#include <vkqt/instance.hpp>
#include <vkl/vk_meta.hpp>
#include <QByteArrayList>
#include <QVersionNumber>
#include <array>
#include <utility>
#include <vector>

namespace vkqt
{
    namespace
    {
        /**
         * One per window system a Qt platform plugin can be on. The loader offers those
         * it was built for, and turning on one that goes unused costs nothing.
         * Written out: the headers only define the names of the platform being compiled.
         */
        constexpr auto surface_extensions = std::to_array<const char*>({
            "VK_KHR_surface",
            "VK_KHR_wayland_surface",
            "VK_KHR_xcb_surface",
            "VK_KHR_win32_surface",
            "VK_KHR_display",   // Qt's vkkhrdisplay: full screen without a window system
        });
    }

    auto Instance::create(vkl::GpuFactory factory) -> std::expected<std::unique_ptr<Instance>, vke::GpuError>
    {
        const auto offered = QVulkanInstance{}.supportedExtensions();
        std::vector<const char*> wanted;
        for (const char* name : surface_extensions)
            if (offered.contains(QByteArray{ name })) wanted.push_back(name);
        factory.presentation(wanted);

        auto instance = factory.build_instance();
        if (!instance) return std::unexpected{ instance.error() };

        auto made = std::make_unique<Instance>(Key{}, std::move(factory), std::move(*instance));
        if (!made->qt_.create()) return std::unexpected{ vke::GpuError::NoInstance };
        return made;
    }

    /** Qt only gets told about the instance: the vkl made it, and the vkl destroys it. */
    Instance::Instance(Key, vkl::GpuFactory factory, vkl::ref_ptr<vkl::GpuInstance> instance)
        : factory_{ std::move(factory) }
        , gpu_instance_{ std::move(instance) }
        , qt_{}
    {
        const auto api = vkl::version(gpu_instance_->api());
        QByteArrayList extensions;
        for (const char* name : gpu_instance_->extensions()) extensions.append(name);

        qt_.setVkInstance(vkl::c(gpu_instance_->handle()));
        qt_.setApiVersion(QVersionNumber{ static_cast<int>(api.major_version), static_cast<int>(api.minor_version) });
        qt_.setExtensions(extensions);
        qt_.setFlags(QVulkanInstance::NoDebugOutputRedirect);   // the vkl's messenger already reports them
    }
}
