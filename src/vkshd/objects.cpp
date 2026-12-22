#include <vkshd/vkshd.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <format>

namespace vkshd
{
    namespace detail
    {
        Program::Program(vkl::ref_ptr<Layout> layout_, vk::PipelineBindPoint point_, vk::Pipeline pipeline_,
                         std::vector<std::pair<vk::ShaderStageFlagBits, vk::ShaderEXT>> objects_, DrawState state_) noexcept
            : layout{ std::move(layout_) }
            , point{ point_ }
            , pipeline{ pipeline_ }
            , objects{ std::move(objects_) }
            , state{ state_ }
        {
        }

        /** Last reference gone = no recording uses it any more (Cmd::keep held one until the GPU finished). */
        Program::~Program()
        {
            vkl::DeletionQueue& deletion = layout->context()->deletion();
            if (pipeline) deletion.retire(pipeline);
            for (const auto& [stage, object] : objects) deletion.retire(object);
        }
    }

    namespace
    {
        /**
         * Shader objects for 1 (compute) or 2 (vertex + fragment) shaders. Two
         * are created in one call with LINK_STAGE: the driver may then optimize
         * across them, as it would inside a pipeline.
         */
        auto make_program(const std::vector<vkl::ref_ptr<detail::ShaderData>>& shaders, const DrawState& state, std::string_view name)
            -> Result<vkl::ref_ptr<detail::Program>>
        {
            if (!vkl::global::gpu || !vkl::global::gpu->shader_objects())
                return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = "VK_EXT_shader_object is not enabled on this GPU (GpuContext::shader_objects())" } };
            if (state.colors > DrawState::max_colors)
                return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("{} color attachments: {} at most", state.colors, DrawState::max_colors) } };
            const vk::Device device = vkl::global::gpu->device();

            std::vector<const Reflection*> reflections;
            for (const auto& s : shaders) reflections.push_back(&s->reflection);
            auto layout = Layout::create(reflections, name);
            if (!layout) return std::unexpected{ std::move(layout.error()) };

            const bool linked = shaders.size() > 1;
            std::vector<vk::PushConstantRange> ranges;
            if (const auto& push = (*layout)->push_constants()) ranges.emplace_back(push->stages, push->offset, push->size);

            std::vector<vk::ShaderCreateInfoEXT> infos;
            for (std::size_t i = 0; i < shaders.size(); ++i)
            {
                const detail::ShaderData& s    = *shaders[i];
                const vk::ShaderStageFlagBits flag = vkc::info(s.reflection.stage).flag;
                infos.push_back(vk::ShaderCreateInfoEXT{}
                                    .setFlags(linked ? vk::ShaderCreateFlagBitsEXT::eLinkStage : vk::ShaderCreateFlagsEXT{})
                                    .setStage(flag)
                                    // The vertex shader names the stage after it (fragment); the last one names none
                                    .setNextStage(i + 1 < shaders.size() ? vk::ShaderStageFlags{ vkc::info(shaders[i + 1]->reflection.stage).flag }
                                                                         : vk::ShaderStageFlags{})
                                    .setCodeType(vk::ShaderCodeTypeEXT::eSpirv)
                                    .setCodeSize(s.words.size() * sizeof(std::uint32_t))
                                    .setPCode(s.words.data())
                                    .setPName(s.reflection.entry.c_str())
                                    // count + pointer: Vulkan-Hpp's ArrayProxy doesn't take a std::span
                                    .setSetLayoutCount(static_cast<std::uint32_t>((*layout)->set_layouts().size()))
                                    .setPSetLayouts((*layout)->set_layouts().data())
                                    .setPushConstantRanges(ranges));
            }
            auto [result, created] = device.createShadersEXT(infos);
            if (result != vk::Result::eSuccess)
                return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = std::format("vkCreateShadersEXT: {}", vk::to_string(result)) } };

            std::vector<std::pair<vk::ShaderStageFlagBits, vk::ShaderEXT>> objects;
            for (std::size_t i = 0; i < created.size(); ++i)
            {
                vkl::debug::name(device, created[i], "{} {}", name, vkc::info(shaders[i]->reflection.stage).short_name);
                objects.emplace_back(infos[i].stage, created[i]);
            }
            const auto point = shaders.front()->reflection.stage == Stage::compute ? vk::PipelineBindPoint::eCompute
                                                                                   : vk::PipelineBindPoint::eGraphics;
            return vkl::make_ref<detail::Program>(std::move(*layout), point, vk::Pipeline{}, std::move(objects), state);
        }
    }

    auto Objects::compute(const shader<Stage::compute>& cs, std::string_view name) -> Result<vkl::ref_ptr<Objects>>
    {
        std::vector<vkl::ref_ptr<detail::ShaderData>> shaders{ cs.data() };
        auto program = make_program(shaders, {}, name);
        if (!program) return std::unexpected{ std::move(program.error()) };
        return vkl::make_ref<Objects>(Key{}, std::move(shaders), std::move(*program), std::string{ name });
    }

    auto Objects::graphics(const shader<Stage::vertex>& vs, const shader<Stage::fragment>& fs, const DrawState& state,
                           std::string_view name) -> Result<vkl::ref_ptr<Objects>>
    {
        std::vector<vkl::ref_ptr<detail::ShaderData>> shaders{ vs.data(), fs.data() };
        auto program = make_program(shaders, state, name);
        if (!program) return std::unexpected{ std::move(program.error()) };
        return vkl::make_ref<Objects>(Key{}, std::move(shaders), std::move(*program), std::string{ name });
    }

    Objects::Objects(Key, std::vector<vkl::ref_ptr<detail::ShaderData>> shaders, vkl::ref_ptr<detail::Program> program, std::string name)
        : mutex_{ "the shader objects" }
        , shaders_{ std::move(shaders) }
        , program_{ std::move(program) }
        , name_{ std::move(name) }
    {
        detail::register_reloadable(this);
    }

    Objects::~Objects() { detail::unregister_reloadable(this); }

    auto Objects::program() const -> vkl::ref_ptr<detail::Program>
    {
        const owl::async::lock lock{ mutex_ };
        return program_;
    }

    /** New shader objects only if a source changed; a failed compile leaves the running ones alone. */
    auto Objects::reload() -> Result<bool>
    {
        const owl::async::lock lock{ mutex_ };
        std::vector<vkl::ref_ptr<detail::ShaderData>> fresh;
        bool                                          changed = false;
        for (const auto& s : shaders_)
        {
            auto next = detail::refresh(s);
            if (!next) return std::unexpected{ std::move(next.error()) };
            changed = changed || next->get() != s.get();
            fresh.push_back(std::move(*next));
        }
        if (!changed) return false;
        auto program = make_program(fresh, program_->state, name_);
        if (!program) return std::unexpected{ std::move(program.error()) };
        shaders_ = std::move(fresh);
        program_ = std::move(*program);   // the old Program lives on in the recordings that kept it
        return true;
    }
}
