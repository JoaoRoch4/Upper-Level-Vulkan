#include <vkc/tool.hpp>
#include <vkl/os_process.hpp>
#include <cstdlib>
#include <format>
#include <string>

namespace vkc
{
    auto find(tool t) -> Result<std::filesystem::path>
    {
        const ToolInfo& about = info(t);
        const std::string env_name{ about.env };
        if (const char* forced = std::getenv(env_name.c_str()); forced != nullptr && *forced != '\0')   // NOLINT: read only
        {
            // The variable wins, and a wrong one is an error: falling back to PATH would hide the typo
            if (auto path = vkl::os::find_program(forced); !path.empty()) return path;
            return std::unexpected{ Error{ .kind = ErrorKind::ToolMissing,
                                           .message = std::format("${} = {} is not an executable", about.env, forced) } };
        }
        for (const std::string_view name : about.executables)
            if (!name.empty())
                if (auto path = vkl::os::find_program(name); !path.empty()) return path;
        return std::unexpected{ Error{ .kind = ErrorKind::ToolMissing,
                                       .message = std::format("{} not found in PATH (or ${})", about.name, about.env),
                                       .output = std::format("install: {}", about.install) } };
    }

    auto Error::report() const -> std::string
    {
        std::string out = std::format("vkc: {}: {}\n", to_string(kind), message);
        if (!file.empty()) out += std::format("  file     {}\n", file.string());
        if (!command.empty()) out += std::format("  command  {}\n", command);
        if (!output.empty())
        {
            out += "  output\n";
            std::string_view rest = output;   // indented line by line, so it reads as one block
            while (!rest.empty())
            {
                const std::size_t end = rest.find('\n');
                out += std::format("    {}\n", rest.substr(0, end));
                rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
            }
        }
        return out;
    }
}
