#include <pbr/vulkan.hpp>
#include <vkl/bc7.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <array>
#include <cstddef>
#include <cstring>
#include <format>
#include <string>
#include <utility>

#if VKL_KTX
#include <ktx.h>
#include <algorithm>
#endif

namespace pbr
{
    using Vulkan = Backend<Api::vulkan>;

    namespace
    {
        // The pictures are in the screen's code already, and the lamp's holds numbers: neither is converted
        constexpr vk::Format color_format = vk::Format::eR8G8B8A8Unorm;
        constexpr vk::Format depth_format = vk::Format::eD32Sfloat;   // every desktop has it

        auto failed(std::string_view what, vk::Result result) -> std::unexpected<Error>
        {
            return std::unexpected{ Error{ std::format("{}: {}", what, vk::to_string(result)) } };
        }

        /** That many samples; 1, 2, 4 and 8 are the bits themselves. */
        constexpr auto count_of(std::uint32_t samples) noexcept -> vk::SampleCountFlagBits { return static_cast<vk::SampleCountFlagBits>(samples); }
        static_assert(count_of(1) == vk::SampleCountFlagBits::e1 && count_of(8) == vk::SampleCountFlagBits::e8);

        /** An image to draw into, and to read afterwards if it is a picture. */
        auto drawn_image(Vulkan::Device& device, const TargetDesc& desc, vk::Format format, vk::ImageUsageFlags usage, std::string_view name, vk::Sampler sampler = {})
            -> Result<std::pair<vkl::ref_ptr<vkl::GpuImage>, Vulkan::Texture>>
        {
            auto image = device.alloc()->create_image({ .extent  = vk::Extent2D{ desc.width, desc.height },
                                                        .format  = format,
                                                        .usage   = usage,
                                                        .samples = count_of(desc.samples),
                                                        .name    = name });
            if (!image) return failed("an image to draw into", image.error());
            const auto aspect = format == depth_format ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eColor;
            const auto info   = vk::ImageViewCreateInfo{}
                                  .setImage((*image)->image())
                                  .setViewType(vk::ImageViewType::e2D)
                                  .setFormat(format)
                                  .setSubresourceRange({ aspect, 0, 1, 0, 1 });
            const vk::Device gpu   = device.alloc()->context()->device();
            const auto [result, view] = gpu.createImageView(info);
            if (result != vk::Result::eSuccess) return failed("vkCreateImageView", result);
            vkl::debug::name(gpu, view, "{} view", name);
            return std::pair{ *image, Vulkan::Texture{ *image, view, sampler } };
        }

        /** A picture's levels, all packed alike. */
        struct Levels
        {
            vke::Packing               packing{ vke::Packing::Rgba8 };
            std::vector<detail::Level> levels{};
        };

#if VKL_KTX
        struct DestroyKtx
        {
            void operator()(ktxTexture2* texture) const noexcept { ktxTexture2_Destroy(texture); }
        };

        // The vkFormat values a file may carry as it is: numbers here, as the libktx has them
        struct KtxPacking
        {
            std::uint32_t vk_format;
            vke::Packing  packing;
        };
        constexpr std::array known_packings{
            KtxPacking{ 37, vke::Packing::Rgba8 },   // VK_FORMAT_R8G8B8A8_UNORM, and _SRGB
            KtxPacking{ 43, vke::Packing::Rgba8 },
            KtxPacking{ 97, vke::Packing::Rgba16f }, // VK_FORMAT_R16G16B16A16_SFLOAT
            KtxPacking{ 133, vke::Packing::Bc1 },    // VK_FORMAT_BC1_RGBA_UNORM_BLOCK, and _SRGB_
            KtxPacking{ 134, vke::Packing::Bc1 },
            KtxPacking{ 131, vke::Packing::Bc1 },    // VK_FORMAT_BC1_RGB_UNORM_BLOCK, and _SRGB_: the same colors, and nothing here reads the alpha
            KtxPacking{ 132, vke::Packing::Bc1 },
            KtxPacking{ 137, vke::Packing::Bc3 },    // VK_FORMAT_BC3_UNORM_BLOCK, and _SRGB_
            KtxPacking{ 138, vke::Packing::Bc3 },
            KtxPacking{ 145, vke::Packing::Bc7 },    // VK_FORMAT_BC7_UNORM_BLOCK, and _SRGB_
            KtxPacking{ 146, vke::Packing::Bc7 },
        };

