#include <vkc/vkc.hpp>
#include <vkc/gles.hpp>
#include <vkl/os_process.hpp>
#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <regex>
#include <system_error>

namespace vkc
{
    namespace
    {
        using vkl::file::type;

        /** "vulkan1.3" for glslang and dxc. Capped at 1.3: older releases of both reject 1.4. */
        auto vulkan_env(std::uint32_t api) -> std::string
        {
            return std::format("vulkan1.{}", std::min<std::uint32_t>(vk::apiVersionMinor(api), 3));
        }

        /** slangc -profile: the SPIR-V version that Vulkan version guarantees. */
        constexpr auto slang_profile(std::uint32_t api) noexcept -> std::string_view
        {
            switch (vk::apiVersionMinor(api))
            {
                case 0:  return "spirv_1_0";
                case 1:  return "spirv_1_3";
                case 2:  return "spirv_1_5";
                default: return "spirv_1_6";
            }
        }
        static_assert(slang_profile(vk::ApiVersion13) == "spirv_1_6");

        /** The stage: BuildDesc first, else the name (blur.comp.glsl -> "comp"). */
        auto stage_of(const std::filesystem::path& source, const BuildDesc& desc) -> std::optional<Stage>
        {
            if (desc.stage) return desc.stage;
            const std::string inner = source.stem().extension().string();   // ".comp"
            return inner.size() > 1 ? stage_from_name(std::string_view{ inner }.substr(1)) : std::nullopt;
        }

        /**
         * Output keeps the whole source name: blur.comp.glsl -> blur.comp.glsl.spv.
         * Two sources differing only by language (blur.comp.glsl, blur.comp.hlsl)
         * never write the same .spv. One function of a Slang file, asked by name
         * and stage, has a .spv of its own: tri.slang.vertexMain.spv.
         */
        auto output_of(const std::filesystem::path& source, const BuildDesc& desc) -> std::filesystem::path
        {
            std::error_code             error;
            const std::filesystem::path folder = desc.output.empty() ? source.parent_path() / "spv"
                                                                     : std::filesystem::absolute(desc.output, error);
            const bool one_of_many = desc.stage && desc.entry != "main" && source.extension() == vkl::file::info(type::slang).extension;
            return folder / (source.filename().string() + (one_of_many ? "." + desc.entry : "") + ".spv");
        }

        /** The stamp next to the .spv: the command that made it. A different command = out of date. */
        auto stamp_of(const std::filesystem::path& output) -> std::filesystem::path
        {
            return std::filesystem::path{ output } += ".cmd";
        }

        /** What a Slang source read to make the .spv, itself and its imports: slangc writes it, make's syntax. */
        auto depfile_of(const std::filesystem::path& output) -> std::filesystem::path
        {
            return std::filesystem::path{ output } += ".d";
        }

