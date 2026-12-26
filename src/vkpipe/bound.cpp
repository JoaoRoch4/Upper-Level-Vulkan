#include <vkpipe/vkpipe.hpp>
#include <vkl/debug.hpp>
#include <algorithm>
#include <array>
#include <format>

namespace vkpipe
{
    namespace
    {
        constexpr auto is_buffer(vk::DescriptorType t) noexcept -> bool
        {
            return t == vk::DescriptorType::eStorageBuffer || t == vk::DescriptorType::eUniformBuffer;
        }
        constexpr auto is_image(vk::DescriptorType t) noexcept -> bool
        {
            return t == vk::DescriptorType::eCombinedImageSampler || t == vk::DescriptorType::eSampledImage
                || t == vk::DescriptorType::eStorageImage;
        }
        static_assert(is_buffer(vk::DescriptorType::eUniformBuffer) && !is_image(vk::DescriptorType::eUniformBuffer));

        /** The same value for each color attachment a draw may have: shader objects set it on every draw, so the compiler lays it out. */
        template <typename T>
        consteval auto for_every_color(T value) -> std::array<T, vkshd::DrawState::max_colors>
        {
            std::array<T, vkshd::DrawState::max_colors> all{};
            all.fill(value);
            return all;
        }
        constexpr auto never         = for_every_color(vk::Bool32{ vk::False });
        constexpr auto always        = for_every_color(vk::Bool32{ vk::True });
        constexpr auto every_channel = for_every_color(vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG
                                                       | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA);
        constexpr auto alpha_over    = for_every_color(vk::ColorBlendEquationEXT{   // src alpha, 1 - src alpha
            vk::BlendFactor::eSrcAlpha, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd,
            vk::BlendFactor::eOne, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd });
        constexpr auto premultiplied_over = for_every_color(vk::ColorBlendEquationEXT{   // 1, 1 - src alpha
            vk::BlendFactor::eOne, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd,
            vk::BlendFactor::eOne, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd });

        /**
         * One recording's descriptor pool. Kept by the command buffer, so it
         * (and its sets) die after the GPU finished that recording: binding
         * never rewrites a set a frame in flight is still reading.
         */
        class DescriptorPool final : public vkl::RefCounted<DescriptorPool>
        {
        public:
            DescriptorPool(vkl::ref_ptr<vkl::GpuContext> ctx, vk::DescriptorPool pool) noexcept : ctx_{ std::move(ctx) }, pool_{ pool } {}
            ~DescriptorPool() { ctx_->deletion().retire(pool_); }
            DescriptorPool(const DescriptorPool&)                    = delete;
            auto operator=(const DescriptorPool&) -> DescriptorPool& = delete;

        private:
            vkl::ref_ptr<vkl::GpuContext> ctx_;
            vk::DescriptorPool            pool_;
        };

        /** "values (set 0, binding 0, StorageBuffer)": how errors name a binding. */
        auto describe(const vkshd::Binding& b) -> std::string
        {
            return std::format("\"{}\" (set {}, binding {}, {})", b.name.empty() ? b.block : b.name, b.set, b.binding, vk::to_string(b.type));
        }
    }

    Bound::Bound(vkl::Cmd cmd, vkl::ref_ptr<vkshd::detail::Program> program)
        : cmd_{ cmd }
        , program_{ std::move(program) }
        , writes_{}
        , push_{}
        , extent_{}
        , error_{}
    {
    }

    auto Bound::fail(Error error) -> Bound&
    {
        if (!error_) error_ = std::move(error);   // the first one is the cause, the rest follow from it
        return *this;
    }

