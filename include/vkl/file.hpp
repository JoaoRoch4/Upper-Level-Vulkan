#pragma once
#include "annotations.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

/**
 * Files vkl knows by kind: shader sources and SPIR-V. vkc (vkc/vkc.hpp) builds
 * on these; they live in vkl because they're plain data, with no compiler.
 */
namespace vkl::file
{
    /** What a file holds. vkc::file<type::glsl> and friends take one of these as template argument. */
    enum class type : std::uint8_t
    {
        spirv,    ///< SPIR-V binary (.spv): what Vulkan loads
        glsl,     ///< GLSL (.glsl, stage in the name: blur.comp.glsl)
        hlsl,     ///< HLSL (.hlsl, stage in the name: blur.frag.hlsl)
        slang,    ///< Slang (.slang, stages in [shader("...")] attributes)
        opencl,   ///< OpenCL C (.cl), compiled for Vulkan compute by clspv
    };

    struct TypeInfo
    {
        type             kind;
        std::string_view name;        ///< "GLSL"
        std::string_view extension;   ///< ".glsl"
        bool             binary;      ///< Read as bytes, not text
    };

    inline constexpr std::array<TypeInfo, 5> types{ {
        { type::spirv, "SPIR-V", ".spv", true },
        { type::glsl, "GLSL", ".glsl", false },
        { type::hlsl, "HLSL", ".hlsl", false },
        { type::slang, "Slang", ".slang", false },
        { type::opencl, "OpenCL C", ".cl", false },
    } };

    [[nodiscard]] constexpr auto info(type kind) noexcept -> const TypeInfo&
    {
        return types[std::to_underlying(kind)];   // the table is in enum order: checked below
    }

    /** The type a file name's last extension says, if vkl knows it. */
    [[nodiscard]] constexpr auto from_extension(std::string_view extension) noexcept -> std::optional<type>
    {
        for (const TypeInfo& t : types)
            if (t.extension == extension) return t.kind;
        return std::nullopt;
    }

    static_assert(info(type::opencl).extension == ".cl" && info(type::spirv).binary, "types[] is in enum order");
    static_assert(from_extension(".slang") == type::slang && !from_extension(".txt"));

    /**
     * "The current directory", resolved when used, not when written: a
     * default argument holding std::filesystem::current_path() would freeze
     * the folder of the first call.
     */
    struct Pwd
    {
    };
    inline constexpr Pwd pwd{};

    /** A folder given as a path or as pwd. */
    class Folder
    {
    public:
        Folder(Pwd /*here*/) noexcept : path_{} {}                       // NOLINT: implicit on purpose: f(name, pwd)
        Folder(std::filesystem::path path) noexcept : path_{ std::move(path) } {}   // NOLINT: f(name, "shaders")
        Folder(const char* path) : path_{ path } {}                      // NOLINT: string literals

        /** The absolute folder (pwd -> the current directory now). */
        [[nodiscard]] auto resolve() const -> std::filesystem::path;

    private:
        std::filesystem::path path_;   ///< Empty = pwd
    };

    /** Where a file is: absolute path, as text and as a clickable link. */
    class address
    {
    public:
        explicit address(std::filesystem::path path) : path_{ std::move(path) } {}

        [[nodiscard]] auto path() const noexcept OWL_LIFETIMEBOUND -> const std::filesystem::path& { return path_; }
        [[nodiscard]] auto str() const -> std::string { return path_.string(); }
        /** The editor link the error reports use ($VKL_EDITOR_URL, VS Code by default). */
        [[nodiscard]] auto url(std::uint32_t line = 1) const -> std::string;
        [[nodiscard]] auto exists() const -> bool;

    private:
        std::filesystem::path path_;
    };
}
