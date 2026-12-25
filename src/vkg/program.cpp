#include "gl.hpp"
#include <algorithm>
#include <charconv>
#include <format>
#include <fstream>
#include <iterator>
#include <ranges>

namespace vkg
{
    using detail::gl;

    namespace
    {
        /** Words of one "// vkg ..." line, after the prefix. */
        auto words_of(std::string_view line) -> std::vector<std::string_view>
        {
            std::vector<std::string_view> out;
            for (const auto word : std::views::split(line, ' '))
                if (!std::string_view{ word.begin(), word.end() }.empty()) out.emplace_back(word.begin(), word.end());
            return out;
        }

        auto number(std::string_view text) -> std::optional<std::uint32_t>
        {
            std::uint32_t value = 0;
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
            return value;
        }

        auto stage_from(std::string_view name) -> std::optional<Stage>
        {
            if (name == "vertex") return Stage::vertex;
            if (name == "fragment") return Stage::fragment;
            if (name == "compute") return Stage::compute;
            return std::nullopt;
        }

        auto kind_from(std::string_view name) -> std::optional<Kind>
        {
            if (name == "storage_buffer") return Kind::storage_buffer;
            if (name == "uniform_buffer") return Kind::uniform_buffer;
            if (name == "texture") return Kind::texture;
            if (name == "external") return Kind::external;
            if (name == "storage_image") return Kind::storage_image;
            return std::nullopt;
        }

        constexpr auto gl_stage(Stage s) noexcept -> GLenum
        {
            switch (s)
            {
                case Stage::vertex:   return GL_VERTEX_SHADER;
                case Stage::fragment: return GL_FRAGMENT_SHADER;
                case Stage::compute:  return GL_COMPUTE_SHADER;
            }
            return GL_NONE;
        }

        constexpr auto stage_name(Stage s) noexcept -> std::string_view
        {
            switch (s)
            {
                case Stage::vertex:   return "vertex";
                case Stage::fragment: return "fragment";
                case Stage::compute:  return "compute";
            }
            return "";
        }
    }

