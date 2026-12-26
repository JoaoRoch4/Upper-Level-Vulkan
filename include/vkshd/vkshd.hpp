#pragma once
#include <vkc/vkc.hpp>
#include <vkl/gpu_factory.hpp>
#include <owl/async/mutex.h>
#include <owl/attributes.h>
#include <vkl/ref_ptr.hpp>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/**
 * vkshd: shaders that know themselves.
 *
 *   auto cs = vkshd::shader<vkc::Stage::compute>::compile("double.comp.glsl");   // vkc builds, SPIRV-Reflect reads
 *   for (const auto& b : cs->bindings()) ...                                   // "values": set 0, binding 0, storage buffer
 *   auto objects = vkshd::Objects::compute(*cs);                               // VK_EXT_shader_object: no pipeline
 *   vkpipe::use(cmd, *objects).bind("values", buffer).dispatch(16);
 *
 * The stage is part of the type: a pipeline that wants shader<Stage::vertex>
 * doesn't compile with a fragment shader, and load() checks the SPIR-V says
 * the same thing.
 *
 * One Slang file can be the whole program, compiled once:
 *   auto vs = vkshd::shader<vkc::Stage::vertex>::compile("tri.slang");      // its [shader("vertex")] function
 *   auto fs = vkshd::shader<vkc::Stage::fragment>::compile("tri.slang");    // same .spv, the other one
 *   auto a  = vkshd::shader<vkc::Stage::compute>::compile("blur.slang", { .entry = "horizontal" });   // one of several
 */
namespace vkshd
{
    using vkc::Error;
    using vkc::ErrorKind;
    using vkc::Stage;
    template <typename T>
    using Result = vkc::Result<T>;

    /** One descriptor the shader reads or writes. */
    struct Binding
    {
        std::string          name;    ///< Variable name ("values"); empty for an anonymous GLSL block
        std::string          block;   ///< Its type name ("Values"): binding by this works too
        std::uint32_t        set;
        std::uint32_t        binding;
        std::uint32_t        count;   ///< Array size; 1 for a single descriptor
        vk::DescriptorType   type;
        vk::ShaderStageFlags stages;  ///< Every stage of the program that uses it (merged by Layout)

        [[nodiscard]] auto named(std::string_view n) const noexcept -> bool { return n == name || (!block.empty() && n == block); }
    };

    struct PushConstants
    {
        std::uint32_t        offset;
        std::uint32_t        size;
        vk::ShaderStageFlags stages;
    };

    /** What SPIRV-Reflect read out of one entry point. */
    struct Reflection
    {
        Stage                        stage;
        std::string                  entry;
        std::vector<Binding>         bindings;
        std::optional<PushConstants> push;
        std::array<std::uint32_t, 3> local_size{};   ///< Compute only: the workgroup size
    };

    /**
     * One entry point of the module. GLSL and HLSL modules have only one. A
     * Slang file has as many as it declares: 'stage' picks among them, and
     * 'entry' (BuildDesc::entry) when several have that stage. The bindings are
     * those this entry point uses, not the whole file's.
     */
    [[nodiscard]] auto reflect(std::span<const std::uint32_t> words, std::optional<Stage> stage = {}, std::string_view entry = "main")
        -> Result<Reflection>;

    namespace detail
    {
        /** One compiled shader. Immutable: a reload makes a new one, so readers never race a writer. */
        class ShaderData final : public vkl::RefCounted<ShaderData>
        {
        public:
            ShaderData(vkl::ref_ptr<vkl::GpuContext> ctx, vkc::spirv::Words words, Reflection reflection, vk::UniqueShaderModule module,
                       std::filesystem::path spv, std::optional<std::filesystem::path> source, vkc::BuildDesc build);

            /**
             * Before 'module': members die in reverse order, so the device outlives
             * the module. Without it a shader kept past vkl::global::shutdown()
             * destroyed its module on a dead device (segfault in the validation layer).
             */
            vkl::ref_ptr<vkl::GpuContext>        ctx;
            vkc::spirv::Words                    words;
            Reflection                           reflection;
            vk::UniqueShaderModule               module;
            std::filesystem::path                spv;      ///< The .spv it came from
            std::optional<std::filesystem::path> source;   ///< Set by compile(): what a reload rebuilds
            vkc::BuildDesc                       build;
            /**
             * The .spv's time when read. A reload compares this, not "did my build
             * compile": two pipelines sharing a source would otherwise leave the
             * second one on old code (the first one's build already made it current).
             */
            std::filesystem::file_time_type      loaded_at;
        };

