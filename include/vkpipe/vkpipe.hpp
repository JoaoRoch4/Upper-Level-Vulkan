#pragma once
#include <vkshd/vkshd.hpp>
#include <vkl/alloc.hpp>
#include <vkl/cmd.hpp>
#include <owl/attributes.h>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

/**
 * vkpipe: pipelines whose layout comes from the shaders, bound by name.
 *
 *   auto cache = vkpipe::Cache::open();                                         // VkPipelineCache on disk
 *   auto cs    = vkshd::shader<vkc::Stage::compute>::compile("double.comp.glsl");
 *   auto pipe  = vkpipe::pipeline<vkpipe::kind::compute>::create({ .shader = *cs, .cache = *cache });
 *   vkpipe::use(cmd, **pipe).bind("values", buffer).dispatch(16);                // descriptors written for you
 *   vkpipe::reload_all();                                                       // once a frame: edited shaders swap in
 *
 * Graphics pipelines use dynamic rendering (no VkRenderPass): give the
 * attachment formats, record inside cmd.render(target), set .viewport(extent).
 */
namespace vkpipe
{
    using vkshd::DrawState;
    using vkshd::Error;
    using vkshd::ErrorKind;
    using vkshd::Stage;
    template <typename T>
    using Result = vkshd::Result<T>;

    /**
     * A VkPipelineCache kept in a file: the second run creates the same
     * pipelines from the driver's cache instead of compiling them again.
     * Saved by save() and on destruction; the driver itself ignores data from
     * another GPU or driver version (its header carries both).
     */
    class Cache final : public vkl::RefCounted<Cache>
    {
    public:
        class Key { Key() = default; friend class Cache; };

        /** $VKL_PIPELINE_CACHE, else vkl-pipelines.cache next to the executable. */
        [[nodiscard]] static auto default_path() -> std::filesystem::path;
        [[nodiscard]] static auto open(const std::filesystem::path& file = default_path()) -> Result<vkl::ref_ptr<Cache>>;

        Cache(Key, vkl::ref_ptr<vkl::GpuContext> ctx, vk::PipelineCache cache, std::filesystem::path file, std::size_t loaded) noexcept;
        ~Cache();
        Cache(const Cache&)                    = delete;
        auto operator=(const Cache&) -> Cache& = delete;

        /** Writes the cache (to a temporary file, then renamed: a crash never leaves half a cache). Returns the bytes. */
        [[nodiscard]] auto save() const -> Result<std::size_t>;

        [[nodiscard]] auto handle() const noexcept -> vk::PipelineCache { return cache_; }
        [[nodiscard]] auto file() const noexcept OWL_LIFETIMEBOUND -> const std::filesystem::path& { return file_; }
        /** Bytes read at open: 0 = cold start. */
        [[nodiscard]] auto loaded() const noexcept -> std::size_t { return loaded_; }

    private:
        vkl::ref_ptr<vkl::GpuContext> ctx_;
        vk::PipelineCache             cache_;
        std::filesystem::path         file_;
        std::size_t                   loaded_;
    };

    enum class kind : std::uint8_t
    {
        compute,
        graphics,
    };

    struct ComputeDesc
    {
        vkshd::shader<Stage::compute> shader;
        vkl::ref_ptr<Cache>           cache{};   ///< Optional
        std::string                   name = "compute";
    };

    /** How a pipeline reads its vertices from a buffer; empty, they come from the shader (gl_VertexIndex). */
    struct VertexInput
    {
        std::uint32_t                                    stride = 0;     ///< Bytes from one vertex to the next
        std::vector<vk::VertexInputAttributeDescription> attributes{};   ///< By the shader's locations, all of binding 0
    };

    struct GraphicsDesc
    {
        vkshd::shader<Stage::vertex>   vertex;
        vkshd::shader<Stage::fragment> fragment;
        std::vector<vk::Format>        colors{};                          ///< One per color attachment, as rendered into
        vk::Format                     depth = vk::Format::eUndefined;   ///< eUndefined: no depth attachment
        DrawState                      state{};                           ///< state.colors follows colors.size()
        VertexInput                    vertices{};                        ///< For draw_indexed
        vkl::ref_ptr<Cache>            cache{};
        std::string                    name = "graphics";
    };

    template <kind K>
    using desc_for = std::conditional_t<K == kind::compute, ComputeDesc, GraphicsDesc>;

    /**
     * A pipeline built from shaders: the layout comes from their reflection,
     * so there's no descriptor set layout or pipeline layout to write by hand.
     * reload() (or reload_all()) rebuilds it when a source changed; a failed
     * compile keeps the old pipeline running.
     */
    template <kind K>
    class pipeline final : public vkl::RefCounted<pipeline<K>>, private vkshd::detail::Reloadable
    {
    public:
        class Key { Key() = default; friend class pipeline; };
        using Desc = desc_for<K>;

        [[nodiscard]] static auto create(Desc desc) -> Result<vkl::ref_ptr<pipeline>>;

        pipeline(Key, Desc desc, vkl::ref_ptr<vkshd::detail::Program> program);
        ~pipeline();
        pipeline(const pipeline&)                    = delete;
        auto operator=(const pipeline&) -> pipeline& = delete;

