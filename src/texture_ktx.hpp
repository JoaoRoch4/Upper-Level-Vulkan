#pragma once
// Private to libvkl: the only header that knows libktx exists (texture_ktx.cpp).
#include <vkl/texture_factory.hpp>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

struct ktxTexture2;   // libktx's C struct: complete only in texture_ktx.cpp

namespace vkl::detail
{
    struct KtxDeleter
    {
        void operator()(ktxTexture2* texture) const noexcept;
    };

    /** A KTX2 file read (and transcoded) on the CPU: bytes to stage, one copy region per mip. */
    struct KtxImage
    {
        std::unique_ptr<ktxTexture2, KtxDeleter> texture;   // owns 'bytes'
        vk::Format                               format;    // after transcoding: what the image is created with
        vk::Extent2D                             extent;    // mip 0
        std::uint32_t                            mips;
        std::span<const std::byte>               bytes;     // every level, at the offsets in 'regions'
        std::vector<vk::BufferImageCopy>         regions;
    };

    /**
     * Reads a 2D KTX2 (one layer, one face). A Basis payload (ETC1S/UASTC)
     * is transcoded to the best family this GPU samples; a plain format must
     * be sampleable as it is. Zstd supercompression is inflated by libktx.
     */
    [[nodiscard]] auto read_ktx2(const std::filesystem::path& path, vk::PhysicalDevice gpu)
        -> std::expected<KtxImage, vke::TextureError>;
}