    /** The binding, or an error that lists the names that do exist. */
    auto Bound::find(std::string_view name) -> const vkshd::Binding*
    {
        if (const vkshd::Binding* b = program_->layout->find(name)) return b;
        std::string known;
        for (const vkshd::Binding& b : program_->layout->bindings()) known += (known.empty() ? "" : ", ") + describe(b);
        fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("no binding called \"{}\"; the shaders have: {}", name, known.empty() ? "none" : known) });
        return nullptr;
    }

    auto Bound::bind(std::string_view name, const vkl::ref_ptr<vkl::GpuBuffer>& buffer) -> Bound&
    {
        if (!buffer) return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("bind(\"{}\"): null buffer", name) });
        cmd_.keep(buffer);   // alive until the GPU is done with this recording
        return bind(name, buffer->buffer(), 0, vk::WholeSize);
    }

    auto Bound::bind(std::string_view name, vk::Buffer buffer, vk::DeviceSize offset, vk::DeviceSize size) -> Bound&
    {
        const vkshd::Binding* b = find(name);
        if (b == nullptr) return *this;
        if (!is_buffer(b->type))
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("{} is not a buffer binding", describe(*b)) });
        writes_.push_back(Write{ .binding = b, .buffer = vk::DescriptorBufferInfo{ buffer, offset, size } });
        return *this;
    }

    auto Bound::bind(std::string_view name, vk::ImageView view, vk::ImageLayout layout, vk::Sampler sampler) -> Bound&
    {
        const vkshd::Binding* b = find(name);
        if (b == nullptr) return *this;
        if (!is_image(b->type))
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("{} is not an image binding", describe(*b)) });
        if (b->type == vk::DescriptorType::eCombinedImageSampler && !sampler)
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("{} needs a sampler", describe(*b)) });
        writes_.push_back(Write{ .binding = b, .image = vk::DescriptorImageInfo{ sampler, view, layout } });
        return *this;
    }

    auto Bound::bind(std::string_view name, vk::Sampler sampler) -> Bound&
    {
        const vkshd::Binding* b = find(name);
        if (b == nullptr) return *this;
        if (b->type != vk::DescriptorType::eSampler)
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("{} is not a sampler of its own", describe(*b)) });
        writes_.push_back(Write{ .binding = b, .image = vk::DescriptorImageInfo{ sampler, {}, vk::ImageLayout::eUndefined } });
        return *this;
    }

    auto Bound::push_bytes(std::span<const std::byte> bytes) -> Bound&
    {
        const auto& range = program_->layout->push_constants();
        if (!range) return fail(Error{ .kind = ErrorKind::WrongType, .message = "push(): the shaders have no push constants" });
        if (bytes.size() > range->size)
            return fail(Error{ .kind = ErrorKind::WrongType, .message = std::format("push(): {} bytes, the shaders' block is {}", bytes.size(), range->size) });
        push_.assign(bytes.begin(), bytes.end());
        return *this;
    }

    auto Bound::viewport(vk::Extent2D extent) -> Bound&
    {
        extent_ = extent;
        return *this;
    }

    /**
     * Records everything gathered so far, in an order Vulkan accepts: bind the
     * program, its dynamic state, then the descriptor sets and push constants.
     */
    auto Bound::flush(vk::PipelineBindPoint expected) -> Result<void>
    {
        if (error_) return std::unexpected{ *error_ };
        const vkshd::detail::Program& program = *program_;
        const vkshd::Layout&          layout  = *program.layout;
        if (program.point != expected)
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType,
                                           .message = expected == vk::PipelineBindPoint::eCompute ? "dispatch() on a graphics program" : "draw() on a compute program" } };
        if (!cmd_.can_keep())
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType,
                                           .message = "this Cmd can't keep objects alive: record with vkl::CmdBuffer, a Frame or a GpuThread job" } };
        for (const vkshd::Binding& b : layout.bindings())
            if (std::ranges::none_of(writes_, [&b](const Write& w) { return w.binding == &b; }))
                return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("{} was never bound", describe(b)) } };

        // ── the program ──
        if (program.pipeline) cmd_.bindPipeline(program.point, program.pipeline);
        else
        {
            for (const auto& [stage, object] : program.objects) cmd_.bindShadersEXT(stage, object);
        }

        // ── dynamic state: viewport and scissor; with shader objects, everything a pipeline would have baked ──
        if (program.point == vk::PipelineBindPoint::eGraphics)
        {
            if (!extent_)
                return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "draw() without viewport(extent): the render area is needed" } };
            const vk::Viewport viewport{ 0.0F, 0.0F, static_cast<float>(extent_->width), static_cast<float>(extent_->height), 0.0F, 1.0F };
            const vk::Rect2D   scissor{ { 0, 0 }, *extent_ };
            if (program.pipeline)
            {
                cmd_.setViewport(0, viewport);
                cmd_.setScissor(0, scissor);
            }
            else
            {
                const vkshd::DrawState& s = program.state;
                cmd_.setViewportWithCount(viewport);
                cmd_.setScissorWithCount(scissor);
                cmd_.setRasterizerDiscardEnable(vk::False);
                cmd_.setPolygonModeEXT(vk::PolygonMode::eFill);
                cmd_.setRasterizationSamplesEXT(s.samples);
                const vk::SampleMask all = ~vk::SampleMask{ 0 };
                cmd_.setSampleMaskEXT(s.samples, all);
                cmd_.setAlphaToCoverageEnableEXT(vk::False);
                cmd_.setCullMode(s.cull);
                cmd_.setFrontFace(s.front);
                cmd_.setDepthTestEnable(s.depth_test);
                cmd_.setDepthWriteEnable(s.depth_write);
                cmd_.setDepthCompareOp(s.depth_compare);
                cmd_.setDepthBoundsTestEnable(vk::False);
                cmd_.setDepthBiasEnable(vk::False);
                cmd_.setStencilTestEnable(vk::False);
                cmd_.setPrimitiveTopology(s.topology);
                cmd_.setPrimitiveRestartEnable(vk::False);
                cmd_.setVertexInputEXT({}, {});   // no vertex buffers: same as the pipelines' empty vertex input
                if (s.colors > 0)
                {
                    const auto& blends   = s.blend ? always : never;
                    const auto& equation = s.premultiplied ? premultiplied_over : alpha_over;
                    cmd_.setColorBlendEnableEXT(0, vk::ArrayProxy{ s.colors, blends.data() });
                    cmd_.setColorWriteMaskEXT(0, vk::ArrayProxy{ s.colors, every_channel.data() });
                    // Set even with blending off: the validation layer requires it for every
                    // attachment a fragment shader writes (VUID-vkCmdDraw-rasterizerDiscardEnable-09418)
                    cmd_.setColorBlendEquationEXT(0, vk::ArrayProxy{ s.colors, equation.data() });
                }
            }
        }

        // ── descriptors: one set goes with the commands; others, if any, from a fresh pool per recording, sized exactly ──
        const vkshd::SetPlan& plan = layout.plan();   // which sets and how many descriptors: worked out once, with the layout
        std::array<vk::DescriptorSet, vkshd::SetPlan::max_sets> sets{};   // Layout::create refused more
        const vk::Device device = layout.context()->device();
        if (!plan.indices.empty())
        {
            auto [pool_result, pool] = device.createDescriptorPool(
                vk::DescriptorPoolCreateInfo{}.setMaxSets(static_cast<std::uint32_t>(plan.indices.size())).setPoolSizes(plan.sizes));
            if (pool_result != vk::Result::eSuccess)
                return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = std::format("vkCreateDescriptorPool: {}", vk::to_string(pool_result)) } };
            cmd_.keep(vkl::make_ref<DescriptorPool>(layout.context(), pool));   // retired after the GPU is done

            const vk::DescriptorSetAllocateInfo info{ pool, plan.layouts };
            const vk::Result sets_result = device.allocateDescriptorSets(&info, sets.data());
            if (sets_result != vk::Result::eSuccess)
                return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = std::format("vkAllocateDescriptorSets: {}", vk::to_string(sets_result)) } };
        }
        if (!layout.bindings().empty())
        {
            const auto write_of = [](const Write& w, vk::DescriptorSet set) {
                auto write = vk::WriteDescriptorSet{ set, w.binding->binding, 0, 1, w.binding->type };
                if (is_buffer(w.binding->type)) write.setPBufferInfo(&w.buffer);
                else write.setPImageInfo(&w.image);
                return write;
            };
            std::vector<vk::WriteDescriptorSet> writes;
            writes.reserve(writes_.size());
            if (plan.pushed)
            {
                for (const Write& w : writes_)
                    if (w.binding->set == plan.pushed) writes.push_back(write_of(w, {}));
                cmd_.pushDescriptorSet(program.point, layout.pipeline_layout(), *plan.pushed, writes);
                writes.clear();
            }
            for (const Write& w : writes_)
            {
                if (w.binding->set == plan.pushed) continue;
                const auto index = static_cast<std::size_t>(std::ranges::find(plan.indices, w.binding->set) - plan.indices.begin());
                writes.push_back(write_of(w, sets[index]));
            }
            if (!writes.empty()) device.updateDescriptorSets(writes, {});
            for (std::size_t i = 0; i < plan.indices.size(); ++i)   // sets may skip numbers: bind each at its own index
                cmd_.bindDescriptorSets(program.point, layout.pipeline_layout(), plan.indices[i], sets[i], {});
        }

        if (!push_.empty())
        {
            const auto& range = *layout.push_constants();
            cmd_.pushConstants(layout.pipeline_layout(), range.stages, range.offset, static_cast<std::uint32_t>(push_.size()), push_.data());
        }
        cmd_.keep(program_);   // a hot reload can't destroy what this recording uses
        return {};
    }

    auto Bound::dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z) -> Result<void>
    {
        if (auto flushed = flush(vk::PipelineBindPoint::eCompute); !flushed) return flushed;
        cmd_.dispatch(x, y, z);
        return {};
    }

    auto Bound::draw(std::uint32_t vertices, std::uint32_t instances) -> Result<void>
    {
        if (auto flushed = flush(vk::PipelineBindPoint::eGraphics); !flushed) return flushed;
        cmd_.draw(vertices, instances, 0, 0);
        return {};
    }

    auto Bound::draw_indexed(const vkl::ref_ptr<vkl::GpuBuffer>& vertices, const vkl::ref_ptr<vkl::GpuBuffer>& indices,
                             std::uint32_t first, std::uint32_t count) -> Result<void>
    {
        if (auto flushed = flush(vk::PipelineBindPoint::eGraphics); !flushed) return flushed;
        cmd_.bindVertexBuffers(0, vertices->buffer(), vk::DeviceSize{ 0 });
        cmd_.bindIndexBuffer(indices->buffer(), 0, vk::IndexType::eUint32);
        cmd_.drawIndexed(count, 1, first, 0, 0);
        cmd_.keep(vertices);
        cmd_.keep(indices);
        return {};
    }
}
