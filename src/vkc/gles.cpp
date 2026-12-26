#include <vkc/gles.hpp>
#include <spirv_glsl.hpp>
#include <algorithm>
#include <format>
#include <regex>
#include <set>
#include <vector>

namespace vkc::gles
{
    namespace
    {
        /** Names marked "// vkg:external <name>" in the original source. */
        auto external_names(std::string_view source) -> std::set<std::string>
        {
            static const std::regex marker{ R"(//\s*vkg:external\s+(\w+))" };
            std::set<std::string> names;
            const std::string     text{ source };
            for (auto it = std::sregex_iterator{ text.begin(), text.end(), marker }; it != std::sregex_iterator{}; ++it)
                names.insert((*it)[1].str());
            return names;
        }

        auto stage_name(spv::ExecutionModel model) -> std::string_view
        {
            switch (model)
            {
                case spv::ExecutionModelVertex:    return "vertex";
                case spv::ExecutionModelFragment:  return "fragment";
                case spv::ExecutionModelGLCompute: return "compute";
                default:                           return "";
            }
        }

        auto cross_error(const spirv_cross::CompilerError& e) -> std::unexpected<Error>
        {
            const std::string_view what = e.what();
            // Slang's and HLSL's SV_VertexID counts from the draw's first vertex: Vulkan's index minus BaseVertex, which ES lacks
            const bool base_vertex = what.contains("BaseVertex");
            return std::unexpected{ Error{ .kind    = ErrorKind::ToolFailed,
                                           .message = base_vertex ? "GLES has no BaseVertex: use SV_VulkanVertexID instead of SV_VertexID"
                                                                  : "SPIRV-Cross couldn't translate the module",
                                           .output  = std::string{ what } } };
        }

        /** The module's entry points by name: SPIRV-Cross lists them in a hash map's order. */
        auto entries(const spirv_cross::Compiler& compiler) -> std::vector<spirv_cross::EntryPoint>
        {
            const auto listed = compiler.get_entry_points_and_stages();
            std::vector<spirv_cross::EntryPoint> all{ listed.begin(), listed.end() };
            std::ranges::sort(all, {}, &spirv_cross::EntryPoint::name);
            return all;
        }

        /** 'entry' as GLSL ES. The names in 'externals' that it declares go into 'found'. */
        auto translate_entry(std::span<const std::uint32_t> words, const spirv_cross::EntryPoint& entry, const Options& options,
                             const std::set<std::string>& externals, std::set<std::string>& found) -> Result<Text>
        {
            spirv_cross::CompilerGLSL glsl{ std::vector<std::uint32_t>{ words.begin(), words.end() } };
            auto opts                                  = glsl.get_common_options();
            opts.version                               = options.version;
            opts.es                                    = true;
            opts.vulkan_semantics                      = false;
            opts.emit_push_constant_as_uniform_buffer  = true;   // GLES has no push constants: a UBO at push_binding
            opts.vertex.fixup_clipspace                = true;   // Vulkan's z is 0..1, GL's -1..1
            opts.vertex.flip_vert_y                    = options.flip_y;
            opts.fragment.default_float_precision      = options.highp ? spirv_cross::CompilerGLSL::Options::Highp
                                                                       : spirv_cross::CompilerGLSL::Options::Mediump;
            opts.fragment.default_int_precision        = spirv_cross::CompilerGLSL::Options::Highp;
            glsl.set_common_options(opts);

            const std::string_view stage = stage_name(entry.execution_model);
            if (stage.empty())
                return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("{}: vkg handles vertex, fragment and compute shaders", entry.name) } };

            // Several entry points: only what this one uses, or it would declare the others' resources too
            const bool several = glsl.get_entry_points_and_stages().size() > 1;
            glsl.set_entry_point(entry.name, entry.execution_model);
            spirv_cross::ShaderResources resources;
            if (several)
            {
                auto active = glsl.get_active_interface_variables();
                resources   = glsl.get_shader_resources(active);
                glsl.set_enabled_interface_variables(std::move(active));
            }
            else
                resources = glsl.get_shader_resources();

            // HLSL and Slang keep textures and samplers apart; GLES only has combined samplers. They take the
            // texture's name and binding, and join the list by hand: the resources above are the module's own
            glsl.build_combined_image_samplers();
            for (const auto& combined : glsl.get_combined_image_samplers())
            {
                glsl.set_name(combined.combined_id, glsl.get_name(combined.image_id));
                glsl.set_decoration(combined.combined_id, spv::DecorationDescriptorSet, glsl.get_decoration(combined.image_id, spv::DecorationDescriptorSet));
                glsl.set_decoration(combined.combined_id, spv::DecorationBinding, glsl.get_decoration(combined.image_id, spv::DecorationBinding));
                const spirv_cross::TypeID type = glsl.get_type_from_variable(combined.combined_id).self;
                resources.sampled_images.push_back({ combined.combined_id, type, type, glsl.get_name(combined.combined_id) });
            }

