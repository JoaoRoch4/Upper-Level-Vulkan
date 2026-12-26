#pragma once
#include "error.hpp"
#include "spirv.hpp"
#include "tool.hpp"
#include <concepts>
#include <vkl/build.hpp>
#include <vkl/file.hpp>
#include <vkl/vk_config.hpp>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

/**
 * vkc: shader files and the compilers that turn them into SPIR-V.
 *
 *   using namespace vkl::file;
 *   auto src = vkc::file<type::glsl>::create("blur", pwd);   // blur.comp.glsl, a working compute shader
 *   auto spv = src->build();                                  // spv/blur.comp.glsl.spv, validated
 *   auto mod = spv->load<vk::ShaderModule>();                 // vk::UniqueShaderModule on vkl::global::gpu
 *   vkc::build(pwd);                                          // every source in the folder, only what changed
 *   vkc::build<type::slang>("shaders");  vkc::build<vkc::tool::dxc>("shaders");
 *   vkc::clean(pwd);  vkc::rebuild(pwd);
 *
 * The stage of GLSL and HLSL sources is in the file name (blur.frag.hlsl):
 * the compilers need it, and a folder can mix stages without a config file.
 *
 * Slang says it in the code: every function marked [shader("vertex")]... of a
 * file goes into one .spv, so tri.slang holds a whole pipeline. A file that
 * others import and that has no shader of its own starts with "module name;":
 * folder builds skip it, and editing it rebuilds the files that import it.
 */
namespace vkc
{
    struct BuildDesc
    {
        std::filesystem::path output{};   ///< Folder for the .spv files; empty: "spv" next to each source
        /**
         * The entry point. HLSL, and Slang with a stage: the function to compile.
         * Slang without one compiles every [shader(...)] function of the file:
         * here it only says which one vkshd::shader takes, when several have its stage.
         */
        std::string entry = "main";
        std::optional<Stage> stage{};     ///< Overrides the stage in the file name; Slang doesn't need one
        std::optional<tool>  with{};      ///< Overrides the default compiler for the type
        bool debug_info = vkl::build::debug;   ///< -g: source lines in RenderDoc and Nsight
        bool validate   = true;                ///< spirv-val every result (ValidatorDesc below)
        spirv::ValidatorDesc target{};         ///< Vulkan version, for the compiler and the validator
        std::vector<std::filesystem::path> includes{};   ///< #include folders
        /**
         * Also write GLSL ES 3.20 for vkg (Android's GLES path), next to the .spv:
         * blur.comp.glsl.gles, and one per entry point for a Slang file with
         * several: tri.slang.vertexMain.gles. See vkc/gles.hpp.
         */
        bool gles = false;
        bool gles_highp = true;   ///< Fragment precision of the GLES output (mediump: faster on Adreno, fp16)
        /** Its #version: 310 for an app that also runs in Android's emulator, whose GLES stops at 3.1. */
        std::uint32_t gles_version = 320;
    };

    /** Where build() puts the GLES text for a .spv: blur.comp.glsl.spv -> blur.comp.glsl.gles. */
    [[nodiscard]] inline auto gles_of(const std::filesystem::path& spv) -> std::filesystem::path
    {
        return std::filesystem::path{ spv }.replace_extension(".gles");
    }

    /** The same for one entry point of a module with several: tri.slang.spv, "vertexMain" -> tri.slang.vertexMain.gles. */
    [[nodiscard]] inline auto gles_of(const std::filesystem::path& spv, std::string_view entry) -> std::filesystem::path
    {
        return std::filesystem::path{ spv }.replace_extension("." + std::string{ entry } + ".gles");
    }

    /** One source after a build. */
    struct Built
    {
        std::filesystem::path source;
        std::filesystem::path output;
        bool                  compiled;   ///< false = up to date, skipped
        std::string           log;        ///< The compiler's output (warnings), when it ran
    };

    struct CreateDesc
    {
        Stage stage     = Stage::compute;   ///< Which starter: compute, vertex or fragment
        bool  overwrite = false;            ///< Replace a file that's already there
    };

