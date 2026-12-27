#pragma once
#include <owl/attributes.h>
#include <pbr/pbr.hpp>
#include <vkl/alloc.hpp>
#include <vkl/cmd.hpp>
#include <vkl/texture_factory.hpp>
#include <vkpipe/vkpipe.hpp>
#include <memory>

/**
 * pbr on Vulkan, through vkl and vkpipe: vkl::init() (vkl::global::gpu)
 * first. What a frame reads is kept by its Cmd until the GPU is done, so a
 * Mesh or a Material may go while frames are still in flight; the Device
 * itself (its sampler) outlives them.
 */
namespace pbr
{
    template <>
    struct Backend<Api::vulkan>
    {
        class Device
        {
        public:
            [[nodiscard]] static auto create(vkl::ref_ptr<vkl::Allocator> alloc) -> Result<Device>;

            [[nodiscard]] auto alloc() const noexcept OWL_LIFETIMEBOUND -> const vkl::ref_ptr<vkl::Allocator>& { return alloc_; }
            [[nodiscard]] auto textures() noexcept OWL_LIFETIMEBOUND -> vkl::TextureFactory& { return textures_; }
            [[nodiscard]] auto sampler() const noexcept -> vk::Sampler { return *sampler_; }
            /** A shadow's: it compares, and between the texels says some of it. */
            [[nodiscard]] auto comparer() const noexcept -> vk::Sampler { return *comparer_; }
            /** A material's: past its edges, it again. */
            [[nodiscard]] auto repeater() const noexcept -> vk::Sampler { return *repeater_; }

        private:
            Device(vkl::ref_ptr<vkl::Allocator> alloc, vkl::TextureFactory textures, vk::UniqueSampler sampler, vk::UniqueSampler comparer,
                   vk::UniqueSampler repeater) noexcept
                : alloc_{ std::move(alloc) }, textures_{ std::move(textures) }, sampler_{ std::move(sampler) }, comparer_{ std::move(comparer) },
                  repeater_{ std::move(repeater) } {}
            vkl::ref_ptr<vkl::Allocator> alloc_;
            vkl::TextureFactory          textures_;
            vk::UniqueSampler            sampler_;   ///< Linear, between the levels too; clamped
            vk::UniqueSampler            comparer_;
            vk::UniqueSampler            repeater_;
        };

        /** What this frame records into; outside of any rendering. */
        struct Frame
        {
            vkl::Cmd    cmd;
            vk::Sampler sampler;   ///< Device::sampler()
        };

        /** A picture to read: one of a file's or of the app's, or one that was drawn. */
        class Texture
        {
        public:
            /** sampler: its own way to be read, if not the frame's. */
            /*implicit*/ Texture(vkl::ref_ptr<vkl::GpuTexture> texture, vk::Sampler sampler = {}) noexcept : read_{ std::move(texture) }, sampler_{ sampler } {}
            /** A drawn one, with its view. */
            Texture(vkl::ref_ptr<vkl::GpuImage> image, vk::ImageView view, vk::Sampler sampler = {}) noexcept;

            [[nodiscard]] auto view() const noexcept -> vk::ImageView { return read_ ? read_->view() : drawn_->view; }
            [[nodiscard]] auto image() const noexcept -> vk::Image { return read_ ? read_->image() : drawn_->image->image(); }
            [[nodiscard]] auto sampler() const noexcept -> vk::Sampler { return sampler_; }
            /** What the GPU holds: BC7 for a KTX2 file's, where it samples BC7. */
            [[nodiscard]] auto format() const noexcept -> vk::Format { return read_ ? read_->format() : drawn_->image->state().format(); }
            /** Lives until cmd is done with it. */
            void keep(const vkl::Cmd& cmd) const;

        private:
            /** An image and its view, retired with the last of its owners. */
            struct Drawn final : vkl::RefCounted<Drawn>
            {
                Drawn(vkl::ref_ptr<vkl::GpuImage> of, vk::ImageView through) noexcept : image{ std::move(of) }, view{ through } {}
                ~Drawn();
                Drawn(const Drawn&)                    = delete;
                auto operator=(const Drawn&) -> Drawn& = delete;
                vkl::ref_ptr<vkl::GpuImage> image;
                vk::ImageView               view;
            };
            vkl::ref_ptr<vkl::GpuTexture> read_;
            vkl::ref_ptr<Drawn>           drawn_;
            vk::Sampler                   sampler_{};
        };

        struct Mesh
        {
            vkl::ref_ptr<vkl::GpuBuffer> vertices;
            vkl::ref_ptr<vkl::GpuBuffer> indices;
        };

        struct Target
        {
            vk::Extent2D                extent;
            vkl::ref_ptr<vkl::GpuImage> image;     ///< The picture's
            Texture                     picture;
            vkl::ref_ptr<vkl::GpuImage> many;      ///< With more than one sample: drawn into, then averaged into the picture
            Texture                     samples;
            vkl::ref_ptr<vkl::GpuImage> deep;
            Texture                     depth;
            bool                        shadow = false;   ///< The picture is the depth, and there is no other
        };

        using Pipeline = vkl::ref_ptr<vkpipe::pipeline<vkpipe::kind::graphics>>;
        /** A buffer of its own for each frame: the ones before may still be read. */
        using Block = vkl::ref_ptr<vkl::GpuBuffer>;

        [[nodiscard]] static auto mesh(Device& device, const MeshData& data) -> Result<Mesh>;
        [[nodiscard]] static auto texture(Device& device, const Picture& picture) -> Result<Texture>;
        [[nodiscard]] static auto target(Device& device, const TargetDesc& desc) -> Result<Target>;
        [[nodiscard]] static auto pipeline(Device& device, const PipelineDesc& desc) -> Result<Pipeline>;
        [[nodiscard]] static auto block(Device& device) -> Result<Block>;
        [[nodiscard]] static auto fill(Device& device, Frame& frame, Block& block, const Scene& scene) -> Result<void>;
        static void               begin(Frame& frame, Target& target, const Vec4& clear);
        [[nodiscard]] static auto draw(Frame& frame, Target& target, const Pipeline& pipeline, const Block& block, const Item& item,
                                       std::span<const Named<Texture>> textures, const Mesh& mesh, std::uint32_t first, std::uint32_t count)
            -> Result<void>;
        static void               end(Frame& frame, Target& target);
        [[nodiscard]] static auto picture(const Target& target OWL_LIFETIMEBOUND) noexcept -> const Texture& { return target.picture; }
        [[nodiscard]] static auto reads(const Pipeline& pipeline, std::string_view name) -> bool;
        [[nodiscard]] static auto most_samples(const Device& device) -> std::uint32_t;
        static constexpr float    rows = -1.0F;   ///< A picture's first row is its top
    };
}