        /**
         * A KTX2 file's levels as this GPU samples them. Blocks of BC go as they are. A desktop's GPU samples
         * no ASTC: its blocks are decoded here, once, and made BC7 where there is BC7 (the user, 2026-12-26:
         * "faz ser compativel com bc pro vk"), a fourth of the memory of the pixels.
         */
        auto read(std::span<const std::byte> file, const vkl::TextureFactory& factory) -> Result<Levels>
        {
            const auto refused = [](KTX_error_code code) { return std::unexpected{ Error{ std::format("KTX2: {}", ktxErrorString(code)) } }; };
            ktxTexture2* raw = nullptr;
            // libktx reads bytes as ktx_uint8_t: the same size as std::byte
            const auto   code = ktxTexture2_CreateFromMemory(std::bit_cast<const ktx_uint8_t*>(file.data()), file.size(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &raw);
            const std::unique_ptr<ktxTexture2, DestroyKtx> texture{ raw };
            if (code != KTX_SUCCESS) return refused(code);
            if (raw->numLayers != 1 || raw->numFaces != 1 || raw->baseDepth != 1)
                return std::unexpected{ Error{ "KTX2 with layers, faces or depth: only a 2D picture is drawn" } };
            const bool bc7 = factory.supports(vke::Packing::Bc7);
            Levels     made;
            bool       encode = false;
            if (ktxTexture2_NeedsTranscoding(raw))
            {
                // Basis: the libktx goes to BC7 by itself
                if (const auto why = ktxTexture2_TranscodeBasis(raw, bc7 ? KTX_TTF_BC7_RGBA : KTX_TTF_RGBA32, 0); why != KTX_SUCCESS)
                    return refused(why);
                made.packing = bc7 ? vke::Packing::Bc7 : vke::Packing::Rgba8;
            }
            else if (const auto known = std::ranges::find(known_packings, raw->vkFormat, &KtxPacking::vk_format); known != known_packings.end())
                made.packing = known->packing;
            else
            {
                if (const auto why = ktxTexture2_DecodeAstc(raw); why != KTX_SUCCESS) return refused(why);
                encode = bc7;
            }
            auto* const                base = ktxTexture(raw);
            const std::span            data{ ktxTexture_GetData(base), ktxTexture_GetDataSize(base) };
            for (ktx_uint32_t i = 0; i < raw->numLevels; ++i)
            {
                ktx_size_t offset = 0;
                if (const auto why = ktxTexture_GetImageOffset(base, i, 0, 0, &offset); why != KTX_SUCCESS) return refused(why);
                const ktx_size_t size = ktxTexture_GetImageSize(base, i);
                if (offset > data.size() || size > data.size() - offset) return std::unexpected{ Error{ "KTX2: a level runs past the file" } };
                const auto bytes = std::as_bytes(data.subspan(offset, size));
                const vk::Extent2D extent = vkl::mip_extent({ raw->baseWidth, raw->baseHeight }, i);
                made.levels.push_back({ .width  = extent.width,
                                        .height = extent.height,
                                        .bytes  = encode ? vkl::bc7::encode(bytes, extent) : std::vector<std::byte>{ bytes.begin(), bytes.end() } });
            }
            if (encode) made.packing = vke::Packing::Bc7;
            return made;
        }
#else
        auto read(std::span<const std::byte>, const vkl::TextureFactory&) -> Result<Levels>
        {
            return std::unexpected{ Error{ "a KTX2 file, and vkl was built without VKL_KTX" } };
        }
#endif

        /** target's depth from one use to the next. */
        auto depth_barrier(const Vulkan::Target& target, vk::PipelineStageFlags2 before, vk::AccessFlags2 wrote, vk::ImageLayout from, vk::PipelineStageFlags2 after,
                           vk::AccessFlags2 does, vk::ImageLayout to) -> vk::ImageMemoryBarrier2
        {
            return vk::ImageMemoryBarrier2{}
                .setSrcStageMask(before)
                .setSrcAccessMask(wrote)
                .setDstStageMask(after)
                .setDstAccessMask(does)
                .setOldLayout(from)
                .setNewLayout(to)
                .setSrcQueueFamilyIndex(vk::QueueFamilyIgnored)
                .setDstQueueFamilyIndex(vk::QueueFamilyIgnored)
                .setImage(target.deep->image())
                .setSubresourceRange({ vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1 });
        }

        /** What program reads of Vertex, by the locations of renderer.slang's Corner: for a shadow, only where. */
        auto vertex_input(Program program) -> vkpipe::VertexInput
        {
            vkpipe::VertexInput input{ .stride = sizeof(Vertex), .attributes = { { 0, 0, vk::Format::eR16G16B16A16Snorm, offsetof(Vertex, at) } } };
            if (program == Program::sun) return input;
            input.attributes.emplace_back(1U, 0U, vk::Format::eA2B10G10R10SnormPack32, offsetof(Vertex, normal));
            input.attributes.emplace_back(2U, 0U, vk::Format::eA2B10G10R10SnormPack32, offsetof(Vertex, tangent));
            input.attributes.emplace_back(3U, 0U, vk::Format::eR16G16Unorm, offsetof(Vertex, uv));
            return input;
        }
    }

