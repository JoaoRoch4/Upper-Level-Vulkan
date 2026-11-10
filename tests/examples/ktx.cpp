// Example: KTX2 textures through TextureFactory::load, every mip included.
//
//   libktx (CPU)                                vkl (GPU)
//   ────────────                                ─────────
//   read .ktx2, inflate zstd                    staging buffer (VMA)
//   Basis payload? transcode to BC7/ASTC/RGBA8  one copy region per mip
//   level offsets                               barriers for all mips from the Use table
//                                               view over every mip, rests in ShaderRead
//
// The files are written here with libktx itself (no binary assets in the
// repo): plain RGBA8 with 7 mips, the same squeezed into UASTC (a Basis
// payload the loader must transcode), and an ASTC file lavapipe can't sample.
// Each level read back from the GPU must equal what libktx produced.
#include <boost/ut.hpp>
#include <vkl/cmd.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/log.hpp>
#include <vkl/texture_factory.hpp>
#include <vkl/vk_names.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>
#include <ktx.h>

namespace
{
    namespace ut = boost::ut;

    constexpr std::uint32_t side   = 64;
    constexpr std::uint32_t levels = 7;   // 64 32 16 8 4 2 1

    struct KtxFree
    {
        void operator()(ktxTexture2* t) const noexcept { ktxTexture2_Destroy(t); }
    };
    using Ktx = std::unique_ptr<ktxTexture2, KtxFree>;

    /** Extent of one level: halves per level, never below one texel. */
    constexpr auto level_side(std::uint32_t level) noexcept -> std::uint32_t { return std::max(side >> level, 1U); }
    static_assert(level_side(0) == 64U && level_side(6) == 1U);

    /** Bytes of one level: texel blocks of 'block' texels across, 'bytes' each (RGBA8: 1 and 4, BC7: 4 and 16). */
    constexpr auto level_bytes(std::uint32_t level, std::uint32_t block, std::uint32_t bytes) noexcept -> std::size_t
    {
        const std::size_t blocks = (level_side(level) + block - 1U) / block;
        return blocks * blocks * bytes;
    }
    static_assert(level_bytes(0, 1, 4) == 64U * 64U * 4U);
    static_assert(level_bytes(6, 4, 16) == 16U);   // a 1x1 mip is still one whole BC7 block

    /** One level's bytes inside the texture's data, by libktx's own offset (no pointer arithmetic). */
    auto level_span(ktxTexture2* t, std::uint32_t level, std::size_t size) -> std::span<std::uint8_t>
    {
        ktx_size_t offset = 0;
        static_cast<void>(ktxTexture2_GetImageOffset(t, level, 0, 0, &offset));
        return std::span{ t->pData, t->dataSize }.subspan(offset, size);
    }

