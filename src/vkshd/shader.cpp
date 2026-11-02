#include <vkshd/vkshd.hpp>
#include <vkl/gpu_global.hpp>
#include <spirv_reflect.h>
#include <algorithm>
#include <format>

namespace vkshd
{
    namespace
    {
        /** SPIRV-Reflect's module, destroyed at end of scope. */
        class ReflectModule
        {
        public:
            explicit ReflectModule(std::span<const std::uint32_t> words) noexcept
                : result_{ spvReflectCreateShaderModule(words.size_bytes(), words.data(), &module_) }
            {
            }
            ~ReflectModule()
            {
                if (result_ == SPV_REFLECT_RESULT_SUCCESS) spvReflectDestroyShaderModule(&module_);
            }
            ReflectModule(const ReflectModule&)                    = delete;
            auto operator=(const ReflectModule&) -> ReflectModule& = delete;

            [[nodiscard]] auto ok() const noexcept -> bool { return result_ == SPV_REFLECT_RESULT_SUCCESS; }
            [[nodiscard]] auto get() noexcept -> SpvReflectShaderModule& { return module_; }

        private:
            SpvReflectShaderModule module_{};
            SpvReflectResult       result_;
        };

        /** Vulkan's stage bit -> vkc::Stage (SPIRV-Reflect's bits are Vulkan's values). */
        auto stage_of(vk::ShaderStageFlagBits flag) -> std::optional<Stage>
        {
            for (const vkc::StageInfo& s : vkc::stages)
                if (s.flag == flag) return s.kind;
            return std::nullopt;
        }

        /** The C API's "count, then fill" in one call. */
        template <typename T, typename Enumerate>
        auto enumerate(Enumerate&& fn) -> std::vector<T*>
        {
            std::uint32_t count = 0;
            fn(&count, nullptr);
            std::vector<T*> items(count);
            if (count != 0) fn(&count, items.data());
            return items;
        }
    }

    auto reflect(std::span<const std::uint32_t> words) -> Result<Reflection>
    {
        ReflectModule module{ words };
        if (!module.ok()) return std::unexpected{ Error{ .kind = ErrorKind::InvalidSpirv, .message = "SPIRV-Reflect couldn't parse the module" } };
        SpvReflectShaderModule& m = module.get();

        // SpvReflectShaderStageFlagBits holds VkShaderStageFlagBits values
        const auto flag  = static_cast<vk::ShaderStageFlagBits>(m.shader_stage);
        const auto stage = stage_of(flag);
        if (!stage) return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("unsupported stage {}", vk::to_string(flag)) } };

        Reflection out{ .stage = *stage, .entry = m.entry_point_name != nullptr ? m.entry_point_name : "main", .bindings = {}, .push = {} };
        if (*stage == Stage::compute && m.entry_point_count > 0)
            out.local_size = { m.entry_points[0].local_size.x, m.entry_points[0].local_size.y, m.entry_points[0].local_size.z };

        const auto bindings = enumerate<SpvReflectDescriptorBinding>(
            [&m](std::uint32_t* n, SpvReflectDescriptorBinding** items) { spvReflectEnumerateDescriptorBindings(&m, n, items); });
        for (const SpvReflectDescriptorBinding* b : bindings)
        {
            const char* block = b->type_description != nullptr ? b->type_description->type_name : nullptr;
            out.bindings.push_back(Binding{
                .name    = b->name != nullptr ? b->name : "",
                .block   = block != nullptr ? block : "",
                .set     = b->set,
                .binding = b->binding,
                .count   = std::max<std::uint32_t>(b->count, 1),
                .type    = static_cast<vk::DescriptorType>(b->descriptor_type),   // same values as VkDescriptorType
                .stages  = flag,
            });
        }
        std::ranges::sort(out.bindings, {}, [](const Binding& b) { return std::pair{ b.set, b.binding }; });

        const auto blocks = enumerate<SpvReflectBlockVariable>(
            [&m](std::uint32_t* n, SpvReflectBlockVariable** items) { spvReflectEnumeratePushConstantBlocks(&m, n, items); });
        if (!blocks.empty()) out.push = PushConstants{ blocks.front()->offset, blocks.front()->size, flag };
        return out;
    }

    namespace detail
    {
        ShaderData::ShaderData(vkl::ref_ptr<vkl::GpuContext> ctx_, vkc::spirv::Words words_, Reflection reflection_, vk::UniqueShaderModule module_,
                               std::filesystem::path spv_, std::optional<std::filesystem::path> source_, vkc::BuildDesc build_)
            : ctx{ std::move(ctx_) }
            , words{ std::move(words_) }
            , reflection{ std::move(reflection_) }
            , module{ std::move(module_) }
            , spv{ std::move(spv_) }
            , source{ std::move(source_) }
            , build{ std::move(build_) }
            , loaded_at{}
        {
            std::error_code error;
            loaded_at = std::filesystem::last_write_time(spv, error);
        }

        auto load_shader(Stage expected, const std::filesystem::path& spv, std::optional<std::filesystem::path> source,
                         const vkc::BuildDesc& build) -> Result<vkl::ref_ptr<ShaderData>>
        {
            auto words = vkc::load<>(spv, build);   // read + validated
            if (!words) return std::unexpected{ std::move(words.error()) };
            auto reflection = reflect(*words);
            if (!reflection) return std::unexpected{ std::move(reflection.error()) };
            if (reflection->stage != expected)
                return std::unexpected{ Error{ .kind    = ErrorKind::WrongType,
                                               .message = std::format("a {} shader, asked as {}", vkc::info(reflection->stage).slang_name,
                                                                      vkc::info(expected).slang_name),
                                               .file    = spv } };
            auto module = vkc::load<vk::ShaderModule>(spv, { .validate = false });   // validated just above
            if (!module) return std::unexpected{ std::move(module.error()) };
            return vkl::make_ref<ShaderData>(vkl::global::gpu, std::move(*words), std::move(*reflection), std::move(*module), spv, std::move(source), build);
        }

        auto compile_shader(Stage expected, const std::filesystem::path& source, const vkc::BuildDesc& build)
            -> Result<vkl::ref_ptr<ShaderData>>
        {
            auto built = vkc::build_file(source, build);
            if (!built) return std::unexpected{ std::move(built.error()) };
            return load_shader(expected, built->output, built->source, build);
        }

        auto refresh(const vkl::ref_ptr<ShaderData>& data) -> Result<vkl::ref_ptr<ShaderData>>
        {
            if (!data->source) return data;
            auto built = vkc::build_file(*data->source, data->build);   // only compiles if the source changed
            if (!built) return std::unexpected{ std::move(built.error()) };
            std::error_code error;
            if (std::filesystem::last_write_time(built->output, error) == data->loaded_at) return data;   // same .spv as loaded
            return load_shader(data->reflection.stage, built->output, data->source, data->build);
        }
    }
}