        [[nodiscard]] auto load_shader(Stage expected, const std::filesystem::path& spv, std::optional<std::filesystem::path> source,
                                       const vkc::BuildDesc& build) -> Result<vkl::ref_ptr<ShaderData>>;
        [[nodiscard]] auto load_shader(Stage expected, vkc::spirv::Words words, std::string_view name, const vkc::BuildDesc& build)
            -> Result<vkl::ref_ptr<ShaderData>>;
        [[nodiscard]] auto compile_shader(Stage expected, const std::filesystem::path& source, const vkc::BuildDesc& build)
            -> Result<vkl::ref_ptr<ShaderData>>;
        /** The same data if the source didn't change, a rebuilt one if it did. Without a source: always the same. */
        [[nodiscard]] auto refresh(const vkl::ref_ptr<ShaderData>& data) -> Result<vkl::ref_ptr<ShaderData>>;
    }

    /** A shader whose stage is part of its type. Cheap to copy: it shares the compiled data. */
    template <Stage S>
    class shader
    {
    public:
        static constexpr Stage stage = S;

        /** A .spv with an entry point of stage S; several of that stage: build.entry says which. */
        [[nodiscard]] static auto load(const std::filesystem::path& spv, const vkc::BuildDesc& build = {}) -> Result<shader>
        {
            auto data = detail::load_shader(S, spv, std::nullopt, build);
            if (!data) return std::unexpected{ std::move(data.error()) };
            return shader{ std::move(*data) };
        }

        /** A module built into the program; 'name' is what errors and debug names call it. Never reloads: there is no file. */
        [[nodiscard]] static auto load(std::span<const std::uint32_t> words, std::string_view name, const vkc::BuildDesc& build = {})
            -> Result<shader>
        {
            auto data = detail::load_shader(S, vkc::spirv::Words{ words.begin(), words.end() }, name, build);
            if (!data) return std::unexpected{ std::move(data.error()) };
            return shader{ std::move(*data) };
        }

        /** A source, built by vkc (only if it changed). Remembers it: refreshed() and the pipelines reload from it. */
        [[nodiscard]] static auto compile(const std::filesystem::path& source, const vkc::BuildDesc& build = {}) -> Result<shader>
        {
            auto data = detail::compile_shader(S, source, build);
            if (!data) return std::unexpected{ std::move(data.error()) };
            return shader{ std::move(*data) };
        }

        [[nodiscard]] auto reflection() const noexcept -> const Reflection& { return data_->reflection; }
        [[nodiscard]] auto bindings() const noexcept -> std::span<const Binding> { return data_->reflection.bindings; }
        [[nodiscard]] auto push_constants() const noexcept -> const std::optional<PushConstants>& { return data_->reflection.push; }
        [[nodiscard]] auto local_size() const noexcept -> const std::array<std::uint32_t, 3>& { return data_->reflection.local_size; }
        [[nodiscard]] auto entry() const noexcept -> const std::string& { return data_->reflection.entry; }
        [[nodiscard]] auto module() const noexcept -> vk::ShaderModule { return *data_->module; }
        [[nodiscard]] auto words() const noexcept -> std::span<const std::uint32_t> { return data_->words; }
        [[nodiscard]] auto file() const noexcept -> const std::filesystem::path& { return data_->spv; }
        [[nodiscard]] auto source() const noexcept -> const std::optional<std::filesystem::path>& { return data_->source; }
        [[nodiscard]] auto data() const noexcept OWL_LIFETIMEBOUND -> const vkl::ref_ptr<detail::ShaderData>& { return data_; }

        /** This shader with the newest code: itself if the source is unchanged, rebuilt if it changed. */
        [[nodiscard]] auto refreshed() const -> Result<shader>
        {
            auto data = detail::refresh(data_);
            if (!data) return std::unexpected{ std::move(data.error()) };
            return shader{ std::move(*data) };
        }

        /** Same compiled code (refreshed() returned the shader unchanged). */
        [[nodiscard]] auto same_as(const shader& other) const noexcept -> bool { return data_.get() == other.data_.get(); }

    private:
        explicit shader(vkl::ref_ptr<detail::ShaderData> data) : data_{ std::move(data) } {}

