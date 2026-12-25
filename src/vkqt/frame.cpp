#include "frame.hpp"
#include <vkl/gpu_global.hpp>
#include <vkl/vk_names.hpp>
#include <QDebug>
#include <format>
#include <string>
#include <string_view>

namespace vkqt::detail
{
    namespace
    {
        auto refused(std::string_view call, vk::Result result) -> Error
        {
            return Error{ .kind = ErrorKind::Vulkan, .message = std::format("{}: {}", call, vk::to_string(result)) };
        }
    }

    auto Attachment::create(const vkl::ImageDesc& desc) -> Result<vkl::ref_ptr<Attachment>>
    {
        auto image = vkl::global::alloc->create_image(desc);
        if (!image) return std::unexpected{ refused("vkCreateImage", image.error()) };

        const auto view_info = vk::ImageViewCreateInfo{}
                                   .setImage((*image)->image())
                                   .setViewType(vk::ImageViewType::e2D)
                                   .setFormat(desc.format)
                                   .setSubresourceRange(vkl::color_range);
        auto [result, view] = vkl::global::gpu->device().createImageViewUnique(view_info);
        if (result != vk::Result::eSuccess) return std::unexpected{ refused("vkCreateImageView", result) };
        return vkl::make_ref<Attachment>(Key{}, std::move(*image), std::move(view));
    }

    Attachment::Attachment(Key, vkl::ref_ptr<vkl::GpuImage> image, vk::UniqueImageView view) noexcept
        : image_{ std::move(image) }
        , view_{ std::move(view) }
    {
    }

    auto record(vkl::Cmd cmd, Painter& painter, Attachment& many, vkl::ImageState& picture, vk::ImageView picture_view,
                const Canvas& canvas) -> Result<void>
    {
        const auto label = cmd.label("vkqt picture");
        if (auto ready = painter.prepare(cmd, canvas); !ready) return ready;
        cmd.use(many.state(), vke::Use::ColorTarget);
        cmd.use(picture, vke::Use::ColorTarget);
        const auto pass = cmd.render({
            .view    = many.view(),
            .extent  = canvas.extent,
            .clear   = vk::ClearColorValue{ 0.0F, 0.0F, 0.0F, 0.0F },   // transparent: Qt blends the picture over the scene
            .resolve = picture_view,
        });
        return painter.paint(cmd, canvas);
    }

    auto describe(const vkl::GpuContext& gpu) -> QString
    {
        const auto props = gpu.gpu().getProperties();
        return QString::fromStdString(
            std::format("{} | Vulkan {}", std::string_view{ props.deviceName.data() }, vkl::version(gpu.api())));
    }

    auto report(const Error& error) -> QString
    {
        qWarning().noquote() << "vkqt:" << QString::fromStdString(error.report());
        return QString::fromStdString(error.message);
    }
}
