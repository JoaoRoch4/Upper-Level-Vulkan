#pragma once
#include "instance.hpp"
#include "painter.hpp"
#include <QString>
#include <QVulkanWindow>
#include <memory>

namespace vkqt
{
    namespace detail
    {
        class WindowFrames;
    }

    /**
     * A window drawn by the vkl alone, without QML: a QVulkanWindow.
     *
     *   auto vulkan = vkqt::Instance::create(vkl::GpuFactory{}.app_name("viewer"));
     *   PictureWindow window{ **vulkan };   // a vkqt::Window
     *   window.show();
     *
     * Call requestUpdate() when the picture changes. Qt makes the device, with
     * what the vkl needs, and the window puts it in vkl::global while it is
     * there: one such window at a time, and never next to vkqt::Quick.
     *
     * Recent validation layers complain about Qt here, now and then
     * (VUID-vkQueueSubmit-pSignalSemaphores-00067): QVulkanWindow in 6.12.1 has a
     * present semaphore for each frame, not for each swapchain image. Qt Quick doesn't.
     */
    class Window : public QVulkanWindow
    {
        Q_OBJECT

    public:
        explicit Window(Instance& instance OWL_LIFETIMEBOUND, QWindow* parent = nullptr);
        ~Window() override;

        /** The GPU and its Vulkan version once the first frame is recorded, or why nothing is drawn. */
        [[nodiscard]] auto driver() const -> QString { return driver_; }

        auto createRenderer() -> QVulkanWindowRenderer* final;

    Q_SIGNALS:
        void driverChanged();

    protected:
        /** Once there is a device: pipelines, textures. */
        [[nodiscard]] virtual auto make_painter(const Surface& surface) -> Result<std::unique_ptr<Painter>> = 0;
        /** Before each frame: hand the window's state to the painter make_painter() returned. */
        virtual void sync(Painter& painter) = 0;

    private:
        friend class detail::WindowFrames;

        void setDriver(const QString& driver);

        Instance&                         instance_;
        std::unique_ptr<vkl::DeviceNeeds> needs_;   // Qt creates the device from these; empty without a GPU
        vkl::GpuChoice                    gpu_;
        QString                           driver_;
    };
}