        /** The compiler for this source: the one asked for, else the type's default (HLSL: dxc, else glslang). */
        auto pick(type kind, const BuildDesc& desc, const std::filesystem::path& source) -> Result<std::pair<tool, std::filesystem::path>>
        {
            if (desc.with)
            {
                if (!accepts(*desc.with, kind))
                    return std::unexpected{ Error{ .kind = ErrorKind::WrongType,
                                                   .message = std::format("{} doesn't compile {}", info(*desc.with).name, vkl::file::info(kind).name),
                                                   .file = source } };
                auto path = find(*desc.with);
                if (!path) return std::unexpected{ std::move(path.error()) };
                return std::pair{ *desc.with, std::move(*path) };
            }
            const std::optional<tool> first = default_tool(kind);
            if (!first)
                return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "already SPIR-V: nothing to compile", .file = source } };
            auto path = find(*first);
            if (!path && kind == type::hlsl)   // glslang compiles HLSL too: not everyone has dxc
                if (auto glslang = find(tool::glslang)) return std::pair{ tool::glslang, std::move(*glslang) };
            if (!path) return std::unexpected{ std::move(path.error()) };
            return std::pair{ *first, std::move(*path) };
        }

        /** The exact command line. Every path is absolute: the command works from any folder. */
        auto command(tool with, const std::filesystem::path& exe, type kind, const std::filesystem::path& source,
                     const std::filesystem::path& output, std::optional<Stage> stage, const BuildDesc& desc)
            -> std::vector<std::string>
        {
            std::vector<std::string> argv{ exe.string() };
            const auto add = [&argv](auto... parts) { (argv.emplace_back(parts), ...); };
            switch (with)
            {
                case tool::glslang:
                    add("-V", "--target-env", vulkan_env(desc.target.vulkan), "-S", std::string{ info(*stage).short_name });
                    if (kind == type::hlsl) add("-D", "-e", desc.entry);   // -D: read the source as HLSL
                    if (desc.debug_info) add("-g");
                    for (const auto& dir : desc.includes) add("-I" + dir.string());
                    add("-o", output.string(), source.string());
                    break;
                case tool::dxc:
                    add("-spirv", "-fspv-target-env=" + vulkan_env(desc.target.vulkan),
                        std::string{ "-T" }, std::format("{}_6_0", info(*stage).hlsl), "-E", desc.entry);
                    if (desc.debug_info) add("-Zi");
                    for (const auto& dir : desc.includes) add("-I", dir.string());
                    add("-Fo", output.string(), source.string());
                    break;
                case tool::slangc:
                    add(source.string(), "-target", "spirv", "-profile", std::string{ slang_profile(desc.target.vulkan) },
                        "-fvk-use-entrypoint-name");
                    if (stage) add("-entry", desc.entry, "-stage", std::string{ info(*stage).slang_name });   // else: every [shader] entry
                    if (desc.debug_info) add("-g");
                    for (const auto& dir : desc.includes) add("-I", dir.string());
                    add("-depfile", depfile_of(output).string(), "-o", output.string());
                    break;
                case tool::clspv:
                    add(source.string());
                    for (const auto& dir : desc.includes) add("-I", dir.string());
                    add("-o", output.string());
                    break;
            }
            return argv;
        }

        /** One line, quoted where needed: what Error::command shows and the stamp stores. */
        auto joined(const std::vector<std::string>& argv) -> std::string
        {
            std::string line;
            for (const std::string& arg : argv)
            {
                if (!line.empty()) line += ' ';
                line += arg.find(' ') == std::string::npos ? arg : std::format("\"{}\"", arg);
            }
            return line;
        }

        auto read_text(const std::filesystem::path& path) -> std::string
        {
            std::ifstream in{ path };
            return std::string{ std::istreambuf_iterator<char>{ in }, {} };
        }

        /** The files of a depfile, "out: a.slang b\\ c.slang": a backslash keeps the next character, "$$" is a "$". */
        auto dependencies(std::string_view text) -> std::vector<std::filesystem::path>
        {
            const std::size_t colon = text.find(": ");   // not the one of "C:\"
            if (colon == std::string_view::npos) return {};
            std::vector<std::filesystem::path> files;
            std::string                        name;
            const auto finish = [&files, &name] {
                if (!name.empty()) files.emplace_back(std::exchange(name, {}));
            };
            const std::string_view list = text.substr(colon + 2);
            for (std::size_t i = 0; i < list.size(); ++i)
            {
                const char c    = list[i];
                const char next = i + 1 < list.size() ? list[i + 1] : '\0';
                if (c == ' ' || c == '\n' || c == '\r') finish();
                else if ((c == '\\' && (next == ' ' || next == '#')) || (c == '$' && next == '$')) name += list[++i];
                else name += c;
            }
            finish();
            return files;
        }

        /** Up to date: the .spv exists, is newer than everything it was made from, and was made by this same command. */
        auto up_to_date(const std::filesystem::path& source, const std::filesystem::path& output, tool with, const std::string& line) -> bool
        {
            std::error_code error;
            const auto      made = std::filesystem::last_write_time(output, error);
            if (error || read_text(stamp_of(output)) != line) return false;
            std::vector<std::filesystem::path> from{ source };
            if (with == tool::slangc)
            {
                from = dependencies(read_text(depfile_of(output)));
                if (from.empty()) return false;   // no list, no way to know
            }
            return std::ranges::all_of(from, [made](const std::filesystem::path& file) {
                std::error_code gone;
                const auto      changed = std::filesystem::last_write_time(file, gone);
                return !gone && changed <= made;
            });
        }

        /** The GLES texts that belong to a .spv: one, or one per entry point. */
        auto gles_files(const std::filesystem::path& output) -> std::vector<std::filesystem::path>
        {
            const auto words = spirv::read(output);
            const auto names = words ? gles::entry_points(*words) : Result<std::vector<std::string>>{ std::vector<std::string>{} };
            if (!names || names->size() < 2) return { gles_of(output) };
            std::vector<std::filesystem::path> files;
            for (const std::string& name : *names) files.push_back(gles_of(output, name));
            return files;
        }

        /** Removes a .spv and all that came with it. True if the .spv was there. */
        auto forget(const std::filesystem::path& output) -> bool
        {
            std::error_code error;
            for (const auto& text : gles_files(output)) std::filesystem::remove(text, error);   // first: the .spv names them
            std::filesystem::remove(stamp_of(output), error);
            std::filesystem::remove(depfile_of(output), error);
            return std::filesystem::remove(output, error);
        }

        /** By hand, not by regex: std::regex recurses once per character, and a long license header is one match. */
        auto without_comments(std::string_view text) -> std::string
        {
            std::string code;
            for (std::size_t i = 0; i < text.size();)
            {
                const std::string_view rest = text.substr(i);
                const bool             line = rest.starts_with("//");
                if (!line && !rest.starts_with("/*"))
                {
                    code += text[i++];
                    continue;
                }
                const std::size_t end = line ? rest.find('\n') : rest.find("*/", 2);
                if (end == std::string_view::npos) break;
                i += line ? end : end + 2;   // the '\n' stays: it ends the line for what follows
            }
            return code;
        }

        /**
         * A Slang file made only to be imported: "module math;" (or "implementing
         * math;") and no shader. slangc can't make a .spv of it. A file without
         * that line is always compiled: a shader with a typo must not be skipped.
         */
        auto only_imported(const std::filesystem::path& source) -> bool
        {
            static const std::regex module_line{ R"((?:^|\n)\s*(?:module|implementing)\s+[\w."-]+\s*;)" };
            static const std::regex entry{ R"(\bshader\s*\(|\bnumthreads\b)" };
            const std::string code = without_comments(read_text(source));
            return std::regex_search(code, module_line) && !std::regex_search(code, entry);
        }

        /**
         * Every .spv with a stamp made from 'source': its own and, for Slang, those
         * of functions asked by name (tri.slang.vertexMain.spv).
         */
        auto outputs(const std::filesystem::path& source, const std::filesystem::path& folder) -> std::vector<std::filesystem::path>
        {
            const std::string prefix = source.filename().string() + ".";
            const bool        slang  = source.extension() == vkl::file::info(type::slang).extension;
            std::vector<std::filesystem::path> made;
            std::error_code                    error;
            for (const auto& entry : std::filesystem::directory_iterator{ folder, error })
            {
                const std::string name = entry.path().filename().string();
                if (!name.starts_with(prefix) || !name.ends_with(".spv.cmd")) continue;
                if (slang || name == prefix + "spv.cmd") made.push_back(std::filesystem::path{ entry.path() }.replace_extension());
            }
            return made;
        }

        /** Which sources of a folder this build takes. */
        auto selected(const std::filesystem::path& path, const detail::Filter& filter) -> std::optional<type>
        {
            const std::optional<type> kind = vkl::file::from_extension(path.extension().string());
            if (!kind || *kind == type::spirv) return std::nullopt;
            if (filter.kind && *filter.kind != *kind) return std::nullopt;
            if (filter.with && !accepts(*filter.with, *kind)) return std::nullopt;
            return kind;
        }

        /** The sources a Folder names: the file itself, or the folder's files (sorted: same order every run). */
        auto sources(const vkl::file::Folder& where, const detail::Filter& filter) -> Result<std::vector<std::filesystem::path>>
        {
            const std::filesystem::path root = where.resolve();
            std::error_code             error;
            std::vector<std::filesystem::path> found;
            if (std::filesystem::is_regular_file(root, error))
            {
                if (selected(root, filter)) found.push_back(root);
                return found;
            }
            if (!std::filesystem::is_directory(root, error))
                return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "no such file or folder", .file = root } };
            for (const auto& entry : std::filesystem::directory_iterator{ root, error })
                if (entry.is_regular_file(error) && selected(entry.path(), filter)) found.push_back(entry.path());
            std::ranges::sort(found);
            return found;
        }
    }

    auto build_file(const std::filesystem::path& given, const BuildDesc& desc) -> Result<Built>
    {
        std::error_code             fs_error;
        const std::filesystem::path source = std::filesystem::absolute(given, fs_error);
        const std::optional<type>   kind   = vkl::file::from_extension(source.extension().string());
        if (!kind)
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = "unknown extension (.glsl .hlsl .slang .cl)", .file = source } };
        if (!std::filesystem::is_regular_file(source, fs_error))
            return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "no such file", .file = source } };

        // The stage first: it's about the file, and a missing compiler shouldn't hide a misnamed one
        // (found under wine, where glslang is missing: "tool missing" came before "no stage")
        const std::optional<Stage> stage = stage_of(source, desc);
        if (!stage && (*kind == type::glsl || *kind == type::hlsl))   // dxc only takes HLSL: covered
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType,
                                           .message = "no stage: name it like blur.comp.glsl / blur.frag.hlsl, or set BuildDesc::stage",
                                           .file = source } };

        auto picked = pick(*kind, desc, source);
        if (!picked) return std::unexpected{ std::move(picked.error()) };
        const auto& [with, exe] = *picked;

        const std::filesystem::path    output = output_of(source, desc);
        const std::vector<std::string> argv   = command(with, exe, *kind, source, output, stage, desc);
        // The stamp also records the GLES flags: turning gles on (or mediump) rebuilds
        const std::string line = joined(argv) + (desc.gles ? std::format("\n+gles{}", desc.gles_highp ? "" : " mediump") : "");
        const auto exists = [](const std::filesystem::path& file) {
            std::error_code error;
            return std::filesystem::exists(file, error);
        };
        if (up_to_date(source, output, with, line) && (!desc.gles || std::ranges::all_of(gles_files(output), exists)))
            return Built{ source, output, false, {} };

        forget(output);   // the old one's GLES texts too: this build may have other entry points
        std::filesystem::create_directories(output.parent_path(), fs_error);
        auto ran = vkl::os::run_program(argv);
        if (!ran) return std::unexpected{ Error{ .kind = ErrorKind::ToolMissing, .message = std::move(ran.error()), .file = source, .command = line } };
        if (ran->exit_code != 0 || !std::filesystem::exists(output, fs_error))
        {
            forget(output);
            return std::unexpected{ Error{ .kind    = ErrorKind::ToolFailed,
                                           .message = std::format("{} failed (exit {})", info(with).name, ran->exit_code),
                                           .file = source, .command = line, .output = std::move(ran->output) } };
        }

        if (desc.validate)
        {
            auto words = spirv::read(output);
            Result<void> valid = words ? spirv::Validator{ desc.target }.validate(*words, output) : std::unexpected{ words.error() };
            if (!valid)
            {
                forget(output);
                valid.error().command = line;   // the command that produced the bad module
                return std::unexpected{ std::move(valid.error()) };
            }
        }

        if (desc.gles)
        {
            auto words = spirv::read(output);
            auto texts = words ? gles::translate(*words, read_text(source), { .highp = desc.gles_highp })
                               : Result<std::vector<gles::Text>>{ std::unexpected{ words.error() } };
            if (!texts)
            {
                forget(output);
                texts.error().file = source;
                return std::unexpected{ std::move(texts.error()) };
            }
            for (const gles::Text& one : *texts)
            {
                const std::filesystem::path file = texts->size() == 1 ? gles_of(output) : gles_of(output, one.entry);
                std::ofstream               out{ file, std::ios::trunc };
                if ((out << one.text).flush()) continue;
                forget(output);
                return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "can't write", .file = file } };
            }
        }

        // Stamp last: an interrupted build has a .spv without stamp, which never counts as up to date
        std::ofstream stamp{ stamp_of(output), std::ios::trunc };
        stamp << line;
        return Built{ source, output, true, std::move(ran->output) };
    }

    namespace detail
    {
        auto build(const vkl::file::Folder& where, const BuildDesc& desc, Filter filter) -> Result<std::vector<Built>>
        {
            auto found = sources(where, filter);
            if (!found) return std::unexpected{ std::move(found.error()) };
            BuildDesc with_tool = desc;
            if (filter.with) with_tool.with = filter.with;   // build<tool::dxc>: every file through dxc

            std::vector<Built> built;
            for (const auto& source : *found)
            {
                if (source.extension() == vkl::file::info(type::slang).extension && only_imported(source)) continue;
                auto one = build_file(source, with_tool);
                if (!one) return std::unexpected{ std::move(one.error()) };   // stop at the first error: it's the one to read
                built.push_back(std::move(*one));
            }
            return built;
        }

        /** Only .spv files with a stamp: a hand-written .spv in the same folder is never deleted. */
        auto clean(const vkl::file::Folder& where, const BuildDesc& desc, Filter filter) -> Result<std::size_t>
        {
            auto found = sources(where, filter);
            if (!found) return std::unexpected{ std::move(found.error()) };
            std::size_t     removed = 0;
            std::error_code error;
            for (const auto& source : *found)
            {
                const std::filesystem::path folder = output_of(source, desc).parent_path();
                for (const auto& output : outputs(source, folder)) removed += forget(output) ? 1U : 0U;
                // The default "spv" folder goes too once empty (remove() only deletes empty folders)
                if (desc.output.empty()) std::filesystem::remove(folder, error);
            }
            return removed;
        }
    }
}
