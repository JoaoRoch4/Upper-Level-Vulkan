#pragma once
#include "error.hpp"
#include <vkl/vk_config.hpp>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/** SPIR-V itself: read, write, validate, (dis)assemble. SPIRV-Tools does the work, inside libvkc. */
namespace vkc::spirv
{
    using Words = std::vector<std::uint32_t>;

    inline constexpr std::uint32_t magic = 0x07230203;   ///< First word of every SPIR-V module

    /** What the module must be valid for. */
    struct ValidatorDesc
    {
        std::uint32_t vulkan = vk::ApiVersion13;   ///< Picks the SPIR-V rules (1.3 -> SPIR-V 1.6)
        bool scalar_block_layout = false;           ///< The device has scalarBlockLayout and the shaders use it
        bool uniform_buffer_standard_layout = false;   ///< ... uniformBufferStandardLayout
    };

    /**
     * spirv-val as a class: build once, validate many. A failure carries the
     * validator's message ("ID '12' has not been defined...") in Error::output.
     */
    class Validator
    {
    public:
        explicit Validator(const ValidatorDesc& desc = {});
        ~Validator();
        Validator(Validator&&) noexcept;
        auto operator=(Validator&&) noexcept -> Validator&;
        Validator(const Validator&)                    = delete;
        auto operator=(const Validator&) -> Validator& = delete;

        /** 'file' only labels the error. */
        [[nodiscard]] auto validate(std::span<const std::uint32_t> words, const std::filesystem::path& file = {}) const
            -> Result<void>;

    private:
        struct Impl;   // spvtools::SpirvTools: SPIRV-Tools' headers stay out of this one
        std::unique_ptr<Impl> impl_;
    };

    /** SPIR-V assembly text (spirv-as syntax) to a module. */
    [[nodiscard]] auto assemble(std::string_view text, std::uint32_t vulkan = vk::ApiVersion13) -> Result<Words>;

    /** A module to readable text, with friendly names (%main instead of %4) where the module has them. */
    [[nodiscard]] auto disassemble(std::span<const std::uint32_t> words) -> Result<std::string>;

    /** Reads a .spv; checks the size (whole words) and the magic number, nothing more. */
    [[nodiscard]] auto read(const std::filesystem::path& file) -> Result<Words>;

    [[nodiscard]] auto write(const std::filesystem::path& file, std::span<const std::uint32_t> words) -> Result<void>;
}