    auto Vulkan::Device::create(vkl::ref_ptr<vkl::Allocator> alloc) -> Result<Device>
    {
        auto textures = vkl::TextureFactory::create(alloc);
        if (!textures) return failed("the textures' pool", textures.error());
        const auto info = vk::SamplerCreateInfo{}
                              .setMagFilter(vk::Filter::eLinear)
                              .setMinFilter(vk::Filter::eLinear)
                              .setMipmapMode(vk::SamplerMipmapMode::eLinear)
                              .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
                              .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
                              .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
                              .setMaxLod(vk::LodClampNone);
        auto [result, sampler] = alloc->context()->device().createSamplerUnique(info);
        if (result != vk::Result::eSuccess) return failed("vkCreateSampler", result);
        auto compares = info;
        compares.setMipmapMode(vk::SamplerMipmapMode::eNearest).setCompareEnable(true).setCompareOp(vk::CompareOp::eLessOrEqual);
        auto [why, comparer] = alloc->context()->device().createSamplerUnique(compares);
        if (why != vk::Result::eSuccess) return failed("vkCreateSampler", why);
        auto repeats = info;
        repeats.setAddressModeU(vk::SamplerAddressMode::eRepeat).setAddressModeV(vk::SamplerAddressMode::eRepeat);
        auto [which, repeater] = alloc->context()->device().createSamplerUnique(repeats);
        if (which != vk::Result::eSuccess) return failed("vkCreateSampler", which);
        return Device{ std::move(alloc), std::move(*textures), std::move(sampler), std::move(comparer), std::move(repeater) };
    }

    Vulkan::Texture::Texture(vkl::ref_ptr<vkl::GpuImage> image, vk::ImageView view, vk::Sampler sampler) noexcept
        : drawn_{ vkl::make_ref<Drawn>(std::move(image), view) }, sampler_{ sampler }
    {
    }

    Vulkan::Texture::Drawn::~Drawn() { image->owner()->context()->deletion().retire(view); }

    void Vulkan::Texture::keep(const vkl::Cmd& cmd) const
    {
        cmd.keep(read_);
        cmd.keep(drawn_);
    }

