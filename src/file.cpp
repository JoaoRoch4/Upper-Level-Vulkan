#include <vkl/file.hpp>
#include <vkl/diagnosis.hpp>   // detail::editor_url
#include <system_error>

namespace vkl::file
{
    auto Folder::resolve() const -> std::filesystem::path
    {
        std::error_code error;   // no throw: a vanished current directory gives an empty path, and the I/O after it fails
        if (path_.empty()) return std::filesystem::current_path(error);
        return std::filesystem::absolute(path_, error);
    }

    auto address::url(std::uint32_t line) const -> std::string
    {
        return detail::editor_url(path_.generic_string(), line, 1);
    }

    auto address::exists() const -> bool
    {
        std::error_code error;
        return std::filesystem::exists(path_, error);
    }
}