            std::string header = std::format("// vkg 1\n// vkg stage {}\n", stage);
            if (stage == "compute")
                header += std::format("// vkg local_size {} {} {}\n", glsl.get_execution_mode_argument(spv::ExecutionModeLocalSize, 0),
                                      glsl.get_execution_mode_argument(spv::ExecutionModeLocalSize, 1),
                                      glsl.get_execution_mode_argument(spv::ExecutionModeLocalSize, 2));

            std::set<std::string> mine;   // the externals this entry point declares
            std::optional<Error>  error;
            // (set, binding) -> one flat GL binding, written into the shader and into the header
            const auto flatten = [&](const spirv_cross::Resource& r, std::string_view kind) {
                const std::uint32_t set     = glsl.get_decoration(r.id, spv::DecorationDescriptorSet);
                const std::uint32_t binding = glsl.get_decoration(r.id, spv::DecorationBinding);
                std::string         name    = glsl.get_name(r.id);
                const std::string   block   = glsl.get_name(r.base_type_id);
                if (name.empty()) name = block;   // anonymous GLSL block: bound by its block name
                if (binding >= set_stride && !error)
                    error = Error{ .kind = ErrorKind::WrongType,
                                   .message = std::format("\"{}\": binding {} (vkg maps set * {} + binding; keep bindings under {})", name, binding, set_stride, set_stride) };
                const std::uint32_t gl = set * set_stride + binding;
                glsl.set_decoration(r.id, spv::DecorationBinding, gl);
                glsl.unset_decoration(r.id, spv::DecorationDescriptorSet);
                std::string_view final_kind = kind;
                if (kind == "texture" && externals.contains(name))
                {
                    final_kind = "external";
                    mine.insert(name);
                }
                header += std::format("// vkg binding {} {} {} {}\n", name, final_kind, gl, block.empty() ? "-" : block);
            };

            for (const auto& r : resources.storage_buffers) flatten(r, "storage_buffer");
            for (const auto& r : resources.uniform_buffers) flatten(r, "uniform_buffer");
            for (const auto& r : resources.sampled_images) flatten(r, "texture");
            for (const auto& r : resources.storage_images) flatten(r, "storage_image");
            if (error) return std::unexpected{ std::move(*error) };

            // Push constants: one UBO at push_binding, members with their SPIR-V offsets (vkg checks GL's std140 agrees)
            if (!resources.push_constant_buffers.empty())
            {
                const auto&               r    = resources.push_constant_buffers.front();
                const spirv_cross::SPIRType& type = glsl.get_type(r.base_type_id);
                glsl.set_decoration(r.id, spv::DecorationBinding, push_binding);
                header += std::format("// vkg push {} {} {}\n", glsl.get_name(r.base_type_id), push_binding, glsl.get_declared_struct_size(type));
                for (std::uint32_t i = 0; i < type.member_types.size(); ++i)
                    header += std::format("// vkg member {} {} {}\n", glsl.get_member_name(r.base_type_id, i), glsl.type_struct_member_offset(type, i),
                                          glsl.get_declared_struct_member_size(type, i));
            }

            std::string text = glsl.compile();

            // External samplers: the type, and the extension right after #version (it must precede any declaration)
            if (!mine.empty())
            {
                for (const std::string& name : mine)
                {
                    const std::regex declaration{ std::format(R"((uniform\s+(?:highp\s+|mediump\s+|lowp\s+)?)sampler2D(\s+{}\s*;))", name) };
                    text = std::regex_replace(text, declaration, "$1samplerExternalOES$2");
                }
                const std::size_t version_end = text.find('\n') + 1;
                text.insert(version_end, "#extension GL_OES_EGL_image_external_essl3 : require\n");
            }
            found.merge(mine);
            return Text{ .entry = entry.name, .text = header + text };
        }
    }

    auto entry_points(std::span<const std::uint32_t> words) -> Result<std::vector<std::string>>
    {
        try   // SPIRV-Cross reports by exception (CompilerError)
        {
            const spirv_cross::Compiler compiler{ std::vector<std::uint32_t>{ words.begin(), words.end() } };
            std::vector<std::string>    names;
            for (const spirv_cross::EntryPoint& entry : entries(compiler)) names.push_back(entry.name);
            return names;
        }
        catch (const spirv_cross::CompilerError& e)
        {
            return cross_error(e);
        }
    }

    auto translate(std::span<const std::uint32_t> words, std::string_view source, const Options& options) -> Result<std::vector<Text>>
    {
        try
        {
            const std::set<std::string> externals = external_names(source);
            std::set<std::string>       found;
            std::vector<Text>           texts;
            const spirv_cross::Compiler compiler{ std::vector<std::uint32_t>{ words.begin(), words.end() } };
            for (const spirv_cross::EntryPoint& entry : entries(compiler))
            {
                auto text = translate_entry(words, entry, options, externals, found);
                if (!text) return std::unexpected{ std::move(text.error()) };
                texts.push_back(std::move(*text));
            }
            for (const std::string& name : externals)
                if (!found.contains(name))
                    return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("// vkg:external {}: no sampler2D called \"{}\" in the shader", name, name) } };
            return texts;
        }
        catch (const spirv_cross::CompilerError& e)
        {
            return cross_error(e);
        }
    }
}

