#include <vkpipe/vkpipe.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <array>
#include <format>

namespace vkpipe
{
    namespace
    {
        auto failure(std::string_view call, vk::Result result) -> Error
        {
            return Error{ .kind = ErrorKind::Vulkan, .message = std::format("{}: {}", call, vk::to_string(result)) };
        }

        auto cache_of(const vkl::ref_ptr<Cache>& cache) -> vk::PipelineCache { return cache ? cache->handle() : vk::PipelineCache{}; }

        auto make(const ComputeDesc& desc) -> Result<vkl::ref_ptr<vkshd::detail::Program>>
        {
            const std::array reflections{ &desc.shader.reflection() };
            auto layout = vkshd::Layout::create(reflections, desc.name);
            if (!layout) return std::unexpected{ std::move(layout.error()) };

            const vk::Device device = vkl::global::gpu->device();
            const auto stage = vk::PipelineShaderStageCreateInfo{}
                                   .setStage(vk::ShaderStageFlagBits::eCompute)
                                   .setModule(desc.shader.module())
                                   .setPName(desc.shader.entry().c_str());
            auto [result, handle] = device.createComputePipeline(cache_of(desc.cache),
                                                                 vk::ComputePipelineCreateInfo{}.setStage(stage).setLayout((*layout)->pipeline_layout()));
            if (result != vk::Result::eSuccess) return std::unexpected{ failure("vkCreateComputePipelines", result) };
            vkl::debug::name(device, handle, "{}", desc.name);
            return vkl::make_ref<vkshd::detail::Program>(std::move(*layout), vk::PipelineBindPoint::eCompute, handle,
                                                         std::vector<std::pair<vk::ShaderStageFlagBits, vk::ShaderEXT>>{}, DrawState{});
        }

        /**
         * Dynamic rendering (formats instead of a VkRenderPass) and dynamic
         * viewport/scissor: one pipeline serves any window size.
         */
        auto make(const GraphicsDesc& desc) -> Result<vkl::ref_ptr<vkshd::detail::Program>>
        {
            const std::array reflections{ &desc.vertex.reflection(), &desc.fragment.reflection() };
            auto layout = vkshd::Layout::create(reflections, desc.name);
            if (!layout) return std::unexpected{ std::move(layout.error()) };

            const DrawState& s = desc.state;
            const std::array stages{
                vk::PipelineShaderStageCreateInfo{}.setStage(vk::ShaderStageFlagBits::eVertex).setModule(desc.vertex.module()).setPName(desc.vertex.entry().c_str()),
                vk::PipelineShaderStageCreateInfo{}.setStage(vk::ShaderStageFlagBits::eFragment).setModule(desc.fragment.module()).setPName(desc.fragment.entry().c_str()),
            };
            // Without attributes the vertices come from the shader (gl_VertexIndex), or from buffers it reads
            const vk::VertexInputBindingDescription buffer{ 0, desc.vertices.stride, vk::VertexInputRate::eVertex };
            auto vertex_input = vk::PipelineVertexInputStateCreateInfo{};
            if (!desc.vertices.attributes.empty())
                vertex_input.setVertexBindingDescriptions(buffer).setVertexAttributeDescriptions(desc.vertices.attributes);
            const vk::PipelineInputAssemblyStateCreateInfo assembly{ {}, s.topology };
            const auto viewport = vk::PipelineViewportStateCreateInfo{}.setViewportCount(1).setScissorCount(1);   // values are dynamic
            const auto raster   = vk::PipelineRasterizationStateCreateInfo{}
                                    .setPolygonMode(vk::PolygonMode::eFill).setCullMode(s.cull).setFrontFace(s.front).setLineWidth(1.0F);
            const vk::PipelineMultisampleStateCreateInfo   multisample{ {}, s.samples };
            const auto depth = vk::PipelineDepthStencilStateCreateInfo{}
                                   .setDepthTestEnable(s.depth_test).setDepthWriteEnable(s.depth_write).setDepthCompareOp(s.depth_compare);
            const auto attachment = vk::PipelineColorBlendAttachmentState{}
                                        .setBlendEnable(s.blend)
                                        .setSrcColorBlendFactor(s.premultiplied ? vk::BlendFactor::eOne : vk::BlendFactor::eSrcAlpha)
                                        .setDstColorBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
                                        .setColorBlendOp(vk::BlendOp::eAdd)
                                        .setSrcAlphaBlendFactor(vk::BlendFactor::eOne)
                                        .setDstAlphaBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
                                        .setAlphaBlendOp(vk::BlendOp::eAdd)
                                        .setColorWriteMask(vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG
                                                           | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA);
            const std::vector<vk::PipelineColorBlendAttachmentState> attachments(desc.colors.size(), attachment);
            const auto blend = vk::PipelineColorBlendStateCreateInfo{}.setAttachments(attachments);
            const std::array dynamic{ vk::DynamicState::eViewport, vk::DynamicState::eScissor };
            const auto dynamic_state = vk::PipelineDynamicStateCreateInfo{}.setDynamicStates(dynamic);
            auto rendering = vk::PipelineRenderingCreateInfo{}.setColorAttachmentFormats(desc.colors).setDepthAttachmentFormat(desc.depth);

            const auto info = vk::GraphicsPipelineCreateInfo{}
                                  .setPNext(&rendering)
                                  .setStages(stages)
                                  .setPVertexInputState(&vertex_input)
                                  .setPInputAssemblyState(&assembly)
                                  .setPViewportState(&viewport)
                                  .setPRasterizationState(&raster)
                                  .setPMultisampleState(&multisample)
                                  .setPDepthStencilState(&depth)
                                  .setPColorBlendState(&blend)
                                  .setPDynamicState(&dynamic_state)
                                  .setLayout((*layout)->pipeline_layout());
            const vk::Device device = vkl::global::gpu->device();
            auto [result, handle]   = device.createGraphicsPipeline(cache_of(desc.cache), info);
            if (result != vk::Result::eSuccess) return std::unexpected{ failure("vkCreateGraphicsPipelines", result) };
            vkl::debug::name(device, handle, "{}", desc.name);
            DrawState state = s;
            state.colors    = static_cast<std::uint32_t>(desc.colors.size());
            return vkl::make_ref<vkshd::detail::Program>(std::move(*layout), vk::PipelineBindPoint::eGraphics, handle,
                                                         std::vector<std::pair<vk::ShaderStageFlagBits, vk::ShaderEXT>>{}, state);
        }

