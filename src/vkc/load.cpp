#include <vkc/vkc.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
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

        const vk::Device device = vkl::global::gpu->device();
        auto [result, module]   = device.createShaderModuleUnique(vk::ShaderModuleCreateInfo{}.setCode(*words));
        if (result != vk::Result::eSuccess)
            return std::unexpected{ Error{ .kind = ErrorKind::Vulkan,
                                           .message = std::format("vkCreateShaderModule: {}", vk::to_string(result)), .file = spv } };
        vkl::debug::name(device, *module, "{}", spv.filename().string());   // RenderDoc shows the file it came from
        return std::move(module);
    }
}
