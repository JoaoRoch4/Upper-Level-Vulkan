#pragma once
#include "alloc.hpp"
#include "command_pool.hpp"
#include <filesystem>
#include <span>

namespace vke
{
    enum class ColorSpace : std::uint8_t
    {
        Srgb,     ///< Color images (photos, UI): sampler converts to linear automatically
        Linear,   ///< Data images (normal maps, masks): bytes used as-is
    };

    enum class TextureError : std::uint8_t
    {
        DecodeFailed,
        BadSize,
        AllocFailed,
        UploadFailed,
        ViewFailed,
        Unsupported,   ///< A KTX2 this build (no "ktx" feature) or this GPU can't use
    };

    constexpr auto to_string(TextureError e) noexcept -> std::string_view
    {
        switch (e)
        {
            case TextureError::DecodeFailed: return "image decode failed";
            case TextureError::BadSize:      return "pixel span doesn't match extent";
            case TextureError::AllocFailed:  return "GPU allocation failed";
            case TextureError::UploadFailed: return "upload submission failed";
            case TextureError::ViewFailed:   return "image view creation failed";
            case TextureError::Unsupported:  return "texture format not supported by this build or GPU";
        }
        std::unreachable();
    }
}

namespace vkl
{
    class GpuTexture final : public RefCounted<GpuTexture>
    {
    public:
        class Key { Key() = default; friend class TextureFactory; };
        using vram_tag = void;   // vram_unique_ptr<GpuTexture>::adopt(std::move(*factory.load(...)))

        GpuTexture(Key, ref_ptr<GpuImage> image, vk::ImageView view) noexcept;
        ~GpuTexture();

        [[nodiscard]] auto image() const noexcept -> vk::Image { return image_->image(); }
        [[nodiscard]] auto view() const noexcept -> vk::ImageView { return view_; }
        [[nodiscard]] auto extent() const noexcept -> vk::Extent2D { return image_->state().extent(); }
        [[nodiscard]] auto format() const noexcept -> vk::Format { return image_->state().format(); }
        [[nodiscard]] auto mips() const noexcept -> std::uint32_t { return image_->state().mips(); }
        /** Tracked state: blit_fit and use() derive barriers from it. Rests in ShaderRead. */
        [[nodiscard]] auto state() noexcept -> ImageState& { return image_->state(); }

    private:
        ref_ptr<GpuImage>   image_;   // released after the destructor body: the view is retired first
        vk::ImageView       view_;    // owned: retired in the destructor, not destroyed directly
    };

    class TextureFactory
    {
    public:
        [[nodiscard]] static auto create(ref_ptr<Allocator> alloc) -> std::expected<TextureFactory, vk::Result>;

        /**
         * PNG/JPEG (stb, 'space' picks sRGB or UNORM) or .ktx2 (libktx, the
         * "ktx" feature): its own format and every mip; a Basis payload is
         * transcoded to BC7, then ASTC 4x4, then RGBA8, whichever the GPU samples.
         */
        [[nodiscard]] auto load(const std::filesystem::path& path, vke::ColorSpace space = vke::ColorSpace::Srgb)
            -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>;

        [[nodiscard]] auto from_rgba(std::span<const std::uint8_t> pixels, vk::Extent2D extent, vke::ColorSpace space,
                                     std::string_view label = {})
            -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>;

    private:
        TextureFactory(ref_ptr<Allocator> alloc, ref_ptr<CommandPool> pool) noexcept;

        [[nodiscard]] auto load_ktx2(const std::filesystem::path& path) -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>;
        [[nodiscard]] auto stage(std::span<const std::byte> bytes) -> std::expected<ref_ptr<GpuBuffer>, vke::TextureError>;
        [[nodiscard]] auto finish(const GpuBuffer& staging, const ImageDesc& desc, std::span<const vk::BufferImageCopy> regions)
            -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>;
        [[nodiscard]] auto upload(const GpuBuffer& staging, GpuImage& image, std::span<const vk::BufferImageCopy> regions) -> bool;

        ref_ptr<Allocator>   alloc_;
        ref_ptr<CommandPool> pool_;
    };
}
