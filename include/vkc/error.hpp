#pragma once
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace vkc
{
    enum class ErrorKind : std::uint8_t
    {
        ToolMissing,    ///< The compiler isn't installed (or not in PATH / $VKC_<TOOL>)
        ToolFailed,     ///< The compiler ran and rejected the source: its output says why
        InvalidSpirv,   ///< SPIRV-Tools' validator rejected the module
        Io,             ///< A file couldn't be read, written or created
        Exists,         ///< create() would overwrite a file (CreateDesc::overwrite)
        WrongType,      ///< The file isn't what was asked (extension, missing stage in the name...)
        Vulkan,         ///< The device refused the module
    };

    [[nodiscard]] constexpr auto to_string(ErrorKind kind) noexcept -> std::string_view
    {
        switch (kind)
        {
            case ErrorKind::ToolMissing:  return "tool missing";
            case ErrorKind::ToolFailed:   return "tool failed";
            case ErrorKind::InvalidSpirv: return "invalid SPIR-V";
            case ErrorKind::Io:           return "file error";
            case ErrorKind::Exists:       return "file exists";
            case ErrorKind::WrongType:    return "wrong file type";
            case ErrorKind::Vulkan:       return "Vulkan error";
        }
        std::unreachable();
    }

    /** What went wrong, with everything needed to reproduce it by hand. */
    struct Error
    {
        ErrorKind             kind;
        std::string           message;   ///< One line: what happened
        std::filesystem::path file{};    ///< The source or module involved
        std::string           command{};   ///< The exact command line, copy-pasteable
        std::string           output{};    ///< The tool's or the validator's own words

        /** All of it, one section per field that has something. */
        [[nodiscard]] auto report() const -> std::string;
    };

    template <typename T>
    using Result = std::expected<T, Error>;
}