        /** Whether a pipeline says what it renders into; compute renders into nothing. */
        auto has_targets(const ComputeDesc&) -> bool { return true; }
        auto has_targets(const GraphicsDesc& desc) -> bool { return !desc.colors.empty() || desc.depth != vk::Format::eUndefined; }

        /** The desc with every shader at its newest code; nullopt when none changed. */
        auto refreshed(const ComputeDesc& desc) -> Result<std::optional<ComputeDesc>>
        {
            auto cs = desc.shader.refreshed();
            if (!cs) return std::unexpected{ std::move(cs.error()) };
            if (cs->same_as(desc.shader)) return std::nullopt;
            ComputeDesc next = desc;
            next.shader      = std::move(*cs);
            return next;
        }

        auto refreshed(const GraphicsDesc& desc) -> Result<std::optional<GraphicsDesc>>
        {
            auto vs = desc.vertex.refreshed();
            if (!vs) return std::unexpected{ std::move(vs.error()) };
            auto fs = desc.fragment.refreshed();
            if (!fs) return std::unexpected{ std::move(fs.error()) };
            if (vs->same_as(desc.vertex) && fs->same_as(desc.fragment)) return std::nullopt;
            GraphicsDesc next = desc;
            next.vertex       = std::move(*vs);
            next.fragment     = std::move(*fs);
            return next;
        }
    }

    template <kind K>
    auto pipeline<K>::create(Desc desc) -> Result<vkl::ref_ptr<pipeline>>
    {
        if (!vkl::global::gpu) return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = "vkl::global::gpu is not initialized" } };
        if (!has_targets(desc))
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "a graphics pipeline needs .colors or .depth (the formats it renders into)" } };
        auto program = make(desc);
        if (!program) return std::unexpected{ std::move(program.error()) };
        return vkl::make_ref<pipeline>(Key{}, std::move(desc), std::move(*program));
    }

    template <kind K>
    pipeline<K>::pipeline(Key, Desc desc, vkl::ref_ptr<vkshd::detail::Program> program)
        : mutex_{ "a pipeline" }
        , desc_{ std::move(desc) }
        , program_{ std::move(program) }
    {
        vkshd::detail::register_reloadable(this);
    }

    template <kind K>
    pipeline<K>::~pipeline()
    {
        vkshd::detail::unregister_reloadable(this);
    }

    template <kind K>
    auto pipeline<K>::program() const -> vkl::ref_ptr<vkshd::detail::Program>
    {
        const owl::async::lock lock{ mutex_ };
        return program_;
    }

    template <kind K>
    auto pipeline<K>::label() const -> std::string
    {
        const owl::async::lock lock{ mutex_ };
        return desc_.name;
    }

    /** A source changed: new shaders, new pipeline, swapped in; the old one lives on in the recordings that kept it. */
    template <kind K>
    auto pipeline<K>::reload() -> Result<bool>
    {
        const owl::async::lock lock{ mutex_ };
        auto next = refreshed(desc_);
        if (!next) return std::unexpected{ std::move(next.error()) };
        if (!*next) return false;
        auto program = make(**next);
        if (!program) return std::unexpected{ std::move(program.error()) };
        desc_    = std::move(**next);
        program_ = std::move(*program);
        return true;
    }

    template class pipeline<kind::compute>;
    template class pipeline<kind::graphics>;
}