        vkl::ref_ptr<detail::ShaderData> data_;
    };

    // ───────────── layout: the descriptor sets + push constants of a whole program ─────────────

    /**
     * What a recording needs to allocate its descriptor sets: the same for every
     * draw of a layout, so Layout::create works it out once.
     */
    struct SetPlan
    {
        static constexpr std::size_t max_sets = 32;   ///< Layout::create refuses more; maxBoundDescriptorSets is 32 at most on the drivers known

        std::vector<vk::DescriptorPoolSize>  sizes{};     ///< One pool with exactly these holds one recording's sets
        std::vector<std::uint32_t>           indices{};   ///< The set numbers in use, in order; the shaders may skip some
        std::vector<vk::DescriptorSetLayout> layouts{};   ///< Theirs, one per index
        /** One more set, which needs none of that: its descriptors go with the commands (Vulkan 1.4). One a layout may have. */
        std::optional<std::uint32_t>         pushed{};
        static constexpr std::uint32_t       max_pushed = 32;   ///< Every GPU takes so many (maxPushDescriptors)
    };

    /**
     * Set layouts and the pipeline layout, merged from every stage's
     * reflection: a binding two stages use gets both stage bits; the same
     * set/binding with two types is an error. Pipelines and shader objects
     * share this type.
     */
    class Layout final : public vkl::RefCounted<Layout>
    {
    public:
        class Key { Key() = default; friend class Layout; };   // passkey: only create() makes one

        /** 'name' labels the Vulkan objects in debuggers. */
        [[nodiscard]] static auto create(std::span<const Reflection* const> stages, std::string_view name)
            -> Result<vkl::ref_ptr<Layout>>;

        Layout(Key, vkl::ref_ptr<vkl::GpuContext> ctx, std::vector<Binding> bindings, std::optional<PushConstants> push,
               std::vector<vk::DescriptorSetLayout> sets, SetPlan plan, vk::PipelineLayout layout) noexcept;
        ~Layout();
        Layout(const Layout&)                    = delete;
        auto operator=(const Layout&) -> Layout& = delete;

        [[nodiscard]] auto pipeline_layout() const noexcept -> vk::PipelineLayout { return layout_; }
        [[nodiscard]] auto set_layouts() const noexcept OWL_LIFETIMEBOUND -> std::span<const vk::DescriptorSetLayout> { return sets_; }
        [[nodiscard]] auto bindings() const noexcept OWL_LIFETIMEBOUND -> std::span<const Binding> { return bindings_; }
        [[nodiscard]] auto push_constants() const noexcept OWL_LIFETIMEBOUND -> const std::optional<PushConstants>& { return push_; }
        [[nodiscard]] auto plan() const noexcept OWL_LIFETIMEBOUND -> const SetPlan& { return plan_; }
        [[nodiscard]] auto context() const noexcept OWL_LIFETIMEBOUND -> const vkl::ref_ptr<vkl::GpuContext>& { return ctx_; }

        /** The binding called 'name' (variable or block name), or nullptr. */
        [[nodiscard]] auto find(std::string_view name) const noexcept OWL_LIFETIMEBOUND -> const Binding*;

    private:
        vkl::ref_ptr<vkl::GpuContext>        ctx_;   // the device outlives every layout made on it
        std::vector<Binding>                 bindings_;
        std::optional<PushConstants>         push_;
        std::vector<vk::DescriptorSetLayout> sets_;   // one per set index 0..max, empty ones included
        SetPlan                              plan_;
        vk::PipelineLayout                   layout_;
    };

    // ───────────── what gets bound: a pipeline or a set of shader objects ─────────────

    /** How a graphics program rasterizes. Pipelines bake it; shader objects set it as dynamic state. */
    struct DrawState
    {
        static constexpr std::uint32_t max_colors = 8;   ///< maxColorAttachments of the desktop drivers

        vk::PrimitiveTopology topology      = vk::PrimitiveTopology::eTriangleList;
        vk::CullModeFlags     cull          = vk::CullModeFlagBits::eNone;
        vk::FrontFace         front         = vk::FrontFace::eCounterClockwise;
        bool                  blend         = false;   ///< Alpha blending (src alpha, 1 - src alpha)
        bool                  premultiplied = false;   ///< With 'blend': the colors come already multiplied by their alpha (1, 1 - src alpha), as Qt Quick's do
        bool                  depth_test    = false;
        bool                  depth_write   = false;
        vk::CompareOp         depth_compare = vk::CompareOp::eLess;
        std::uint32_t         colors        = 1;       ///< Color attachments drawn into
        vk::SampleCountFlagBits samples     = vk::SampleCountFlagBits::e1;   ///< As the images drawn into
    };