    auto Vulkan::mesh(Device& device, const MeshData& data) -> Result<Mesh>
    {
        const auto buffer = [&device](std::size_t bytes, vkl::BufferUsage usage, std::string_view name) {
            return device.alloc()->create_buffer({ .size = bytes, .usage = usage | vkl::BufferUsage::eTransferDst, .name = name });
        };
        auto vertices = buffer(data.vertices.size_bytes(), vkl::BufferUsage::eVertexBuffer, "pbr vertices");
        if (!vertices) return failed("the vertices' buffer", vertices.error());
        auto indices = buffer(data.indices.size_bytes(), vkl::BufferUsage::eIndexBuffer, "pbr indices");
        if (!indices) return failed("the indices' buffer", indices.error());
        vkl::CmdBuffer cmd{ device.alloc()->context() };
        if (auto sent = cmd.upload(data.vertices, *vertices); !sent) return failed("the vertices' upload", sent.error());
        if (auto sent = cmd.upload(data.indices, *indices); !sent) return failed("the indices' upload", sent.error());
        if (auto done = std::move(cmd).run(); !done) return failed("the mesh's upload", done.error());
        return Mesh{ .vertices = std::move(*vertices), .indices = std::move(*indices) };
    }

    auto Vulkan::texture(Device& device, const Picture& picture) -> Result<Texture>
    {
        const auto made_of = [](std::vector<detail::Level> levels) { return Levels{ .levels = std::move(levels) }; };
        const auto read_in = picture.width == 0 ? read(picture.bytes, device.textures()) : detail::pyramid(picture).transform(made_of);
        if (!read_in) return std::unexpected{ read_in.error() };
        std::vector<vkl::TextureLevel> sent;
        for (const detail::Level& level : read_in->levels)
            // The factory takes pixels as numbers: the same bytes
            sent.push_back({ .pixels = { std::bit_cast<const std::uint8_t*>(level.bytes.data()), level.bytes.size() },
                             .extent = vk::Extent2D{ level.width, level.height } });
        // Linear: the shaders undo the screen's code themselves, as OpenGL ES's do
        auto made = device.textures().from_levels(sent, vke::ColorSpace::Linear, "pbr picture", read_in->packing);
        if (!made) return std::unexpected{ Error{ std::string{ vke::to_string(made.error()) } } };
        return Texture{ std::move(*made), picture.repeats ? device.repeater() : vk::Sampler{} };
    }

    auto Vulkan::target(Device& device, const TargetDesc& desc) -> Result<Target>
    {
        using enum vk::ImageUsageFlagBits;
        if (desc.shadow)
        {
            auto far = drawn_image(device, desc, depth_format, eDepthStencilAttachment | eSampled, "pbr shadow", device.comparer());
            if (!far) return std::unexpected{ far.error() };
            return Target{ .extent  = vk::Extent2D{ desc.width, desc.height },
                           .image   = far->first,
                           .picture = far->second,
                           .many    = {},
                           .samples = far->second,
                           .deep    = far->first,
                           .depth   = far->second,
                           .shadow  = true };
        }
        TargetDesc one = desc;
        one.samples    = 1;
        auto picture   = drawn_image(device, one, color_format, eColorAttachment | eSampled | eTransferSrc, "pbr picture drawn");
        if (!picture) return std::unexpected{ picture.error() };
        auto depth = drawn_image(device, desc, depth_format, eDepthStencilAttachment, "pbr depth");
        if (!depth) return std::unexpected{ depth.error() };
        // With one sample a pixel, the picture itself
        auto many = desc.samples > 1 ? drawn_image(device, desc, color_format, eColorAttachment, "pbr samples") : picture;
        if (!many) return std::unexpected{ many.error() };
        return Target{ .extent  = vk::Extent2D{ desc.width, desc.height },
                       .image   = picture->first,
                       .picture = picture->second,
                       .many    = desc.samples > 1 ? many->first : vkl::ref_ptr<vkl::GpuImage>{},
                       .samples = many->second,
                       .deep    = depth->first,
                       .depth   = depth->second };
    }

