#include <vkl/texture_factory.hpp>
#include <vkl/barrier.hpp>
#include <vkl/build.hpp>
#include <vkl/debug.hpp>
#include <vkl/log.hpp>
#include <vkl/make.hpp>
#include <vkl/profile.hpp>
#include <vkl/vk_names.hpp>
#include <cstring>
#include <stb_image.h>   // declarations only; the implementation lives in stb_impl.cpp

namespace
{
    /** Owning handle for stb's malloc'd pixels; freed with stb's own function. */
    using StbPixels = std::unique_ptr<stbi_uc, decltype([](stbi_uc* p) { stbi_image_free(static_cast<void*>(p)); })>;
}

namespace vkl
{
    GpuTexture::GpuTexture(Key, ref_ptr<GpuImage> image, vk::ImageView view) noexcept
        : image_{ std::move(image) }
        , view_{ view }
    {
    }

    /** View goes into the queue first; image_ is released next and queues the image behind it (FIFO). */
    GpuTexture::~GpuTexture()
    {
        image_->owner()->context()->deletion().retire(view_);
    }

    TextureFactory::TextureFactory(ref_ptr<Allocator> alloc, ref_ptr<CommandPool> pool) noexcept
        : alloc_{ std::move(alloc) }
        , pool_{ std::move(pool) }
    {
    }

    /** One-shot command pool dedicated to uploads. */
    auto TextureFactory::create(ref_ptr<Allocator> alloc) -> std::expected<TextureFactory, vk::Result>
    {
        auto pool = CommandPool::create(alloc->context(), vke::PoolUsage::OneShot);
        if (!pool) return std::unexpected{ pool.error() };
        return TextureFactory{ std::move(alloc), std::move(*pool) };
    }

    /**
     * Decodes a PNG and uploads it.
     * Forces 4 channels: RGB8 is rarely a valid sampled format, RGBA8 always is.
     */
    auto TextureFactory::load(const std::filesystem::path& path, vke::ColorSpace space)
        -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>
    {
        const profile::Zone zone{ "texture load" };
        int width{ 0 };
        int height{ 0 };
        int channels{ 0 };   // original channel count, ignored since we force RGBA
        const StbPixels pixels{ stbi_load(path.string().c_str(), &width, &height, &channels,
                                          static_cast<int>(STBI_rgb_alpha)) };
        if (!pixels)
        {
            APP_LOG("[tex] {}: {}", path.string(), stbi_failure_reason());
            return std::unexpected{ vke::TextureError::DecodeFailed };
        }

        const std::size_t  bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U;
        const vk::Extent2D extent{ static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height) };

        // The label (a filename allocation) is only built when debug names exist at all
        std::string label{};
        if constexpr (build::debug) label = path.filename().string();

        APP_LOG("[tex] {} {}x{} ({} channels in file)", path.string(), width, height, channels);
        return from_rgba({ pixels.get(), bytes }, extent, space, label);
    }

    /**
     * Uploads tightly packed RGBA8 pixels into a new device-local texture.
     * Staging buffer lives only for this call; the upload is synchronous.
     */
    auto TextureFactory::from_rgba(std::span<const std::uint8_t> pixels, vk::Extent2D extent, vke::ColorSpace space,
                                   std::string_view label) -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>
    {
        const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(extent.width)
                                   * static_cast<vk::DeviceSize>(extent.height) * 4U;
        if (pixels.size() != bytes) return std::unexpected{ vke::TextureError::BadSize };

        auto staging = alloc_->create_buffer({
            .size   = bytes,
            .usage  = BufferUsage::eTransferSrc,
            .memory = vke::Memory::Upload,
            .name   = "texture staging",
        });
        if (!staging) return std::unexpected{ vke::TextureError::AllocFailed };

        // uint8 -> std::byte span: memcpy avoids an element-wise conversion
        std::memcpy((*staging)->mapped().data(), pixels.data(), pixels.size());

        const vk::Format format = space == vke::ColorSpace::Srgb ? vk::Format::eR8G8B8A8Srgb
                                                                 : vk::Format::eR8G8B8A8Unorm;
        auto image = alloc_->create_image({
            .extent = extent,
            .format = format,
            // copied into, sampled, and usable as a blit source (blit_fit)
            .usage  = ImageUsage::eTransferDst | ImageUsage::eTransferSrc | ImageUsage::eSampled,
            .name   = label,
        });
        if (!image) return std::unexpected{ vke::TextureError::AllocFailed };

        if (!upload(**staging, **image)) return std::unexpected{ vke::TextureError::UploadFailed };

        const auto view_info = vk::ImageViewCreateInfo{}
                                   .setImage((*image)->image())
                                   .setViewType(vk::ImageViewType::e2D)
                                   .setFormat(format)
                                   .setSubresourceRange(color_range);
        auto view = make(alloc_->context()->device(), view_info, "{} view", label);
        if (!view) return std::unexpected{ vke::TextureError::ViewFailed };   // the failure is recorded for diagnose()

        // release(): the texture takes over the view; its destructor retires it
        return make_ref<GpuTexture>(GpuTexture::Key{}, std::move(*image), view->release());
    }   // staging released here: the fence wait guarantees the GPU is done with it

    /**
     * The whole upload is just "what to record"; the pool handles submit and wait.
     * The image's state derives both barriers: Undefined -> CopyDst -> ShaderRead,
     * where every texture rests between frames.
     */
    auto TextureFactory::upload(const GpuBuffer& staging, GpuImage& image) -> bool
    {
        ImageState& state = image.state();
        return pool_->submit_now([&](vk::CommandBuffer cmd) {
            state.use(cmd, vke::Use::CopyDst);

            const vk::Extent2D        size = state.extent();
            const vk::BufferImageCopy region{
                0, 0, 0,       // buffer offset, row length, height: 0 = tightly packed
                color_layer,   // mip 0, layer 0, 1 layer
                { 0, 0, 0 },
                { size.width, size.height, 1 },
            };
            cmd.copyBufferToImage(staging.buffer(), state.image(), Layout::eCopyDst, region);

            state.use(cmd, vke::Use::ShaderRead);
        }).has_value();
    }
}
