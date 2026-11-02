#include <vkc/spirv.hpp>
#include <spirv-tools/libspirv.hpp>
#include <array>
#include <bit>
#include <format>
#include <fstream>
#include <iterator>

namespace vkc::spirv
{
    namespace
    {
        /** Vulkan version -> SPIRV-Tools' environment (which SPIR-V version and which rules). */
        constexpr auto env_for(std::uint32_t vulkan) noexcept -> spv_target_env
        {
            switch (vk::apiVersionMinor(vulkan))
            {
                case 0:  return SPV_ENV_VULKAN_1_0;
                case 1:  return SPV_ENV_VULKAN_1_1;
                case 2:  return SPV_ENV_VULKAN_1_2;
                case 3:  return SPV_ENV_VULKAN_1_3;
                default: return SPV_ENV_VULKAN_1_4;
            }
        }
        static_assert(env_for(vk::ApiVersion13) == SPV_ENV_VULKAN_1_3 && env_for(vk::ApiVersion10) == SPV_ENV_VULKAN_1_0);

        /** SPIRV-Tools reports through a callback: collect every line, "error: <offset>: text". */
        auto collect(spvtools::SpirvTools& tools, std::string& into) -> void
        {
            tools.SetMessageConsumer([&into](spv_message_level_t /*level*/, const char* /*source*/,
                                             const spv_position_t& position, const char* message) {
                into += std::format("word {}: {}\n", position.index, message);
            });
        }
    }

    /**
     * Built in place, never copied: spvtools::ValidatorOptions owns a raw
     * pointer and its implicit copy is shallow. A copied Impl freed the
     * options twice (glibc: "double free detected", found with gdb).
     */
    struct Validator::Impl
    {
        explicit Impl(const ValidatorDesc& desc) : env{ env_for(desc.vulkan) }
        {
            options.SetScalarBlockLayout(desc.scalar_block_layout);
            options.SetUniformBufferStandardLayout(desc.uniform_buffer_standard_layout);
        }
        Impl(const Impl&)                    = delete;
        auto operator=(const Impl&) -> Impl& = delete;

        spv_target_env             env;
        spvtools::ValidatorOptions options;
    };

    Validator::Validator(const ValidatorDesc& desc) : impl_{ std::make_unique<Impl>(desc) } {}

    Validator::~Validator()                                    = default;   // here, where Impl is complete
    Validator::Validator(Validator&&) noexcept                 = default;
    auto Validator::operator=(Validator&&) noexcept -> Validator& = default;

    /**
     * A SpirvTools per call: it holds the message callback, so sharing one
     * between threads would mix their messages. Creating it is cheap next to
     * the compile that came before.
     */
    auto Validator::validate(std::span<const std::uint32_t> words, const std::filesystem::path& file) const -> Result<void>
    {
        spvtools::SpirvTools tools{ impl_->env };
        std::string          messages;
        collect(tools, messages);
        if (tools.Validate(words.data(), words.size(), impl_->options)) return {};
        return std::unexpected{ Error{ .kind = ErrorKind::InvalidSpirv, .message = "spirv-val rejected the module",
                                       .file = file, .output = std::move(messages) } };
    }

    auto assemble(std::string_view text, std::uint32_t vulkan) -> Result<Words>
    {
        spvtools::SpirvTools tools{ env_for(vulkan) };
        std::string          messages;
        collect(tools, messages);
        Words words;
        if (tools.Assemble(text.data(), text.size(), &words)) return words;
        return std::unexpected{ Error{ .kind = ErrorKind::InvalidSpirv, .message = "spirv-as rejected the text",
                                       .output = std::move(messages) } };
    }

    auto disassemble(std::span<const std::uint32_t> words) -> Result<std::string>
    {
        spvtools::SpirvTools tools{ SPV_ENV_UNIVERSAL_1_6 };   // any version: disassembly has no rules to apply
        std::string          messages;
        collect(tools, messages);
        std::string text;
        constexpr std::uint32_t options = SPV_BINARY_TO_TEXT_OPTION_FRIENDLY_NAMES | SPV_BINARY_TO_TEXT_OPTION_INDENT;
        if (tools.Disassemble(words.data(), words.size(), &text, options)) return text;
        return std::unexpected{ Error{ .kind = ErrorKind::InvalidSpirv, .message = "spirv-dis couldn't read the module",
                                       .output = std::move(messages) } };
    }

    auto read(const std::filesystem::path& file) -> Result<Words>
    {
        std::ifstream in{ file, std::ios::binary };
        if (!in) return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "can't open", .file = file } };
        const std::string bytes{ std::istreambuf_iterator<char>{ in }, {} };
        if (bytes.size() < 20 || bytes.size() % 4 != 0)   // a header is 5 words; a module is whole words
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType,
                                           .message = std::format("{} bytes is not a SPIR-V module", bytes.size()), .file = file } };

        Words words(bytes.size() / 4);
        for (std::size_t i = 0; i < words.size(); ++i)   // memcpy-free: build each word from its 4 bytes
        {
            std::array<unsigned char, 4> b{};
            for (std::size_t k = 0; k < 4; ++k) b[k] = static_cast<unsigned char>(bytes[i * 4 + k]);
            words[i] = std::bit_cast<std::uint32_t>(b);   // native order: SPIR-V files are written in the host's order
        }
        if (words.front() != magic)
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType,
                                           .message = std::format("first word 0x{:08x} is not the SPIR-V magic 0x{:08x}", words.front(), magic),
                                           .file = file } };
        return words;
    }

    auto write(const std::filesystem::path& file, std::span<const std::uint32_t> words) -> Result<void>
    {
        std::ofstream out{ file, std::ios::binary | std::ios::trunc };
        for (const std::uint32_t word : words)
        {
            const auto b = std::bit_cast<std::array<char, 4>>(word);
            out.write(b.data(), b.size());
        }
        if (!out.flush()) return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "can't write", .file = file } };
        return {};
    }
}
