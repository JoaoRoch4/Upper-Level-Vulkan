#include <vkshd/vkshd.hpp>
#include <vkl/debug.hpp>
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
            [[nodiscard]] auto get() noexcept OWL_LIFETIMEBOUND -> SpvReflectShaderModule& { return module_; }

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

        /** SpvReflectShaderStageFlagBits holds VkShaderStageFlagBits values. */
        auto flag_of(const SpvReflectEntryPoint& point) -> vk::ShaderStageFlagBits { return static_cast<vk::ShaderStageFlagBits>(point.shader_stage); }

        /** "vertexMain (vertex), fragmentMain (fragment)": what an error offers. */
        auto listed(std::span<const SpvReflectEntryPoint> points) -> std::string
        {
            std::string text;
            for (const SpvReflectEntryPoint& p : points)
            {
                const auto stage = stage_of(flag_of(p));
                text += std::format("{}{} ({})", text.empty() ? "" : ", ", p.name, stage ? vkc::info(*stage).slang_name : "unsupported stage");
            }
            return text;
        }

        /** The entry point of that stage (any, when not given) and name. The default name, "main", also takes the only one there is. */
        auto choose(const SpvReflectShaderModule& m, std::optional<Stage> stage, std::string_view entry) -> Result<const SpvReflectEntryPoint*>
        {
            const auto refuse = [](std::string message) { return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::move(message) } }; };
            const std::span<const SpvReflectEntryPoint> all{ m.entry_points, m.entry_point_count };
            const std::string_view                      kind = stage ? vkc::info(*stage).slang_name : "supported";

            std::vector<const SpvReflectEntryPoint*> fit;
            for (const SpvReflectEntryPoint& p : all)
                if (const auto s = stage_of(flag_of(p)); s && (!stage || s == stage)) fit.push_back(&p);
            if (fit.empty()) return refuse(std::format("no {} shader in it, only {}", kind, all.empty() ? "nothing" : listed(all)));

            const auto named = std::ranges::find_if(fit, [entry](const SpvReflectEntryPoint* p) { return entry == p->name; });
            if (named != fit.end()) return *named;
            if (entry != "main") return refuse(std::format("no {} shader called \"{}\", only {}", kind, entry, listed(all)));
            if (fit.size() > 1) return refuse(std::format("more than one {} shader: name one in BuildDesc::entry. It has {}", kind, listed(all)));
            return fit.front();
        }
    }

    auto reflect(std::span<const std::uint32_t> words, std::optional<Stage> stage, std::string_view entry) -> Result<Reflection>
    {
        ReflectModule module{ words };
        if (!module.ok()) return std::unexpected{ Error{ .kind = ErrorKind::InvalidSpirv, .message = "SPIRV-Reflect couldn't parse the module" } };
        SpvReflectShaderModule& m = module.get();

        const auto chosen = choose(m, stage, entry);
        if (!chosen) return std::unexpected{ chosen.error() };
        const SpvReflectEntryPoint& point = **chosen;
        const auto                  flag  = flag_of(point);

        Reflection out{ .stage = *stage_of(flag), .entry = point.name, .bindings = {}, .push = {} };   // choose() refused unknown stages
        if (out.stage == Stage::compute) out.local_size = { point.local_size.x, point.local_size.y, point.local_size.z };

        // Several entry points: what the others use isn't this one's to bind
        const bool several = m.entry_point_count > 1;
        const auto bindings = enumerate<SpvReflectDescriptorBinding>(
            [&](std::uint32_t* n, SpvReflectDescriptorBinding** items) {
                if (several) spvReflectEnumerateEntryPointDescriptorBindings(&m, point.name, n, items);
                else spvReflectEnumerateDescriptorBindings(&m, n, items);
            });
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
            [&](std::uint32_t* n, SpvReflectBlockVariable** items) {
                if (several) spvReflectEnumerateEntryPointPushConstantBlocks(&m, point.name, n, items);
                else spvReflectEnumeratePushConstantBlocks(&m, n, items);
            });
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
            auto reflection = reflect(*words, expected, build.entry);
            if (!reflection)
            {
                reflection.error().file = spv;
                return std::unexpected{ std::move(reflection.error()) };
            }
            auto module = vkc::load<vk::ShaderModule>(spv, { .validate = false });   // validated just above
            if (!module) return std::unexpected{ std::move(module.error()) };
            return vkl::make_ref<ShaderData>(vkl::global::gpu, std::move(*words), std::move(*reflection), std::move(*module), spv, std::move(source), build);
        }

        auto load_shader(Stage expected, vkc::spirv::Words words, std::string_view name, const vkc::BuildDesc& build)
            -> Result<vkl::ref_ptr<ShaderData>>
        {
            const std::filesystem::path called{ name };
            const auto refuse = [&](vkc::ErrorKind kind, std::string message)
            {
                return std::unexpected{ Error{ .kind = kind, .message = std::move(message), .file = called } };
            };

            if (!vkl::global::gpu) return refuse(vkc::ErrorKind::Vulkan, "vkl::global::gpu is not initialized");
            if (const auto valid = vkc::spirv::Validator{}.validate(words, called); !valid) return std::unexpected{ valid.error() };
            auto reflection = reflect(words, expected, build.entry);
            if (!reflection)
            {
                reflection.error().file = called;
                return std::unexpected{ std::move(reflection.error()) };
            }
            const vk::Device device = vkl::global::gpu->device();
            auto [result, module]   = device.createShaderModuleUnique(vk::ShaderModuleCreateInfo{}.setCode(words));
            if (vkl::failed(result)) return refuse(vkc::ErrorKind::Vulkan, std::format("vkCreateShaderModule: {}", vk::to_string(result)));
            vkl::debug::name(device, *module, "{}", name);
            return vkl::make_ref<ShaderData>(vkl::global::gpu, std::move(words), std::move(*reflection), std::move(module), called, std::nullopt, build);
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