    auto parse(std::string_view text) -> Result<Reflection>
    {
        Reflection out{ .stage = Stage::compute, .bindings = {}, .push = {} };
        bool       has_stage = false;
        bool       has_magic = false;
        const auto bad = [](std::string_view line) {
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("bad vkg header line: \"{}\"", line) } };
        };
        for (const auto raw : std::views::split(text, '\n'))
        {
            const std::string_view line{ raw.begin(), raw.end() };
            if (line.starts_with("#version")) break;   // the header ends where GLSL starts
            if (!line.starts_with("// vkg")) continue;
            const auto w = words_of(line.substr(2));   // "vkg", key, values...
            if (w.size() < 2) continue;
            const std::string_view key = w[1];
            if (key == "1") has_magic = true;
            else if (key == "stage" && w.size() == 3)
            {
                const auto s = stage_from(w[2]);
                if (!s) return bad(line);
                out.stage = *s;
                has_stage = true;
            }
            else if (key == "local_size" && w.size() == 5)
            {
                for (std::size_t i = 0; i < 3; ++i) out.local_size[i] = number(w[2 + i]).value_or(1);
            }
            else if (key == "binding" && w.size() == 6)
            {
                const auto kind = kind_from(w[3]);
                const auto gl   = number(w[4]);
                if (!kind || !gl) return bad(line);
                out.bindings.push_back(Binding{ .name = std::string{ w[2] }, .block = w[5] == "-" ? std::string{} : std::string{ w[5] }, .kind = *kind, .gl = *gl });
            }
            else if (key == "push" && w.size() == 5)
            {
                const auto gl = number(w[3]);
                const auto size = number(w[4]);
                if (!gl || !size) return bad(line);
                out.push = Push{ .block = std::string{ w[2] }, .gl = *gl, .size = *size, .members = {} };
            }
            else if (key == "member" && w.size() == 5 && out.push)
            {
                const auto offset = number(w[3]);
                const auto size   = number(w[4]);
                if (!offset || !size) return bad(line);
                out.push->members.push_back(PushMember{ .name = std::string{ w[2] }, .offset = *offset, .size = *size });
            }
        }
        if (!has_magic || !has_stage)
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "no vkg header: build it with vkc (BuildDesc::gles = true)" } };
        return out;
    }

    namespace detail
    {
        auto read_file(const std::filesystem::path& path) -> Result<std::string>
        {
            std::ifstream in{ path, std::ios::binary };
            if (!in) return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "can't open", .file = path.string() } };
            return std::string{ std::istreambuf_iterator<char>{ in }, {} };
        }

        auto make_shader(Stage expected, std::string text, std::string label) -> Result<std::shared_ptr<const ShaderData>>
        {
            auto reflection = parse(text);
            if (!reflection)
            {
                reflection.error().file = label;
                return std::unexpected{ std::move(reflection.error()) };
            }
            if (reflection->stage != expected)
                return std::unexpected{ Error{ .kind    = ErrorKind::WrongType,
                                               .message = std::format("a {} shader, asked as {}", stage_name(reflection->stage), stage_name(expected)),
                                               .file    = label } };
            // GLSL ES wants #version on the very first line. Mesa and Adreno let the
            // header's comments come before it; ANGLE, the GLES driver of newer
            // Androids and of the emulator, refuses the shader.
            if (const auto start = text.find("\n#version"); !text.starts_with("#version") && start != std::string::npos) text.erase(0, start + 1);
            return std::make_shared<const ShaderData>(ShaderData{ std::move(text), std::move(*reflection), std::move(label) });
        }

        ProgramData::~ProgramData()
        {
            if (!ready()) return;
            if (program != 0) gl().DeleteProgram(program);
            if (vao != 0) gl().DeleteVertexArrays(1, &vao);
            if (push != 0) gl().DeleteBuffers(1, &push);
        }

        namespace
        {
            auto compile(const ShaderData& s) -> Result<GLuint>
            {
                const GLuint shader = gl().CreateShader(gl_stage(s.reflection.stage));
                const char*  source = s.source.c_str();
                gl().ShaderSource(shader, 1, &source, nullptr);
                gl().CompileShader(shader);
                GLint ok = GL_FALSE;
                gl().GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
                if (ok == GL_TRUE) return shader;
                GLint length = 0;
                gl().GetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
                std::string log(static_cast<std::size_t>(std::max(length, 1)), '\0');
                gl().GetShaderInfoLog(shader, length, nullptr, log.data());
                gl().DeleteShader(shader);
                return std::unexpected{ Error{ .kind = ErrorKind::Compile, .message = "the GLES driver rejected the shader (its lines count from #version)", .file = s.label, .output = log.c_str() } };
            }

            /**
             * Push constants arrive as a std140 UBO; their bytes are copied as laid
             * out in SPIR-V. Same offsets in both, or the shader would read garbage:
             * checked here, once, against what the driver reports.
             */
            auto check_push(GLuint program, const Push& push) -> Result<void>
            {
                for (const PushMember& m : push.members)
                {
                    const std::string name    = std::format("{}.{}", push.block, m.name);
                    const char*       names[] = { name.c_str() };
                    GLuint            index   = GL_INVALID_INDEX;
                    gl().GetUniformIndices(program, 1, names, &index);
                    if (index == GL_INVALID_INDEX) continue;   // unused member: the driver dropped it
                    GLint offset = -1;
                    gl().GetActiveUniformsiv(program, 1, &index, GL_UNIFORM_OFFSET, &offset);
                    if (offset != static_cast<GLint>(m.offset))
                        return std::unexpected{ Error{ .kind    = ErrorKind::Link,
                                                       .message = std::format("push constant \"{}\" is at offset {} in SPIR-V but {} in GL's std140: "
                                                                              "reorder the block (vec4s first) or pad it", m.name, m.offset, offset) } };
                }
                return {};
            }
        }

        auto link(std::span<const std::shared_ptr<const ShaderData>> stages, const DrawState& state, std::string name)
            -> Result<std::unique_ptr<ProgramData>>
        {
            if (!ready()) return std::unexpected{ Error{ .kind = ErrorKind::Missing, .message = "vkg::init() first, with the GL context current" } };
            auto data   = std::make_unique<ProgramData>();
            data->name  = std::move(name);
            data->state = state;
            data->compute = stages.front()->reflection.stage == Stage::compute;

            // Bindings of every stage, once each; the same name must mean the same GL binding everywhere
            for (const auto& s : stages)
            {
                for (const Binding& b : s->reflection.bindings)
                {
                    const auto same = std::ranges::find(data->bindings, b.name, &Binding::name);
                    if (same == data->bindings.end()) data->bindings.push_back(b);
                    else if (same->gl != b.gl || same->kind != b.kind)
                        return std::unexpected{ Error{ .kind = ErrorKind::Link, .message = std::format("\"{}\" differs between stages", b.name) } };
                }
                if (s->reflection.push && !data->push_layout) data->push_layout = s->reflection.push;
            }

            std::vector<GLuint> shaders;
            const auto drop = [&shaders] { for (const GLuint s : shaders) gl().DeleteShader(s); };
            for (const auto& s : stages)
            {
                auto compiled = compile(*s);
                if (!compiled)
                {
                    drop();
                    return std::unexpected{ std::move(compiled.error()) };
                }
                shaders.push_back(*compiled);
            }
            data->program = gl().CreateProgram();
            for (const GLuint s : shaders) gl().AttachShader(data->program, s);
            gl().LinkProgram(data->program);
            drop();   // the program keeps what it needs
            GLint ok = GL_FALSE;
            gl().GetProgramiv(data->program, GL_LINK_STATUS, &ok);
            if (ok != GL_TRUE)
            {
                GLint length = 0;
                gl().GetProgramiv(data->program, GL_INFO_LOG_LENGTH, &length);
                std::string log(static_cast<std::size_t>(std::max(length, 1)), '\0');
                gl().GetProgramInfoLog(data->program, length, nullptr, log.data());
                return std::unexpected{ Error{ .kind = ErrorKind::Link, .message = "glLinkProgram failed", .file = data->name, .output = log.c_str() } };
            }

            if (data->push_layout)
            {
                if (auto checked = check_push(data->program, *data->push_layout); !checked) return std::unexpected{ std::move(checked.error()) };
                gl().GenBuffers(1, &data->push);
                gl().BindBuffer(GL_COPY_WRITE_BUFFER, data->push);
                gl().BufferData(GL_COPY_WRITE_BUFFER, data->push_layout->size, nullptr, GL_DYNAMIC_DRAW);
                gl().BindBuffer(GL_COPY_WRITE_BUFFER, 0);
            }
            if (!data->compute) gl().GenVertexArrays(1, &data->vao);   // ES 3.x draws need a VAO bound, even an empty one
            return data;
        }
    }
}
