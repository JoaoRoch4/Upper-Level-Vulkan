#include "picture_node.hpp"
#include <vkqt/quick.hpp>
#include <vkl/gpu_global.hpp>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <array>
#include <bit>
#include <utility>

namespace vkqt
{
    namespace
    {
        /**
         * Qt can't ask a device made by others which features are on: it takes
         * every one the GPU has as enabled, as they are on a device of its own.
         * All but the one it leaves off too, because it slows every buffer read.
         */
        consteval auto assumed_by_qt() -> vk::PhysicalDeviceFeatures
        {
            std::array<vk::Bool32, sizeof(vk::PhysicalDeviceFeatures) / sizeof(vk::Bool32)> flags{};
            flags.fill(vk::True);
            return std::bit_cast<vk::PhysicalDeviceFeatures>(flags).setRobustBufferAccess(vk::False);
        }
        static_assert(assumed_by_qt().wideLines == vk::True && assumed_by_qt().robustBufferAccess == vk::False);

        /** The window draws with Vulkan, and on the vkl's device: the only place a picture of ours exists. */
        auto on_our_device(QQuickWindow& window) -> bool
        {
            const QSGRendererInterface* renderer = window.rendererInterface();
            if (!vkl::global::gpu || renderer->graphicsApi() != QSGRendererInterface::Vulkan) return false;
            const auto* device = static_cast<const VkDevice*>(renderer->getResource(&window, QSGRendererInterface::DeviceResource));
            return device != nullptr && *device == vkl::c(vkl::global::gpu->device());
        }
    }

    // ───────────── Quick ─────────────

    auto Quick::start(vkl::GpuFactory factory) -> std::expected<std::unique_ptr<Quick>, vke::GpuError>
    {
        auto instance = Instance::create(std::move(factory.optional_features(assumed_by_qt())));
        if (!instance) return std::unexpected{ instance.error() };
        auto gpu = (*instance)->factory().build((*instance)->gpu_instance());
        if (!gpu) return std::unexpected{ gpu.error() };
        if (auto ready = vkl::global::init(std::move(*gpu)); !ready) return std::unexpected{ ready.error() };

        QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
        if (qEnvironmentVariableIsEmpty("QSG_RENDER_LOOP")) qputenv("QSG_RENDER_LOOP", "basic");   // see the class: the queue

        auto quick = std::make_unique<Quick>(Key{}, std::move(*instance));
        QGuiApplication::instance()->installEventFilter(quick.get());
        return quick;
    }

    Quick::Quick(Key, std::unique_ptr<Instance> instance)
        : instance_{ std::move(instance) }
        , device_{ QQuickGraphicsDevice::fromDeviceObjects(vkl::c(vkl::global::gpu->gpu()), vkl::c(vkl::global::gpu->device()),
                                                           static_cast<int>(vkl::global::gpu->queue_family())) }
    {
    }

    Quick::~Quick()
    {
        vkl::global::shutdown();   // instance_ goes after it: the device must die before the VkInstance
    }

    /** The native window was just created; the scene graph starts later, when the window is first exposed. */
    auto Quick::eventFilter(QObject* watched, QEvent* event) -> bool
    {
        if (event->type() == QEvent::PlatformSurface
            && static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated)
            if (auto* window = qobject_cast<QQuickWindow*>(watched))
            {
                window->setVulkanInstance(&instance_->qt());
                window->setGraphicsDevice(device_);
            }
        return QObject::eventFilter(watched, event);
    }

    // ───────────── Item ─────────────

    Item::Item(QQuickItem* parent)
        : QQuickItem{ parent }
        , driver_{}
        , failed_{ false }
    {
        setFlag(ItemHasContents);
    }

    auto Item::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) -> QSGNode*
    {
        // Qt hands back what the last call returned. Destroying it takes it out of the scene
        std::unique_ptr<detail::PictureNode> node{ static_cast<detail::PictureNode*>(old) };
        if (failed_) return nullptr;
        if (size().isEmpty())
        {
            if (node) node->setRect(QRectF{});   // nothing to show, but the pipelines stay for when there is
            return node.release();
        }

        // Runs on the render thread with the GUI thread stopped: 'failed_' is safe to write,
        // but QML may only hear about it later, from its own thread
        const auto refuse = [this](const QString& why) -> QSGNode* {
            failed_ = true;
            QMetaObject::invokeMethod(this, [this, why] { setDriver(why); }, Qt::QueuedConnection);
            return nullptr;
        };

        if (!node)
        {
            if (!on_our_device(*window()))
                return refuse(detail::report({ .kind = ErrorKind::Vulkan, .message = "this window isn't on the vkl's device: call vkqt::Quick::start() first" }));
            auto painter = make_painter({ .format = vk::Format::eR8G8B8A8Unorm, .samples = detail::samples });
            if (!painter) return refuse(detail::report(painter.error()));
            node = std::make_unique<detail::PictureNode>(*window(), std::move(*painter));
            connect(node.get(), &detail::PictureNode::drawn, this, &Item::setDriver, Qt::QueuedConnection);
            connect(node.get(), &detail::PictureNode::failed, this, &Item::giveUp, Qt::QueuedConnection);
        }

        sync(node->painter());
        if (auto ready = node->prepare(boundingRect(), window()->effectiveDevicePixelRatio()); !ready)
            return refuse(detail::report(ready.error()));
        return node.release();
    }

    void Item::geometryChange(const QRectF& now, const QRectF& before)
    {
        QQuickItem::geometryChange(now, before);
        if (now.size() != before.size()) update();   // moving it needs no new picture
    }

    void Item::itemChange(ItemChange change, const ItemChangeData& data)
    {
        QQuickItem::itemChange(change, data);
        if (change == ItemDevicePixelRatioHasChanged) update();   // another screen: another size in pixels
    }

    void Item::giveUp(const QString& why)
    {
        failed_ = true;
        setDriver(why);
        update();   // takes the node out
    }

    void Item::setDriver(const QString& driver)
    {
        if (driver_ == driver) return;
        driver_ = driver;
        Q_EMIT driverChanged();
    }
}
