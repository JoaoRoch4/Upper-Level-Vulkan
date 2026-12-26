#pragma once
#include "alloc.hpp"
#include "command_pool.hpp"
#include <algorithm>
#include <array>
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
        NotSampled,
    };

    /** How a texture's pixels are packed: each a row of vkl::packings. */
    enum class Packing : std::uint8_t
    {
        Rgba8,   ///< 4 bytes a pixel: every GPU
        Bc1,     ///< Half a byte a pixel, with no alpha or one bit of it: a desktop's GPU, as the next ones
        Bc3,     ///< A byte a pixel, the alpha apart
        Bc7,     ///< A byte a pixel, the best of them (vkl::bc7 makes it)
        Rgba16f, ///< Half floats, 8 bytes a pixel: light brighter than white, as an EXR's. Every GPU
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
            case TextureError::NotSampled:   return "this GPU doesn't sample that format";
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
        /** Tracked state: blit_fit and use() derive barriers from it. Rests in ShaderRead. */
        [[nodiscard]] auto state() noexcept -> ImageState& { return image_->state(); }

    private:
        ref_ptr<GpuImage>   image_;   // released after the destructor body: the view is retired first
        vk::ImageView       view_;    // owned: retired in the destructor, not destroyed directly
    };

    struct PackingInfo
    {
        vke::Packing  packing;
        vk::Format    linear;
        vk::Format    srgb;
        std::uint32_t side;    ///< A block's, in pixels; 1 where each pixel is by itself
        std::uint32_t bytes;   ///< A block's
    };
    inline constexpr std::array packings{
        PackingInfo{ vke::Packing::Rgba8, vk::Format::eR8G8B8A8Unorm, vk::Format::eR8G8B8A8Srgb, 1, 4 },
        PackingInfo{ vke::Packing::Bc1, vk::Format::eBc1RgbaUnormBlock, vk::Format::eBc1RgbaSrgbBlock, 4, 8 },
        PackingInfo{ vke::Packing::Bc3, vk::Format::eBc3UnormBlock, vk::Format::eBc3SrgbBlock, 4, 16 },
        PackingInfo{ vke::Packing::Bc7, vk::Format::eBc7UnormBlock, vk::Format::eBc7SrgbBlock, 4, 16 },
        PackingInfo{ vke::Packing::Rgba16f, vk::Format::eR16G16B16A16Sfloat, vk::Format::eR16G16B16A16Sfloat, 1, 8 },   // floats have no curve
    };
    [[nodiscard]] constexpr auto info(vke::Packing packing) noexcept -> const PackingInfo&
    {
        return packings[static_cast<std::size_t>(packing)];
    }
    static_assert(std::ranges::all_of(packings, [](const PackingInfo& row) { return &info(row.packing) == &row; }));

    /** What one level takes, tightly packed: a block on its edge is whole. */
    [[nodiscard]] constexpr auto level_bytes(vke::Packing packing, vk::Extent2D extent) noexcept -> std::size_t
    {
        const PackingInfo& of = info(packing);
        return std::size_t{ (extent.width + of.side - 1U) / of.side } * ((extent.height + of.side - 1U) / of.side) * of.bytes;
    }
    static_assert(level_bytes(vke::Packing::Rgba8, { 5, 3 }) == 60U && level_bytes(vke::Packing::Bc7, { 5, 3 }) == 32U);
    static_assert(level_bytes(vke::Packing::Bc1, { 1, 1 }) == 8U);

    /** One level of a texture, tightly packed: RGBA8, or what from_levels is told. */
    struct TextureLevel
    {
        std::span<const std::uint8_t> pixels;
        vk::Extent2D                  extent;
    };

    class TextureFactory
    {
    public:
        [[nodiscard]] static auto create(ref_ptr<Allocator> alloc) -> std::expected<TextureFactory, vk::Result>;

        [[nodiscard]] auto load(const std::filesystem::path& path, vke::ColorSpace space = vke::ColorSpace::Srgb)
            -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>;

        [[nodiscard]] auto from_rgba(std::span<const std::uint8_t> pixels, vk::Extent2D extent, vke::ColorSpace space,
                                     std::string_view label = {})
            -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>;

        /**
         * The same with its mips, largest first, each half the one before (mip_extent), in any packing this
         * GPU samples: supports() says whether it does.
         */
        [[nodiscard]] auto from_levels(std::span<const TextureLevel> levels, vke::ColorSpace space,
                                       std::string_view label = {}, vke::Packing packing = vke::Packing::Rgba8)
            -> std::expected<ref_ptr<GpuTexture>, vke::TextureError>;

        /** Whether this GPU samples it, with a smooth filter, and takes copies into it. */
        [[nodiscard]] auto supports(vke::Packing packing) const -> bool;

    private:
        TextureFactory(ref_ptr<Allocator> alloc, ref_ptr<CommandPool> pool) noexcept;

        [[nodiscard]] auto upload(const GpuBuffer& staging, GpuImage& image, std::span<const TextureLevel> levels) -> bool;

        ref_ptr<Allocator>   alloc_;
        ref_ptr<CommandPool> pool_;
    };
}
