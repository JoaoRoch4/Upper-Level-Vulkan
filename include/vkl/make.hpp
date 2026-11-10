#pragma once
#include "debug.hpp"
#include "diagnosis.hpp"
#include "vk_meta.hpp"
#include "vk_results_generated.hpp"
#include <algorithm>
#include <concepts>
#include <expected>
#include <format>
#include <source_location>
#include <string_view>
#include <type_traits>
#include <utility>

// Create + check + name in one call. The CreateInfo's type picks the Vulkan
// call and its C name, so the string handed to detail::fail can't be the
// wrong one (it used to be typed by hand at ~20 sites):
//
//     VKL_TRY(auto fence, make(device, vk::FenceCreateInfo{}, "frame {} done", i));
//
// The type flows right to left: CreateInfo -> Create<Info> -> made_t -> auto.

namespace vkl
{
    /**
     * Info -> the Vulkan call that creates one handle from it, and that
     * call's C name. No definition: an Info without a line below doesn't
     * compile, which is the point (add one entry, never a call site).
     */
    template <typename Info>
    struct Create;

    // One entry per CreateInfo: the Unique overload, so the handle is RAII from birth
    template <> struct Create<vk::FenceCreateInfo>
    {
        static constexpr std::string_view command = "vkCreateFence";
        static auto call(vk::Device d, const vk::FenceCreateInfo& i) { return d.createFenceUnique(i); }
    };
    template <> struct Create<vk::SemaphoreCreateInfo>
    {
        static constexpr std::string_view command = "vkCreateSemaphore";
        static auto call(vk::Device d, const vk::SemaphoreCreateInfo& i) { return d.createSemaphoreUnique(i); }
    };
    template <> struct Create<vk::CommandPoolCreateInfo>
    {
        static constexpr std::string_view command = "vkCreateCommandPool";
        static auto call(vk::Device d, const vk::CommandPoolCreateInfo& i) { return d.createCommandPoolUnique(i); }
    };
    template <> struct Create<vk::ImageViewCreateInfo>
    {
        static constexpr std::string_view command = "vkCreateImageView";
        static auto call(vk::Device d, const vk::ImageViewCreateInfo& i) { return d.createImageViewUnique(i); }
    };
    template <> struct Create<vk::SamplerCreateInfo>
    {
        static constexpr std::string_view command = "vkCreateSampler";
        static auto call(vk::Device d, const vk::SamplerCreateInfo& i) { return d.createSamplerUnique(i); }
    };
    template <> struct Create<vk::SwapchainCreateInfoKHR>
    {
        static constexpr std::string_view command = "vkCreateSwapchainKHR";
        static auto call(vk::Device d, const vk::SwapchainCreateInfoKHR& i) { return d.createSwapchainKHRUnique(i); }
    };
    template <> struct Create<vk::ShaderModuleCreateInfo>
    {
        static constexpr std::string_view command = "vkCreateShaderModule";
        static auto call(vk::Device d, const vk::ShaderModuleCreateInfo& i) { return d.createShaderModuleUnique(i); }
    };
    template <> struct Create<vk::DescriptorSetLayoutCreateInfo>
    {
        static constexpr std::string_view command = "vkCreateDescriptorSetLayout";
        static auto call(vk::Device d, const vk::DescriptorSetLayoutCreateInfo& i) { return d.createDescriptorSetLayoutUnique(i); }
    };
    template <> struct Create<vk::DescriptorPoolCreateInfo>
    {
        static constexpr std::string_view command = "vkCreateDescriptorPool";
        static auto call(vk::Device d, const vk::DescriptorPoolCreateInfo& i) { return d.createDescriptorPoolUnique(i); }
    };
    template <> struct Create<vk::PipelineLayoutCreateInfo>
    {
        static constexpr std::string_view command = "vkCreatePipelineLayout";
        static auto call(vk::Device d, const vk::PipelineLayoutCreateInfo& i) { return d.createPipelineLayoutUnique(i); }
    };

    /** True when vk.xml lists the command: a misspelled name in a Create<> entry fails the build. */
    [[nodiscard]] consteval auto in_registry(std::string_view command) -> bool
    {
        return std::ranges::any_of(registry::commands, [command](const registry::CommandEntry& e) { return e.name == command; });
    }

    static_assert(in_registry("vkCreateFence"));
    static_assert(!in_registry("vkCreateFance"));

    /** An Info with a Create<> entry whose call hands back a Vulkan-Hpp ResultValue. */
    template <typename Info>
    concept Creatable = requires(vk::Device d, const Info& i) {
        { Create<Info>::command } -> std::convertible_to<std::string_view>;
        Create<Info>::call(d, i).result;
        Create<Info>::call(d, i).value;
    };

    /** What make() returns for an Info, read from the call itself: vk::UniqueFence for FenceCreateInfo. */
    template <Creatable Info>
    using made_t = decltype(Create<Info>::call(vk::Device{}, std::declval<const Info&>()).value);

    /** The C name of the call behind an Info, for error messages of modules with their own error type. */
    template <Creatable Info>
    inline constexpr std::string_view command_of = Create<Info>::command;

    /**
     * A debug name's format string plus the caller's line. make() takes
     * Args&&... last, and a default argument can't come after a pack, so
     * the location rides inside the string's object: the compiler fills it
     * in where the literal is written, which is the caller's line.
     */
    template <typename... Args>
    struct ObjectName
    {
        std::format_string<Args...> fmt;     ///< Checked at compile time against the arguments
        std::source_location        where;   ///< Line of the make() call, for detail::fail

        template <typename S>
            requires std::convertible_to<const S&, std::string_view>
        consteval ObjectName(const S& s, std::source_location w = std::source_location::current())   // implicit: built from a literal
            : fmt(s)
            , where(w)
        {}
    };

    /**
     * Creates one handle, records a failure at the caller's line (so
     * diagnose() and the crash report point at the call site, not here),
     * and names the object for validation messages and RenderDoc.
     * The name is only formatted in debug builds (debug::name).
     */
    template <Creatable Info, typename... Args>
    [[nodiscard]] auto make(vk::Device device, const Info& info,
                            std::type_identity_t<ObjectName<Args...>> name,   // type_identity: Args come from args, not from the literal
                            Args&&... args) -> std::expected<made_t<Info>, vk::Result>
    {
        static_assert(in_registry(Create<Info>::command), "Create<Info>::command is not a command in vk.xml");

        auto [result, handle] = Create<Info>::call(device, info);
        if (failed(result)) return detail::fail(result, Create<Info>::command, name.where);
        debug::name(device, *handle, name.fmt, std::forward<Args>(args)...);
        return std::move(handle);   // structured bindings are never implicitly moved
    }
}