    auto Vulkan::most_samples(const Device& device) -> std::uint32_t
    {
        const auto limits = device.alloc()->context()->gpu().getProperties().limits;
        const auto counts = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
        for (const std::uint32_t samples : { 8U, 4U, 2U })
            if (counts & count_of(samples)) return samples;
        return 1;
    }

    auto Vulkan::pipeline(Device&, const PipelineDesc& desc) -> Result<Pipeline>
    {
        const bool skin   = desc.program == Program::skin;
        const auto colors = skin ? std::vector{ color_format } : std::vector<vk::Format>{};   // The lamp's has none
        const auto shader = [](std::string entry) { return vkc::BuildDesc{ .entry = std::move(entry) }; };
        auto vertex = vkshd::shader<vkc::Stage::vertex>::load(detail::spirv(), "pbr", shader(desc.code ? "ownVertex" : skin ? "skinVertex" : "sunVertex"));
        if (!vertex) return std::unexpected{ Error{ vertex.error().report() } };
        // A SPIR-V file is words of 32 bits; its bytes may start anywhere
        std::vector<std::uint32_t> own(desc.code ? desc.code->spirv.size() / sizeof(std::uint32_t) : 0);
        if (!own.empty()) std::memcpy(own.data(), desc.code->spirv.data(), own.size() * sizeof(std::uint32_t));
        auto fragment = vkshd::shader<vkc::Stage::fragment>::load(desc.code ? std::span<const std::uint32_t>{ own } : detail::spirv(), desc.code ? "pbr own skin" : "pbr",
                                                                  shader(skin ? "skinFragment" : "sunFragment"));
        if (!fragment) return std::unexpected{ Error{ fragment.error().report() } };
        auto made = vkpipe::pipeline<vkpipe::kind::graphics>::create({ .vertex   = std::move(*vertex),
                                                                       .fragment = std::move(*fragment),
                                                                       .colors   = colors,
                                                                       .depth    = depth_format,
                                                                       .state    = { .blend         = desc.see_through,
                                                                                     .premultiplied = true,
                                                                                     .depth_test    = true,
                                                                                     .depth_write   = !desc.see_through,
                                                                                     .depth_compare = vk::CompareOp::eLessOrEqual,
                                                                                     .samples       = count_of(desc.samples) },
                                                                       .vertices = vertex_input(desc.program),
                                                                       .name     = skin ? "pbr skin" : "pbr shadow" });
        if (!made) return std::unexpected{ Error{ made.error().report() } };
        return std::move(*made);
    }

    auto Vulkan::reads(const Pipeline& pipeline, std::string_view name) -> bool { return pipeline->layout()->find(name) != nullptr; }

    auto Vulkan::block(Device&) -> Result<Block> { return Block{}; }   // fill() makes each frame's

    auto Vulkan::fill(Device& device, Frame&, Block& block, const Scene& scene) -> Result<void>
    {
        auto made = device.alloc()->create_buffer({ .size = sizeof(Scene), .usage = vkl::BufferUsage::eUniformBuffer, .memory = vke::Memory::Upload, .name = "pbr scene" });
        if (!made) return failed("the scene's buffer", made.error());
        std::memcpy((*made)->mapped().data(), &scene, sizeof(Scene));
        block = std::move(*made);   // the one before is its frames' to keep
        return {};
    }