    namespace detail
    {
        [[nodiscard]] auto create_file(vkl::file::type kind, std::string_view name, const vkl::file::Folder& where,
                                       const CreateDesc& desc) -> Result<std::filesystem::path>;
        [[nodiscard]] auto open_file(vkl::file::type kind, const std::filesystem::path& path) -> Result<std::filesystem::path>;

        /** Which sources a folder build takes: one type, one tool's, or all. */
        struct Filter
        {
            std::optional<vkl::file::type> kind{};
            std::optional<tool>            with{};
        };
        [[nodiscard]] auto build(const vkl::file::Folder& where, const BuildDesc& desc, Filter filter)
            -> Result<std::vector<Built>>;
        [[nodiscard]] auto clean(const vkl::file::Folder& where, const BuildDesc& desc, Filter filter) -> Result<std::size_t>;

        [[nodiscard]] auto load_words(const std::filesystem::path& spv, const BuildDesc& desc) -> Result<spirv::Words>;
        [[nodiscard]] auto load_module(const std::filesystem::path& spv, const BuildDesc& desc) -> Result<vk::UniqueShaderModule>;
    }

    /** One source file (or a source folder's whole contents), compiled if it changed. */
    [[nodiscard]] auto build_file(const std::filesystem::path& source, const BuildDesc& desc = {}) -> Result<Built>;

    // ───────────── folders: every source in it (not its subfolders) ─────────────

    /** Every source type vkc knows. A path to one file builds just that file. */
    [[nodiscard]] inline auto build(const vkl::file::Folder& where = vkl::file::pwd, const BuildDesc& desc = {})
        -> Result<std::vector<Built>>
    {
        return detail::build(where, desc, {});
    }

    /** Only sources of type T: vkc::build<type::slang>("shaders"). */
    template <vkl::file::type T>
    [[nodiscard]] auto build(const vkl::file::Folder& where = vkl::file::pwd, const BuildDesc& desc = {})
        -> Result<std::vector<Built>>
    {
        static_assert(T != vkl::file::type::spirv, "SPIR-V is already built: validate or load it");
        return detail::build(where, desc, { .kind = T });
    }

    /** Every source this tool accepts, compiled with it: vkc::build<vkc::tool::dxc>("shaders"). */
    template <tool Tool>
    [[nodiscard]] auto build(const vkl::file::Folder& where = vkl::file::pwd, const BuildDesc& desc = {})
        -> Result<std::vector<Built>>
    {
        return detail::build(where, desc, { .with = Tool });
    }

    /** Deletes the .spv files (and their stamps) that a build of 'where' wrote. Returns how many. */
    [[nodiscard]] inline auto clean(const vkl::file::Folder& where = vkl::file::pwd, const BuildDesc& desc = {})
        -> Result<std::size_t>
    {
        return detail::clean(where, desc, {});
    }

    template <vkl::file::type T>
    [[nodiscard]] auto clean(const vkl::file::Folder& where = vkl::file::pwd, const BuildDesc& desc = {}) -> Result<std::size_t>
    {
        return detail::clean(where, desc, { .kind = T });
    }

    /** clean, then build: everything compiled again, nothing trusted from before. */
    [[nodiscard]] inline auto rebuild(const vkl::file::Folder& where = vkl::file::pwd, const BuildDesc& desc = {})
        -> Result<std::vector<Built>>
    {
        if (auto cleaned = detail::clean(where, desc, {}); !cleaned) return std::unexpected{ std::move(cleaned.error()) };
        return detail::build(where, desc, {});
    }

    template <vkl::file::type T>
    [[nodiscard]] auto rebuild(const vkl::file::Folder& where = vkl::file::pwd, const BuildDesc& desc = {})
        -> Result<std::vector<Built>>
    {
        if (auto cleaned = detail::clean(where, desc, { .kind = T }); !cleaned) return std::unexpected{ std::move(cleaned.error()) };
        return detail::build(where, desc, { .kind = T });
    }

    // ───────────── loading ─────────────

