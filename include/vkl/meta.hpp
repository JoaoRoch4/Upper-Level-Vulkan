#pragma once
#include <array>
#include <cstddef>
#include <optional>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

/*
 * Compile-time descriptions of vkl's enums and VKL_REFLECT structs, filled by
 * tools/vkl_meta.py from clang's AST (python build.py --meta). The AST knows
 * what reflect-cpp can't see: Doxygen comments, default initializers as
 * written, and every enumerator by name. Everything here is constexpr.
 *
 * Include <vkl/meta_generated.hpp> to get the data; this header has the shapes.
 */
namespace vkl::meta
{
    template <typename E>
    struct Enumerator
    {
        E                value;
        std::string_view name;   ///< As written in the source: "ShaderRead"
        std::string_view doc;    ///< Its ///< comment, or empty
    };

    template <typename E, std::size_t N>
    struct EnumInfo
    {
        std::string_view                 name;
        std::string_view                 doc;
        std::array<Enumerator<E>, N>     values;
    };

    /** One field: its name, a member pointer to reach it, and what the source says about it. */
    template <typename S, typename M>
    struct Field
    {
        std::string_view name;
        M S::*           member;
        std::string_view type;            ///< Spelled as in the source: "vk::DeviceSize"
        std::string_view default_value;   ///< In-class initializer as written, or empty
        std::string_view doc;
    };

    template <typename... Fields>
    struct StructInfo
    {
        std::string_view      name;
        std::string_view      doc;
        std::tuple<Fields...> fields;
    };

    /** Not described unless meta_generated.hpp specializes it (enums of vke, VKL_REFLECT structs). */
    template <typename T>
    inline constexpr auto enum_info = nullptr;
    template <typename T>
    inline constexpr auto struct_info = nullptr;

    template <typename E>
    concept DescribedEnum = std::is_enum_v<E> && !std::is_null_pointer_v<std::remove_cvref_t<decltype(enum_info<E>)>>;
    template <typename S>
    concept DescribedStruct = !std::is_null_pointer_v<std::remove_cvref_t<decltype(struct_info<S>)>>;

    /** "ShaderRead" for vke::Use::ShaderRead; empty for a value outside the enum. */
    template <DescribedEnum E>
    [[nodiscard]] constexpr auto name(E value) noexcept -> std::string_view
    {
        for (const auto& e : enum_info<E>.values)
            if (e.value == value) return e.name;
        return {};
    }

    template <DescribedEnum E>
    [[nodiscard]] constexpr auto doc(E value) noexcept -> std::string_view
    {
        for (const auto& e : enum_info<E>.values)
            if (e.value == value) return e.doc;
        return {};
    }

    /** The inverse: parse a name back (config files, command lines, UI). */
    template <DescribedEnum E>
    [[nodiscard]] constexpr auto from_name(std::string_view text) noexcept -> std::optional<E>
    {
        for (const auto& e : enum_info<E>.values)
            if (e.name == text) return e.value;
        return std::nullopt;
    }

    template <DescribedStruct S>
    [[nodiscard]] constexpr auto field_count() noexcept -> std::size_t
    {
        return std::tuple_size_v<decltype(struct_info<S>.fields)>;
    }

    /** Calls fn(field_info, value) for every field of 'object', in declaration order. */
    template <typename S, typename Fn>
        requires DescribedStruct<std::remove_const_t<S>>   // const objects too: fields are then read-only
    constexpr void for_each_field(S& object, Fn&& fn)
    {
        std::apply([&](const auto&... field) { (fn(field, object.*field.member), ...); }, struct_info<std::remove_const_t<S>>.fields);
    }
}
