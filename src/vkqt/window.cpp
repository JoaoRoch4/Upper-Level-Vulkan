#include "frame.hpp"
#include <vkqt/window.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/image_state.hpp>
#include <QByteArrayList>
#include <QVulkanWindowRenderer>
#include <array>
#include <cstddef>
#include <utility>

namespace vkqt
{
    namespace detail
    {
        /** The window's frames. Qt calls it on the GUI thread, and has the GPU idle in both release functions. */
        class WindowFrames final : public QVulkanWindowRenderer
        {
        public:
            explicit WindowFrames(Window& window)
                : window_{ window }
                , keeps_{}
                , painter_{}
                , many_{}
            {
            }

            /** Qt made the device from the window's DeviceNeeds: the vkl moves in. */
            void initResources() override
            {
                vkl::GpuChoice gpu = window_.gpu_;
                gpu.queue_family   = window_.graphicsQueueFamilyIndex();   // Qt chose one that can present
                auto context = vkl::GpuContext::adopt(window_.instance_.gpu_instance(),
                                                      { .gpu = gpu, .device = vk::Device{ window_.device() },
                                                        .shader_objects = window_.needs_->shader_objects() });
                if (!context) return refuse(context.error());
                if (auto ready = vkl::global::init(std::move(*context)); !ready) return refuse(ready.error());

                auto painter = window_.make_painter({ .format = static_cast<vk::Format>(window_.colorFormat()), .samples = samples });
                if (!painter) return window_.setDriver(report(painter.error()));
                painter_ = std::move(*painter);
            }

            void initSwapChainResources() override
            {
                if (!painter_) return;
                const QSize size = window_.swapChainImageSize();
                auto many = Attachment::create({
                    .extent  = vk::Extent2D{ static_cast<std::uint32_t>(size.width()), static_cast<std::uint32_t>(size.height()) },
                    .format  = static_cast<vk::Format>(window_.colorFormat()),
                    .usage   = vkl::ImageUsage::eColorAttachment,
                    .samples = samples,
                    .name    = "vkqt samples",
                });
                if (many) many_ = std::move(*many);
                else window_.setDriver(report(many.error()));
            }

            void releaseSwapChainResources() override
            {
                for (vkl::KeepList& keep : keeps_) keep.clear();
                many_ = nullptr;
            }

            void releaseResources() override
            {
                painter_.reset();
                vkl::global::shutdown();   // Qt destroys the device next
            }

            void startNextFrame() override
            {
                // Qt waited for this slot's fence: what the slot held is free
                vkl::KeepList& keep = keeps_[static_cast<std::size_t>(window_.currentFrame())];
                keep.clear();
                const vkl::Cmd cmd{ window_.currentCommandBuffer(), &keep };

                const int   index = window_.currentSwapChainImageIndex();
                const QSize size  = window_.swapChainImageSize();
                const Canvas canvas{
                    .extent = vk::Extent2D{ static_cast<std::uint32_t>(size.width()), static_cast<std::uint32_t>(size.height()) },
                    .pixel_ratio = static_cast<float>(window_.devicePixelRatio()),
                };
                vkl::ImageState picture{ window_.swapChainImage(index), canvas.extent,
                                         static_cast<vk::Format>(window_.colorFormat()), vke::Use::Acquired };
                if (painter_ && many_)
                {
                    window_.sync(*painter_);
                    keep.add(many_);
                    if (auto done = record(cmd, *painter_, *many_, picture, window_.swapChainImageView(index), canvas))
                        window_.setDriver(describe(*vkl::global::gpu));
                    else
                    {
                        window_.setDriver(report(done.error()));
                        many_ = nullptr;   // this frame keeps it; no other is drawn
                    }
                }
                cmd.use(picture, vke::Use::Present);   // also with nothing drawn: Qt presents it either way
                window_.frameReady();
            }

        private:
            void refuse(vke::GpuError error)
            {
                window_.setDriver(report({ .kind = ErrorKind::Vulkan, .message = std::string{ vke::to_string(error) } }));
            }

            Window&                                                              window_;
            std::array<vkl::KeepList, QVulkanWindow::MAX_CONCURRENT_FRAME_COUNT> keeps_;
            std::unique_ptr<Painter>                                             painter_;
            vkl::ref_ptr<Attachment>                                             many_;
        };
    }

    /** Without a GPU for the vkl the window gets no VkInstance, and Qt then never tries to draw. */
    Window::Window(Instance& instance, QWindow* parent)
        : QVulkanWindow{ parent }
        , instance_{ instance }
        , needs_{}
        , gpu_{}
        , driver_{}
    {
        const auto best = instance.gpu_instance()->best_gpu(vke::Api::v1_3, true);
        if (!best)
        {
            driver_ = detail::report({ .kind = ErrorKind::Vulkan, .message = std::string{ vke::to_string(best.error()) } });
            return;
        }
        gpu_   = *best;
        needs_ = std::make_unique<vkl::DeviceNeeds>(gpu_.gpu, gpu_.api);

        QByteArrayList extensions;
        for (const char* name : needs_->extensions()) extensions.append(name);
        setDeviceExtensions(extensions);
        setEnabledFeaturesModifier([this](VkPhysicalDeviceFeatures2& core) { core.pNext = needs_->features(core.pNext); });
        setPreferredColorFormats({ VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM });
        setVulkanInstance(&instance.qt());
        setPhysicalDeviceIndex(static_cast<int>(gpu_.index));   // after the instance: Qt checks it against the GPUs it lists there
    }

    /**
     * Qt lets go of the device when the native window goes, in QVulkanWindow::event().
     * ~QWindow is too late for that: by then the object is no QVulkanWindow anymore.
     */
    Window::~Window()
    {
        destroy();
    }

    auto Window::createRenderer() -> QVulkanWindowRenderer*
    {
        return std::make_unique<detail::WindowFrames>(*this).release();   // Qt deletes it with the window
    }

    void Window::setDriver(const QString& driver)
    {
        if (driver_ == driver) return;
        driver_ = driver;
        Q_EMIT driverChanged();
    }
}
