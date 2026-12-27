#pragma once
#include <owl/attributes.h>
#include <pbr/pbr.hpp>
#include <vkg/vkg.hpp>

/**
 * pbr on OpenGL ES (3.1 or newer) and on OpenGL (4.5 or newer), through vkg:
 * one code for the two, since such an OpenGL takes OpenGL ES's own shaders.
 * vkg::init() first, with the context current; every call on its thread.
 */
namespace pbr
{
    namespace detail
    {
        /** A GL object, made by Kind's functions and deleted with this. */
        enum class GlKind : std::uint8_t
        {
            buffer,
            vertex_array,
            framebuffer,
            renderbuffer,
        };
        class GlObject
        {
        public:
            explicit GlObject(GlKind kind);
            ~GlObject();
            GlObject(GlObject&& other) noexcept : kind_{ other.kind_ }, id_{ std::exchange(other.id_, 0) } {}
            auto operator=(GlObject&& other) noexcept -> GlObject&
            {
                std::swap(kind_, other.kind_);
                std::swap(id_, other.id_);
                return *this;
            }
            GlObject(const GlObject&)                    = delete;
            auto operator=(const GlObject&) -> GlObject& = delete;

            [[nodiscard]] auto id() const noexcept -> GLuint { return id_; }

        private:
            GlKind kind_;
            GLuint id_ = 0;
        };

        struct GlBackend
        {
            using Texture  = vkg::Texture;
            using Pipeline = vkg::pipeline<vkg::kind::graphics>;
            using Block    = vkg::Buffer;

            /** The context is the thread's own. */
            struct Device
            {
            };

            /**
             * One frame's drawing. Each target drawn gives the framebuffer that
             * was bound when this was made back (Qt's own, in a render node).
             */
            class Frame
            {
            public:
                Frame();
                [[nodiscard]] auto framebuffer() const noexcept -> GLuint { return framebuffer_; }

            private:
                GLuint framebuffer_;
            };

            struct Mesh
            {
                GlObject vertices{ GlKind::buffer };
                GlObject indices{ GlKind::buffer };
                GlObject array{ GlKind::vertex_array };
            };

            struct Target
            {
                vkg::Texture picture;
                vkg::Target  whole;     ///< Into the picture
                GlObject     samples{ GlKind::framebuffer };
                GlObject     color{ GlKind::renderbuffer };
                GlObject     depth{ GlKind::renderbuffer };
                bool         averaged;   ///< More than one sample: drawn into 'samples', then into 'whole'
                bool         shadow;     ///< The picture is the depth, and there is no other
            };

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
            static constexpr float    rows = 1.0F;   ///< A picture's first row is its bottom
        };
    }

    template <>
    struct Backend<Api::opengles> : detail::GlBackend
    {
    };
    template <>
    struct Backend<Api::opengl> : detail::GlBackend
    {
    };
}
