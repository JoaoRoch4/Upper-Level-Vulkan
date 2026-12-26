// KTX2 textures for vkg, over the libktx (VKL_KTX).
#include "gl.hpp"

#if VKL_KTX
#include <ktx.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <format>
#include <memory>
#include <optional>
#include <vector>

namespace vkg
{
#if VKL_KTX
    namespace
    {
        /** Owner of a ktxTexture2: the libktx hands back a C object. */
        struct DestroyKtx
        {
            void operator()(ktxTexture2* texture) const noexcept { ktxTexture2_Destroy(texture); }
        };
        using KtxFile = std::unique_ptr<ktxTexture2, DestroyKtx>;

        // The vkFormat values a file may carry as it is (VkFormat, without the Vulkan header)
        struct KtxFormat
        {
            std::uint32_t vk_format;
            Format        format;
        };
        constexpr auto known_formats = std::to_array<KtxFormat>({
            { .vk_format = 37, .format = Format::rgba8 },       // VK_FORMAT_R8G8B8A8_UNORM
            { .vk_format = 43, .format = Format::rgba8 },       // VK_FORMAT_R8G8B8A8_SRGB
            { .vk_format = 97, .format = Format::rgba16f },     // VK_FORMAT_R16G16B16A16_SFLOAT
            { .vk_format = 157, .format = Format::astc_4x4 },   // VK_FORMAT_ASTC_4x4_UNORM_BLOCK
            { .vk_format = 158, .format = Format::astc_4x4 },   // VK_FORMAT_ASTC_4x4_SRGB_BLOCK
            { .vk_format = 171, .format = Format::astc_8x8 },   // VK_FORMAT_ASTC_8x8_UNORM_BLOCK
            { .vk_format = 172, .format = Format::astc_8x8 },   // VK_FORMAT_ASTC_8x8_SRGB_BLOCK
        });

        auto refused(std::string message) -> std::unexpected<Error>
        {
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::move(message) } };
        }

        /** The format the file's bytes are in once read (and transcoded). */
        auto format_of(std::uint32_t vk_format) -> std::optional<Format>
        {
            const auto it = std::ranges::find(known_formats, vk_format, &KtxFormat::vk_format);
            return it == known_formats.end() ? std::nullopt : std::optional{ it->format };
        }
    } // namespace

    auto Texture::from_ktx2(std::span<const std::byte> file, bool repeats) -> Result<Texture>
    {
        if (!ready()) return std::unexpected{ Error{ .kind = ErrorKind::Missing, .message = "vkg::init() first, with the GL context current" } };
        ktxTexture2* raw = nullptr;
        // libktx reads bytes as ktx_uint8_t: the same size as std::byte
        const auto code = ktxTexture2_CreateFromMemory(std::bit_cast<const ktx_uint8_t*>(file.data()), file.size(),
                                                       KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &raw);
        if (code != KTX_SUCCESS) return refused(std::format("not a KTX2 file ({})", ktxErrorString(code)));
        const KtxFile texture{ raw };

        Format format = Format::rgba8;
        if (ktxTexture2_NeedsTranscoding(texture.get()))
        {
            // Basis (UASTC or ETC1S): to ASTC where the GPU samples it, else to plain RGBA
            format          = supports(Format::astc_4x4) ? Format::astc_4x4 : Format::rgba8;
            const auto into = format == Format::astc_4x4 ? KTX_TTF_ASTC_4x4_RGBA : KTX_TTF_RGBA32;
            if (const auto why = ktxTexture2_TranscodeBasis(texture.get(), into, 0); why != KTX_SUCCESS)
                return refused(std::format("KTX2 transcode: {}", ktxErrorString(why)));
        }
        else if (const auto known = format_of(texture->vkFormat))
        {
            format = *known;
            if (!supports(format))
            {
                // No ASTC here (a computer's GPU): its pixels, decoded on the CPU
                if (const auto why = ktxTexture2_DecodeAstc(texture.get()); why != KTX_SUCCESS)
                    return refused(std::format("KTX2 {} decode: {}", to_string(format), ktxErrorString(why)));
                format = Format::rgba8;
            }
        }
        else
            return refused(std::format("KTX2 vkFormat {} isn't RGBA8, RGBA16F, ASTC 4x4 or ASTC 8x8", texture->vkFormat));
        if (texture->numLayers != 1 || texture->numFaces != 1 || texture->baseDepth != 1)
            return refused("KTX2 with layers, faces or depth: only a 2D picture is drawn");

        // Each level's bytes stay in the libktx's buffer until Texture::create has copied them to the GPU
        const ktx_uint8_t*    data = ktxTexture_GetData(ktxTexture(texture.get()));
        const ktx_size_t      size = ktxTexture_GetDataSize(ktxTexture(texture.get()));
        std::vector<Level>    levels;
        levels.reserve(texture->numLevels);
        for (ktx_uint32_t i = 0; i < texture->numLevels; ++i)
        {
            ktx_size_t offset = 0;
            if (ktxTexture_GetImageOffset(ktxTexture(texture.get()), i, 0, 0, &offset) != KTX_SUCCESS)
                return refused(std::format("KTX2 level {} has no offset", i));
            const ktx_size_t bytes = ktxTexture_GetImageSize(ktxTexture(texture.get()), i);
            if (offset > size || bytes > size - offset) return refused(std::format("KTX2 level {} runs past the file", i));
            const auto whole = std::span{ std::bit_cast<const std::byte*>(data), size };
            levels.push_back(Level{ .width  = std::max(1U, texture->baseWidth >> i),
                                    .height = std::max(1U, texture->baseHeight >> i),
                                    .bytes  = whole.subspan(offset, bytes) });
        }
        return create(Desc{ .width = texture->baseWidth, .height = texture->baseHeight, .format = format, .levels = levels, .repeats = repeats });
    }
#else
    auto Texture::from_ktx2(std::span<const std::byte>, bool) -> Result<Texture>
    {
        return std::unexpected{ Error{ .kind = ErrorKind::Missing, .message = "vkg was built without VKL_KTX" } };
    }
#endif
} // namespace vkg