        /** What a recording binds now: a reload replaces it, recordings in flight keep theirs. */
        [[nodiscard]] auto program() const -> vkl::ref_ptr<vkshd::detail::Program>;
        [[nodiscard]] auto layout() const -> vkl::ref_ptr<vkshd::Layout> { return program()->layout; }
        [[nodiscard]] auto reload() -> Result<bool> override;

    private:
        [[nodiscard]] auto label() const -> std::string override;

        mutable owl::async::mutex<std::jthread> mutex_;
        Desc                                 desc_ OWL_GUARDED_BY(mutex_);
        vkl::ref_ptr<vkshd::detail::Program> program_ OWL_GUARDED_BY(mutex_);
    };

    extern template class pipeline<kind::compute>;
    extern template class pipeline<kind::graphics>;

    /**
     * One recording of a program: bind by name, push constants, then
     * dispatch or draw. Descriptor sets are allocated and written at that
     * moment from a pool the command buffer keeps until the GPU is done,
     * so binding never races a frame in flight. Errors (unknown name, wrong
     * type, a binding left out) come back from dispatch()/draw(), nothing is
     * recorded then.
     */
    class Bound
    {
    public:
        Bound(vkl::Cmd cmd, vkl::ref_ptr<vkshd::detail::Program> program);

        /** A whole buffer; the command buffer keeps it alive until the GPU is done. */
        auto bind(std::string_view name, const vkl::ref_ptr<vkl::GpuBuffer>& buffer) OWL_LIFETIMEBOUND -> Bound&;
        /** Part of a buffer; its lifetime is the caller's. */
        auto bind(std::string_view name, vk::Buffer buffer, vk::DeviceSize offset = 0, vk::DeviceSize size = vk::WholeSize) OWL_LIFETIMEBOUND -> Bound&;
        /** A sampled or storage image (layout as it will be when the GPU reads it), or an image + sampler. */
        auto bind(std::string_view name, vk::ImageView view, vk::ImageLayout layout, vk::Sampler sampler = {}) OWL_LIFETIMEBOUND -> Bound&;
        /** A sampler of its own (Slang's and HLSL's SamplerState); its lifetime is the caller's. */
        auto bind(std::string_view name, vk::Sampler sampler) OWL_LIFETIMEBOUND -> Bound&;

        /** Push constants: any trivially copyable struct, checked against the reflected block size. */
        template <typename T>
        auto push(const T& value) OWL_LIFETIMEBOUND -> Bound&
        {
            static_assert(std::is_trivially_copyable_v<T>, "push constants are copied as bytes");
            return push_bytes(std::as_bytes(std::span{ &value, 1 }));
        }

        /** Graphics: viewport and scissor covering 'extent' (the render area). */
        auto viewport(vk::Extent2D extent) OWL_LIFETIMEBOUND -> Bound&;

        [[nodiscard]] auto dispatch(std::uint32_t x, std::uint32_t y = 1, std::uint32_t z = 1) -> Result<void>;
        [[nodiscard]] auto draw(std::uint32_t vertices, std::uint32_t instances = 1) -> Result<void>;
        /**
         * A mesh: 'count' of the 32-bit indices from 'first' on, the vertices
         * read as GraphicsDesc::vertices says. Both buffers live until the GPU
         * is done.
         */
        [[nodiscard]] auto draw_indexed(const vkl::ref_ptr<vkl::GpuBuffer>& vertices, const vkl::ref_ptr<vkl::GpuBuffer>& indices,
                                        std::uint32_t first, std::uint32_t count) -> Result<void>;

    private:
        struct Write
        {
            const vkshd::Binding*    binding;
            vk::DescriptorBufferInfo buffer{};
            vk::DescriptorImageInfo  image{};
        };

        auto push_bytes(std::span<const std::byte> bytes) OWL_LIFETIMEBOUND -> Bound&;
        auto fail(Error error) OWL_LIFETIMEBOUND -> Bound&;
        [[nodiscard]] auto find(std::string_view name) -> const vkshd::Binding*;
        [[nodiscard]] auto flush(vk::PipelineBindPoint expected) -> Result<void>;

        vkl::Cmd                             cmd_;
        vkl::ref_ptr<vkshd::detail::Program> program_;
        std::vector<Write>                   writes_;
        std::vector<std::byte>               push_;
        std::optional<vk::Extent2D>          extent_;
        std::optional<Error>                 error_;   ///< First error; reported by dispatch/draw
    };

    template <kind K>
    [[nodiscard]] auto use(vkl::Cmd cmd, const pipeline<K>& p) -> Bound
    {
        return Bound{ cmd, p.program() };
    }

    /** Shader objects record the same way: vkpipe::use(cmd, *objects).bind(...).dispatch(...). */
    [[nodiscard]] inline auto use(vkl::Cmd cmd, const vkshd::Objects& objects) -> Bound
    {
        return Bound{ cmd, objects.program() };
    }

    /** Every pipeline and shader-object set whose sources changed, rebuilt (vkshd::reload_all). */
    [[nodiscard]] inline auto reload_all() -> vkshd::ReloadReport
    {
        return vkshd::reload_all();
    }
}
