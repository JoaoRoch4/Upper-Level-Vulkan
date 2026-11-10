// libktx lives here and nowhere else: its header defines function-like macros
// (ktxTexture_Destroy...), so this file is kept out of the unity build.
#include "texture_ktx.hpp"
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <algorithm>
#include <ktx.h>

namespace vkl::detail
{
    void KtxDeleter::operator()(ktxTexture2* texture) const noexcept
    {
        ktxTexture2_Destroy(texture);
    }

    namespace
    {
        /** The GPU can copy into an optimal-tiling image of this format and sample it. */
        auto samples(vk::PhysicalDevice gpu, vk::Format format) -> bool
        {
            const vk::FormatFeatureFlags features = gpu.getFormatProperties(format).optimalTilingFeatures;
            constexpr vk::FormatFeatureFlags needed = vk::FormatFeatureFlagBits::eSampledImage | vk::FormatFeatureFlagBits::eTransferDst;
            return (features & needed) == needed;
        }

        /**
         * Where a Basis payload goes: BC7 (desktop GPUs, lavapipe), else ASTC
         * 4x4 (phones), else plain RGBA8, which every GPU samples. BC7 and
         * ASTC keep a quarter of RGBA8's memory.
         */
        auto transcode_target(vk::PhysicalDevice gpu) -> ktx_transcode_fmt_e
        {
            if (samples(gpu, vk::Format::eBc7UnormBlock)) return KTX_TTF_BC7_RGBA;
            if (samples(gpu, vk::Format::eAstc4x4UnormBlock)) return KTX_TTF_ASTC_4x4_RGBA;
            return KTX_TTF_RGBA32;
        }
    }

    auto read_ktx2(const std::filesystem::path& path, vk::PhysicalDevice gpu) -> std::expected<KtxImage, vke::TextureError>
    {
        ktxTexture2* raw = nullptr;
        if (const KTX_error_code r = ktxTexture2_CreateFromNamedFile(path.string().c_str(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &raw);
            r != KTX_SUCCESS)
        {
            APP_LOG("[tex] {}: {}", path.string(), ktxErrorString(r));
            return std::unexpected{ vke::TextureError::DecodeFailed };
        }
        std::unique_ptr<ktxTexture2, KtxDeleter> texture{ raw };

        // A plain 2D texture is what vkl samples: cube maps, arrays and 3D need other views
        if (texture->numDimensions != 2 || texture->numLayers != 1 || texture->numFaces != 1 || texture->baseDepth != 1)
        {
            APP_LOG("[tex] {}: only 2D, one layer, one face", path.string());
            return std::unexpected{ vke::TextureError::Unsupported };
        }

        if (ktxTexture2_NeedsTranscoding(texture.get()))
        {
            const ktx_transcode_fmt_e target = transcode_target(gpu);
            if (const KTX_error_code r = ktxTexture2_TranscodeBasis(texture.get(), target, 0); r != KTX_SUCCESS)
            {
                APP_LOG("[tex] {}: transcode: {}", path.string(), ktxErrorString(r));
                return std::unexpected{ vke::TextureError::DecodeFailed };
            }
        }

        // vkFormat is VkFormat's value; after transcoding libktx sets the matching one (sRGB kept)
        const auto format = static_cast<vk::Format>(texture->vkFormat);
        if (format == vk::Format::eUndefined || !samples(gpu, format))
        {
            APP_LOG("[tex] {}: {} can't be sampled on this GPU", path.string(), vk::to_string(format));
            return std::unexpected{ vke::TextureError::Unsupported };
        }

        const vk::Extent2D extent{ texture->baseWidth, texture->baseHeight };
        std::vector<vk::BufferImageCopy> regions;
        regions.reserve(texture->numLevels);
        for (std::uint32_t level = 0; level < texture->numLevels; ++level)
        {
            ktx_size_t offset = 0;   // KTX2 aligns each level to the texel block and to 4: a valid bufferOffset
            if (ktxTexture2_GetImageOffset(texture.get(), level, 0, 0, &offset) != KTX_SUCCESS)
                return std::unexpected{ vke::TextureError::DecodeFailed };
            regions.emplace_back(offset, 0, 0,   // tightly packed rows (block rows for compressed formats)
                                 color_level(level), vk::Offset3D{ 0, 0, 0 },
                                 vk::Extent3D{ std::max(extent.width >> level, 1U), std::max(extent.height >> level, 1U), 1 });
        }

        const auto bytes = std::as_bytes(std::span{ texture->pData, texture->dataSize });
        return KtxImage{ std::move(texture), format, extent, static_cast<std::uint32_t>(regions.size()), bytes, std::move(regions) };
    }
}
