// vkl_pbr_shaders <shaders/pbr> <src/pbr>: compiles renderer.slang and writes
// what the library carries of it, shaders_gles.cpp and shaders_spirv.cpp.
// python build.py --pbr runs it (slangc on the PATH); both files are
// committed, so nobody else needs Slang. --check only says whether they are
// the ones the sources give.
#include <vkc/vkc.hpp>
#include <vkl/log.hpp>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    constexpr std::string_view head = "// Written by python build.py --pbr from shaders/pbr/*.slang: change those.\n#include <pbr/pbr.hpp>\n";
    constexpr std::array       entries{ "skinVertex", "ownVertex", "skinFragment", "sunVertex", "sunFragment" };

    auto text_of(const fs::path& path) -> std::string
    {
        std::ifstream in{ path };
        return { std::istreambuf_iterator<char>{ in }, {} };
    }

    /** Writes text there, or with 'check' only compares; false if it differs or can't be written. */
    auto put(const fs::path& path, const std::string& text, bool check) -> bool
    {
        if (check && text_of(path) != text)
        {
            vkl::println("{} isn't what shaders/pbr gives: python build.py --pbr", path.string());
            return false;
        }
        return check || static_cast<bool>((std::ofstream{ path, std::ios::trunc } << text).flush());
    }
}

auto main(int argc, char** argv) -> int
{
    const std::span<char*> words{ argv, static_cast<std::size_t>(argc) };
    if (words.size() < 3)
    {
        vkl::println("vkl_pbr_shaders <shaders/pbr> <src/pbr> [--check]");
        return 2;
    }
    const fs::path from{ words[1] }, to{ words[2] };
    const bool     check = words.size() > 3 && std::string_view{ words[3] } == "--check";

    // 3.10: Android's emulator has no more. Built apart: the sources' folder stays clean
    const fs::path out = fs::temp_directory_path() / "vkl_pbr_shaders";
    const auto built = vkc::build_file(from / "renderer.slang", { .output = out, .debug_info = false, .includes = { from }, .gles = true, .gles_version = 310 });
    if (!built)
    {
        vkl::println("{}", built.error().report());
        return 1;
    }

    std::string gles = std::format("{}\nnamespace pbr::detail\n{{\n    auto gles_text(std::string_view entry) -> std::string_view\n    {{\n", head);
    for (const char* entry : entries)
        gles += std::format("        if (entry == \"{0}\") return R\"gles({1})gles\";\n", entry, text_of(vkc::gles_of(built->output, entry)));
    gles += "        return {};\n    }\n}\n";

    const auto words_of = vkc::spirv::read(built->output);
    if (!words_of)
    {
        vkl::println("{}", words_of.error().report());
        return 1;
    }
    std::string spirv = std::format("{}\nnamespace pbr::detail\n{{\n    auto spirv() -> std::span<const std::uint32_t>\n    {{\n        static constexpr std::uint32_t words[] = {{", head);
    for (std::size_t i = 0; i < words_of->size(); ++i) spirv += std::format("{}0x{:x},", i % 12 == 0 ? "\n            " : " ", (*words_of)[i]);
    spirv += "\n        };\n        return words;\n    }\n}\n";

    const bool same = put(to / "shaders_gles.cpp", gles, check);
    return put(to / "shaders_spirv.cpp", spirv, check) && same ? 0 : 1;
}