    namespace detail
    {
        /**
         * The Vulkan objects one recording binds: a pipeline, or shader
         * objects, and the layout. Kept by the command buffer (Cmd::keep), so
         * a hot reload can swap in a new Program while frames in flight still
         * run the old one: it dies when the last of them finishes.
         */
        class Program final : public vkl::RefCounted<Program>
        {
        public:
            Program(vkl::ref_ptr<Layout> layout, vk::PipelineBindPoint point, vk::Pipeline pipeline,
                    std::vector<std::pair<vk::ShaderStageFlagBits, vk::ShaderEXT>> objects, DrawState state) noexcept;
            ~Program();
            Program(const Program&)                    = delete;
            auto operator=(const Program&) -> Program& = delete;

            vkl::ref_ptr<Layout>                                           layout;
            vk::PipelineBindPoint                                          point;
            vk::Pipeline                                                   pipeline;   ///< Null for shader objects
            std::vector<std::pair<vk::ShaderStageFlagBits, vk::ShaderEXT>> objects;    ///< Empty for a pipeline
            DrawState                                                      state;      ///< Shader objects: set at bind time
        };

        /** Something that can rebuild itself from its sources. */
        class Reloadable
        {
        public:
            [[nodiscard]] virtual auto reload() -> Result<bool> = 0;
            [[nodiscard]] virtual auto label() const -> std::string = 0;

        protected:
            Reloadable() = default;
            ~Reloadable() = default;   // never deleted through this: the registry only observes
            Reloadable(const Reloadable&)                    = default;
            auto operator=(const Reloadable&) -> Reloadable& = default;
        };

        void register_reloadable(Reloadable* item);
        void unregister_reloadable(Reloadable* item);
    }

    /**
     * Rebuilds every pipeline and shader-object set whose sources changed
     * (vkc decides: mtime + stamp). Call it once a frame or on a key: a
     * failed compile keeps the old code running and comes back here.
     * Returns how many reloaded, and the errors.
     */
    struct ReloadReport
    {
        std::size_t        reloaded = 0;
        std::vector<Error> errors;
    };
    [[nodiscard]] auto reload_all() -> ReloadReport;

    // ───────────── VK_EXT_shader_object ─────────────

    /**
     * Shaders bound like state, without a pipeline: no pipeline to compile
     * per state combination, the rasterization comes from DrawState at bind
     * time. Needs GpuContext::shader_objects() (lavapipe, NVIDIA, Mesa).
     */
    class Objects final : public vkl::RefCounted<Objects>, private detail::Reloadable
    {
    public:
        class Key { Key() = default; friend class Objects; };

        [[nodiscard]] static auto compute(const shader<Stage::compute>& cs, std::string_view name = "compute objects")
            -> Result<vkl::ref_ptr<Objects>>;
        /** Linked (VK_SHADER_CREATE_LINK_STAGE_BIT_EXT): the driver may optimize across the two. */
        [[nodiscard]] static auto graphics(const shader<Stage::vertex>& vs, const shader<Stage::fragment>& fs, const DrawState& state = {},
                                           std::string_view name = "graphics objects") -> Result<vkl::ref_ptr<Objects>>;

        Objects(Key, std::vector<vkl::ref_ptr<detail::ShaderData>> shaders, vkl::ref_ptr<detail::Program> program, std::string name);
        ~Objects();
        Objects(const Objects&)                    = delete;
        auto operator=(const Objects&) -> Objects& = delete;

        /** What a recording binds now (a reload replaces it; recordings in flight keep theirs). */
        [[nodiscard]] auto program() const -> vkl::ref_ptr<detail::Program>;
        [[nodiscard]] auto reload() -> Result<bool> override;

    private:
        [[nodiscard]] auto label() const -> std::string override { return name_; }

        mutable owl::async::mutex<std::jthread> mutex_;
        std::vector<vkl::ref_ptr<detail::ShaderData>>  shaders_ OWL_GUARDED_BY(mutex_);
        vkl::ref_ptr<detail::Program>                  program_ OWL_GUARDED_BY(mutex_);
        std::string                                    name_;
    };
}