    void Vulkan::begin(Frame& frame, Target& target, const Vec4& clear)
    {
        const bool averaged = target.many.get() != nullptr;
        if (!target.shadow) frame.cmd.use(target.image->state(), vke::Use::ColorTarget);
        if (averaged) frame.cmd.use(target.many->state(), vke::Use::ColorTarget);
        // What the depth held goes: only that the frame before is done with it matters, a shadow's by who read it
        using Stage  = vk::PipelineStageFlagBits2;
        using Access = vk::AccessFlagBits2;
        const auto deep = depth_barrier(target, Stage::eLateFragmentTests | (target.shadow ? Stage::eFragmentShader : Stage::eNone),
                                        Access::eDepthStencilAttachmentWrite, vk::ImageLayout::eUndefined, Stage::eEarlyFragmentTests | Stage::eLateFragmentTests,
                                        Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite, vk::ImageLayout::eDepthAttachmentOptimal);
        frame.cmd.pipelineBarrier2(vk::DependencyInfo{}.setImageMemoryBarriers(deep));

        auto color = vk::RenderingAttachmentInfo{}
                         .setImageView(target.samples.view())
                         .setImageLayout(vk::ImageLayout::eColorAttachmentOptimal)
                         .setLoadOp(vk::AttachmentLoadOp::eClear)
                         .setStoreOp(averaged ? vk::AttachmentStoreOp::eDontCare : vk::AttachmentStoreOp::eStore)
                         .setClearValue(vk::ClearColorValue{ clear });
        if (averaged)
            color.setResolveMode(vk::ResolveModeFlagBits::eAverage)
                .setResolveImageView(target.picture.view())
                .setResolveImageLayout(vk::ImageLayout::eColorAttachmentOptimal);
        const auto depth = vk::RenderingAttachmentInfo{}
                               .setImageView(target.depth.view())
                               .setImageLayout(vk::ImageLayout::eDepthAttachmentOptimal)
                               .setLoadOp(vk::AttachmentLoadOp::eClear)
                               .setStoreOp(target.shadow ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare)
                               .setClearValue(vk::ClearDepthStencilValue{ 1.0F, 0 });
        auto rendering = vk::RenderingInfo{}.setRenderArea({ { 0, 0 }, target.extent }).setLayerCount(1).setPDepthAttachment(&depth);
        if (!target.shadow) rendering.setColorAttachments(color);
        frame.cmd.beginRendering(rendering);
        for (const Texture* used : { &target.picture, &target.samples, &target.depth }) used->keep(frame.cmd);
    }

    auto Vulkan::draw(Frame& frame, Target& target, const Pipeline& pipeline, const Block& block, const Item& item, std::span<const Named<Texture>> textures, const Mesh& mesh,
                      std::uint32_t first, std::uint32_t count) -> Result<void>
    {
        if (!block) return std::unexpected{ Error{ "light() before cast() and draw()" } };
        auto bound = vkpipe::use(frame.cmd, *pipeline);
        bound.bind("scene", block).push(item).viewport(target.extent);
        for (const auto& [name, texture] : textures)
        {
            bound.bind(name, texture->view(), vk::ImageLayout::eShaderReadOnlyOptimal, texture->sampler() ? texture->sampler() : frame.sampler);
            texture->keep(frame.cmd);
        }
        if (auto drawn = bound.draw_indexed(mesh.vertices, mesh.indices, first, count); !drawn) return std::unexpected{ Error{ drawn.error().report() } };
        return {};
    }

    void Vulkan::end(Frame& frame, Target& target)
    {
        frame.cmd.endRendering();
        if (!target.shadow) return static_cast<void>(frame.cmd.use(target.image->state(), vke::Use::ShaderRead));
        using Stage  = vk::PipelineStageFlagBits2;
        using Access = vk::AccessFlagBits2;
        const auto read = depth_barrier(target, Stage::eLateFragmentTests, Access::eDepthStencilAttachmentWrite, vk::ImageLayout::eDepthAttachmentOptimal,
                                        Stage::eFragmentShader, Access::eShaderSampledRead, vk::ImageLayout::eShaderReadOnlyOptimal);
        frame.cmd.pipelineBarrier2(vk::DependencyInfo{}.setImageMemoryBarriers(read));
    }
}
