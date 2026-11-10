#include <vkc/vkc.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/make.hpp>
#include <format>

namespace vkc::detail
{
    auto load_words(const std::filesystem::path& spv, const BuildDesc& desc) -> Result<spirv::Words>
    {
        auto words = spirv::read(spv);
        if (!words) return words;
        if (desc.validate)
            if (auto valid = spirv::Validator{ desc.target }.validate(*words, spv); !valid) return std::unexpected{ std::move(valid.error()) };
        return words;
    }

    /**
     * Validated first: a driver handed invalid SPIR-V may crash instead of
     * failing, and spirv-val's message says what's wrong where the driver's wouldn't.
     */
    auto load_module(const std::filesystem::path& spv, const BuildDesc& desc) -> Result<vk::UniqueShaderModule>
    {
        auto words = load_words(spv, desc);
        if (!words) return std::unexpected{ std::move(words.error()) };
        if (!vkl::global::gpu)
            return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = "vkl::global::gpu is not initialized", .file = spv } };

        // Named after the file: RenderDoc and validation messages show where it came from
        auto module = vkl::make(vkl::global::gpu->device(), vk::ShaderModuleCreateInfo{}.setCode(*words), "{}",
                                spv.filename().string());
        if (!module)
            return std::unexpected{ Error{ .kind    = ErrorKind::Vulkan,
                                           .message = std::format("{}: {}", vkl::command_of<vk::ShaderModuleCreateInfo>,
                                                                  vk::to_string(module.error())),
                                           .file    = spv } };
        return std::move(*module);
    }
}
