// What the AST-generated descriptions (vkl/meta_generated.hpp) give a program.
// Most checks are static_asserts: if the headers change and the generated file
// is stale or wrong, this doesn't compile. The run prints two tables built
// with no hand-written field list.
#include <vkl/meta_generated.hpp>
#include <vkl/log.hpp>
#include <algorithm>
#include <chrono>
#include <format>
#include <string>

namespace meta = vkl::meta;

// ── enums: names, docs and parsing, all at compile time ──
static_assert(meta::name(vke::Use::ShaderRead) == "ShaderRead");
static_assert(meta::doc(vke::Use::ShaderRead) == "Sampled by fragment shaders (also by ImGui)");
static_assert(meta::from_name<vke::Memory>("Upload") == vke::Memory::Upload);
static_assert(!meta::from_name<vke::Memory>("upload").has_value(), "names are exact");
static_assert(meta::enum_info<vke::PresentMode>.values.size() == 3);

// Every enumerator has a hand-written message: a new error code without one fails here
static_assert(std::ranges::all_of(meta::enum_info<vke::JobError>.values,
                                  [](const auto& e) { return !vke::to_string(e.value).empty(); }));
static_assert(std::ranges::all_of(meta::enum_info<vke::GpuThreadState>.values,
                                  [](const auto& e) { return !vke::to_string(e.value).empty(); }));

// ── structs: fields with their defaults and docs as written ──
static_assert(meta::field_count<vkl::BufferDesc>() == 4);
static_assert(std::get<2>(meta::struct_info<vkl::BufferDesc>.fields).name == "memory");
static_assert(std::get<2>(meta::struct_info<vkl::BufferDesc>.fields).default_value == "{ vke::Memory::GpuOnly }");
static_assert(std::get<1>(meta::struct_info<vkl::GpuThreadDesc>.fields).default_value == "2");

namespace
{
    /** Any described field value as text: enums by name, the rest through std::format. */
    template <typename T>
    concept VulkanNamed = !meta::DescribedEnum<T> && requires(const T& value) { vk::to_string(value); };   // enums and flags
    template <typename T>
    concept Named = meta::DescribedEnum<T> || VulkanNamed<T>;

    auto text(const meta::DescribedEnum auto& value) -> std::string { return std::string{ meta::name(value) }; }
    auto text(const VulkanNamed auto& value) -> std::string { return vk::to_string(value); }
    template <typename T>
        requires(!Named<T> && std::formattable<T, char>)
    auto text(const T& value) -> std::string { return std::format("{}", value); }
    template <typename T>
        requires(!Named<T> && !std::formattable<T, char>)
    auto text(const T&) -> std::string { return "(no text form)"; }
}

auto main() -> int
{
    // 1. API reference for a Desc, straight from the AST
    vkl::println("{}: {}", meta::struct_info<vkl::BufferDesc>.name, meta::struct_info<vkl::BufferDesc>.doc);
    vkl::BufferDesc desc{ .size = 4096, .memory = vke::Memory::Readback, .name = "example" };
    meta::for_each_field(desc, [](const auto& field, const auto& value) {
        vkl::println("  {:7} {:22} = {:10} (default {:24}) {}", field.name, field.type, text(value),
                     field.default_value.empty() ? "-" : field.default_value, field.doc);
    });

    // 2. A live-looking info struct, printed generically
    const vkl::GpuThreadInfo info{ .name = "decoder", .tid = 4242, .state = vke::GpuThreadState::Busy,
                                   .submitted = 10, .completed = 9, .failed = 0, .hangs = 0, .queued = 1,
                                   .in_flight = 1, .last_gpu = std::chrono::microseconds{ 350 },
                                   .max_gpu = std::chrono::microseconds{ 1200 }, .has_body = true };
    vkl::println("\n{}", meta::struct_info<vkl::GpuThreadInfo>.name);
    meta::for_each_field(info, [](const auto& field, const auto& value) {
        vkl::println("  {:10} {:>8}   {}", field.name, text(value), field.doc);
    });

    // 3. Parsing an enum from text (a config file, a command line)
    const auto mode = meta::from_name<vke::PresentMode>("Mailbox");
    vkl::println("\nfrom_name(\"Mailbox\") -> {} : {}", meta::name(*mode), meta::doc(*mode));
    return 0;
}