    /** What load<T>() gives back: the words, or an owning shader module. */
    template <typename T>
    struct loaded
    {
        static_assert(sizeof(T) == 0, "vkc::load<T>: T is spirv::Words (default), vk::ShaderModule or vk::UniqueShaderModule");
    };
    template <>
    struct loaded<spirv::Words>
    {
        using type = spirv::Words;
    };
    /** A raw vk::ShaderModule would have no owner: it comes back as vk::UniqueShaderModule. */
    template <>
    struct loaded<vk::ShaderModule>
    {
        using type = vk::UniqueShaderModule;
    };
    template <>
    struct loaded<vk::UniqueShaderModule>
    {
        using type = vk::UniqueShaderModule;
    };

    /**
     * Reads a .spv (validated per desc): load<>() for the words,
     * load<vk::ShaderModule>() for a module on vkl::global::gpu.
     */
    template <typename T = spirv::Words>
        requires std::same_as<typename loaded<T>::type, spirv::Words>
    [[nodiscard]] auto load(const std::filesystem::path& spv, const BuildDesc& desc = {}) -> Result<spirv::Words>
    {
        return detail::load_words(spv, desc);
    }
    template <typename T>
        requires std::same_as<typename loaded<T>::type, vk::UniqueShaderModule>
    [[nodiscard]] auto load(const std::filesystem::path& spv, const BuildDesc& desc = {}) -> Result<vk::UniqueShaderModule>
    {
        return detail::load_module(spv, desc);
    }

    // ───────────── one file of a known type ─────────────

    /**
     * A file whose type is part of its C++ type: file<type::glsl> can be
     * built, file<type::spirv> can be validated and loaded; the wrong call
     * doesn't compile.
     */
    template <vkl::file::type T>
    class file
    {
    public:
        static constexpr vkl::file::type kind = T;

        /**
         * A new file with a starter that compiles: a compute shader doubling
         * a uint buffer at set 0, binding 0 (or a vertex/fragment pair, per
         * desc.stage). GLSL and HLSL get the stage in the name: "blur" ->
         * blur.comp.glsl. Slang's vertex and fragment starters are the same
         * file, with both: tri.slang. SPIR-V is assembled by SPIRV-Tools, no compiler needed.
         */
        [[nodiscard]] static auto create(std::string_view name, const vkl::file::Folder& where = vkl::file::pwd,
                                         const CreateDesc& desc = {}) -> Result<file>
        {
            auto path = detail::create_file(T, name, where, desc);
            if (!path) return std::unexpected{ std::move(path.error()) };
            return file{ std::move(*path) };
        }

        /** An existing file; its extension must match T. */
        [[nodiscard]] static auto open(const std::filesystem::path& path) -> Result<file>
        {
            auto checked = detail::open_file(T, path);
            if (!checked) return std::unexpected{ std::move(checked.error()) };
            return file{ std::move(*checked) };
        }

        [[nodiscard]] auto address() const -> vkl::file::address { return vkl::file::address{ path_ }; }

        /** Compiles it (if it changed) to a SPIR-V file. */
        [[nodiscard]] auto build(const BuildDesc& desc = {}) const -> Result<file<vkl::file::type::spirv>>
            requires(T != vkl::file::type::spirv)
        {
            auto built = build_file(path_, desc);
            if (!built) return std::unexpected{ std::move(built.error()) };
            return file<vkl::file::type::spirv>{ std::move(built->output) };
        }

        [[nodiscard]] auto validate(const spirv::ValidatorDesc& target = {}) const -> Result<void>
            requires(T == vkl::file::type::spirv)
        {
            auto words = spirv::read(path_);
            if (!words) return std::unexpected{ std::move(words.error()) };
            return spirv::Validator{ target }.validate(*words, path_);
        }

        [[nodiscard]] auto disassemble() const -> Result<std::string>
            requires(T == vkl::file::type::spirv)
        {
            auto words = spirv::read(path_);
            if (!words) return std::unexpected{ std::move(words.error()) };
            return spirv::disassemble(*words);
        }

        template <typename U = spirv::Words>
        [[nodiscard]] auto load(const BuildDesc& desc = {}) const -> Result<typename loaded<U>::type>
            requires(T == vkl::file::type::spirv)
        {
            return vkc::load<U>(path_, desc);
        }

    private:
        template <vkl::file::type>
        friend class file;   // build() makes a file<spirv>

        explicit file(std::filesystem::path path) : path_{ std::move(path) } {}

        std::filesystem::path path_;
    };
}