    /** RGBA8 sRGB, 7 mips; each level a checker whose colors say which level it is. */
    auto make_rgba() -> Ktx
    {
        ktxTextureCreateInfo info{};
        info.vkFormat      = static_cast<ktx_uint32_t>(vk::Format::eR8G8B8A8Srgb);
        info.baseWidth     = side;
        info.baseHeight    = side;
        info.baseDepth     = 1;
        info.numDimensions = 2;
        info.numLevels     = levels;
        info.numLayers     = 1;
        info.numFaces      = 1;
        ktxTexture2* raw   = nullptr;
        if (ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &raw) != KTX_SUCCESS) return nullptr;
        Ktx texture{ raw };
        for (std::uint32_t level = 0; level < levels; ++level)
        {
            const std::uint32_t        n  = level_side(level);
            const std::span<std::uint8_t> px = level_span(texture.get(), level, level_bytes(level, 1, 4));
            for (std::uint32_t i = 0; i < n * n; ++i)
            {
                const bool dark = ((i % n) / 4U + (i / n) / 4U) % 2U == 0U;
                px[i * 4U + 0] = static_cast<std::uint8_t>(dark ? 30U : 200U);
                px[i * 4U + 1] = static_cast<std::uint8_t>(level * 30U);   // the level, readable in a debugger
                px[i * 4U + 2] = static_cast<std::uint8_t>(255U - level * 30U);
                px[i * 4U + 3] = 255;
            }
        }
        return texture;
    }

    /** Copies every level back from the GPU, at the same offsets the file uses. */
    auto read_back(vkl::GpuTexture& texture, ktxTexture2* layout) -> std::vector<std::byte>
    {
        auto readback = vkl::global::alloc->create_buffer({ .size = layout->dataSize, .usage = vkl::BufferUsage::eTransferDst,
                                                            .memory = vke::Memory::Readback, .name = "ktx readback" });
        if (!readback) return {};
        std::vector<vk::BufferImageCopy> regions;
        for (std::uint32_t level = 0; level < texture.mips(); ++level)
        {
            ktx_size_t offset = 0;
            static_cast<void>(ktxTexture2_GetImageOffset(layout, level, 0, 0, &offset));
            regions.emplace_back(offset, 0, 0, vkl::color_level(level), vk::Offset3D{},
                                 vk::Extent3D{ level_side(level), level_side(level), 1 });
        }
        vkl::CmdBuffer cmd;
        cmd.use(texture.state(), vke::Use::CopySrc);   // one barrier covers all 7 mips
        cmd.copyImageToBuffer(texture.image(), vkl::Layout::eCopySrc, (*readback)->buffer(), regions);
        cmd.use(texture.state(), vke::Use::ShaderRead);
        cmd.to_host();
        if (!std::move(cmd).run()) return {};
        const auto mapped = (*readback)->mapped();
        return { mapped.begin(), mapped.end() };
    }

    /** Every level of 'gpu' equals the same level of 'expected' (block layout from 'block' and 'bytes'). */
    auto same_levels(std::span<const std::byte> gpu, ktxTexture2* expected, std::uint32_t block, std::uint32_t bytes) -> bool
    {
        if (gpu.size() != expected->dataSize) return false;
        for (std::uint32_t level = 0; level < levels; ++level)
        {
            ktx_size_t offset = 0;
            static_cast<void>(ktxTexture2_GetImageOffset(expected, level, 0, 0, &offset));
            const std::size_t size = level_bytes(level, block, bytes);
            if (!std::ranges::equal(gpu.subspan(offset, size), std::as_bytes(level_span(expected, level, size)))) return false;
        }
        return true;
    }

    void run(vkl::TextureFactory& textures)
    {
        using ut::operator""_test;
        using ut::that;
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "vkl-ktx-example";
        std::filesystem::create_directories(dir);
        const std::uint32_t before = vkl::debug::stats().errors;

        "rgba8 with 7 mips"_test = [&] {
            const Ktx source = make_rgba();
            ut::expect(source != nullptr) << "libktx creates the texture";
            const auto file = dir / "rgba.ktx2";
            ut::expect(ktxTexture2_WriteToNamedFile(source.get(), file.string().c_str()) == KTX_SUCCESS);

            auto texture = textures.load(file);
            ut::expect(texture.has_value()) << "TextureFactory::load(.ktx2)";
            if (!texture) return;
            ut::expect(that % (*texture)->mips() == levels);
            ut::expect((*texture)->format() == vk::Format::eR8G8B8A8Srgb) << "the file's own format, sRGB kept";
            ut::expect((*texture)->state().current() == vke::Use::ShaderRead) << "rests in ShaderRead";
            ut::expect(same_levels(read_back(**texture, source.get()), source.get(), 1, 4)) << "every mip read back as written";
        };

        "uastc transcoded for the gpu"_test = [&] {
            const Ktx source = make_rgba();
            ktxBasisParams params{};
            params.structSize  = sizeof(params);
            params.uastc       = KTX_TRUE;   // Basis UASTC: the payload no GPU samples directly
            params.threadCount = 1;
            ut::expect(source && ktxTexture2_CompressBasisEx(source.get(), &params) == KTX_SUCCESS) << "encode UASTC";
            const auto file = dir / "uastc.ktx2";
            ut::expect(ktxTexture2_WriteToNamedFile(source.get(), file.string().c_str()) == KTX_SUCCESS);

            auto texture = textures.load(file);
            ut::expect(texture.has_value()) << "UASTC file loads";
            if (!texture) return;
            // lavapipe and desktop GPUs sample BC: the loader's first choice
            ut::expect((*texture)->format() == vk::Format::eBc7SrgbBlock) << "transcoded to BC7, sRGB kept";
            ut::expect(that % (*texture)->mips() == levels);

            // The same file transcoded here, independently: the GPU must hold exactly these blocks
            ktxTexture2* raw = nullptr;
            ut::expect(ktxTexture2_CreateFromNamedFile(file.string().c_str(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &raw) == KTX_SUCCESS);
            const Ktx expected{ raw };
            ut::expect(ktxTexture2_TranscodeBasis(expected.get(), KTX_TTF_BC7_RGBA, 0) == KTX_SUCCESS);
            ut::expect(same_levels(read_back(**texture, expected.get()), expected.get(), 4, 16)) << "every BC7 mip as transcoded";
        };

        "a format the gpu can't sample"_test = [&] {
            ktxTextureCreateInfo info{};
            info.vkFormat      = static_cast<ktx_uint32_t>(vk::Format::eAstc4x4UnormBlock);   // lavapipe: no ASTC
            info.baseWidth     = side;
            info.baseHeight    = side;
            info.baseDepth     = 1;
            info.numDimensions = 2;
            info.numLevels     = 1;
            info.numLayers     = 1;
            info.numFaces      = 1;
            ktxTexture2* raw   = nullptr;
            ut::expect(ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &raw) == KTX_SUCCESS);
            const Ktx astc{ raw };
            const auto file = dir / "astc.ktx2";
            ut::expect(ktxTexture2_WriteToNamedFile(astc.get(), file.string().c_str()) == KTX_SUCCESS);

            const auto texture = textures.load(file);
            const bool has_astc = vkl::global::gpu->gpu().getFeatures().textureCompressionASTC_LDR == vk::True;
            if (has_astc) ut::expect(texture.has_value()) << "this GPU samples ASTC: loads";
            else ut::expect(!texture && texture.error() == vke::TextureError::Unsupported) << "refused, not crashed";
        };

        "zero validation errors"_test = [&] { ut::expect(that % vkl::debug::stats().errors == before); };
        std::filesystem::remove_all(dir);
    }
}

auto main() -> int
{
    if (!vkl::global::init(vkl::GpuFactory{}.app_name("vkl ktx example")))
    {
        vkl::println(stderr, "no Vulkan 1.3 GPU");
        return 1;
    }
    {
        auto textures = vkl::TextureFactory::create(vkl::global::alloc);
        if (!textures) return 1;
        run(*textures);
    }   // textures and the factory go before the device
    vkl::global::shutdown();
    return ut::cfg<ut::override>.run({ .report_errors = true }) ? 1 : 0;
}
