#pragma once
#include <vkl/gpu_factory.hpp>
#include <QVulkanInstance>
#include <expected>
#include <memory>

namespace vkqt
{
    /**
     * One VkInstance for the vkl and for Qt, able to show windows on the
     * platform the app runs on. Create it after the QGuiApplication, and
     * destroy it after the windows.
     */
    class Instance
    {
    public:
        class Key { Key() = default; friend class Instance; };   // only create() makes one

        /** 'factory': the app's name, validation... The surface extensions are filled in here. */
        [[nodiscard]] static auto create(vkl::GpuFactory factory = {}) -> std::expected<std::unique_ptr<Instance>, vke::GpuError>;

        Instance(Key, vkl::GpuFactory factory, vkl::ref_ptr<vkl::GpuInstance> instance);
        Instance(const Instance&) = delete;   // Qt's windows point at qt_
        auto operator=(const Instance&) -> Instance& = delete;
        ~Instance() = default;

        [[nodiscard]] auto factory() const noexcept OWL_LIFETIMEBOUND -> const vkl::GpuFactory& { return factory_; }
        [[nodiscard]] auto gpu_instance() const noexcept OWL_LIFETIMEBOUND -> const vkl::ref_ptr<vkl::GpuInstance>& { return gpu_instance_; }
        [[nodiscard]] auto qt() noexcept OWL_LIFETIMEBOUND -> QVulkanInstance& { return qt_; }   ///< For QWindow::setVulkanInstance

    private:
        vkl::GpuFactory                factory_;
        vkl::ref_ptr<vkl::GpuInstance> gpu_instance_;   // before qt_, which only borrows the handle
        QVulkanInstance                qt_;
    };
}
