#pragma once
#include <pbr/pace.hpp>
#include <owl/attributes.h>
#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

/**
 * pbr: a mesh in physically based light, on Vulkan, OpenGL or OpenGL ES (the
 * user, 2026-12-26: "Faz mais classes no VKL para cuidar do PBR", "faz uma
 * abstração tanto para Vulkan quanto para OpenGL e OpenGLS").
 *
 * What is drawn, and in which order, is written here once, over the few things
 * each API does its own way: a Backend<Api>. The API is the classes' template
 * argument, as in owl::async::thread<T>, and nothing else changes:
 *
 *   #include <pbr/gl.hpp>                          // or <pbr/vulkan.hpp>
 *   constexpr auto api = pbr::Api::opengles;       // or opengl, or vulkan
 *
 *   auto mesh     = pbr::Mesh<api>::create(device, { vertices, indices });
 *   auto material = pbr::Material<api>::create(device, { { color }, { normal }, { arm } });
 *   auto shadow   = pbr::ShadowMap<api>::create(device);
 *   auto canvas   = pbr::Canvas<api>::create(device, width, height);
 *   auto renderer = pbr::Renderer<api>::create(device);
 *
 *   pbr::Frame<api> frame{ ... };                  // each frame
 *   renderer->light(device, frame, scene);         // the camera, the lamp, the place
 *   renderer->cast(frame, *mesh, *shadow);
 *   renderer->draw(frame, *mesh, *material, *shadow, place, *canvas);
 *   ... canvas->picture() is the picture, for the app to put where it wants.
 *
 * The shaders are one Slang text (shaders/pbr/renderer.slang), compiled into
 * the library; the light's sums are a module of their own (pbr.slang) for an
 * app's other shaders to import.
 *
 * vkl::pbr-gl needs vkg alone, so it runs on the phone; vkl::pbr-vulkan needs
 * vkpipe. Like vkg and vkl, everything here is of one thread: the one that
 * draws.
 */
namespace pbr
{
    enum class Api : std::uint8_t
    {
        vulkan,
        opengl,     ///< 4.5 or newer: it takes OpenGL ES 3.1's shaders as they are
        opengles,   ///< 3.1 or newer
    };

    struct Error
    {
        std::string message;
    };
    template <typename T>
    using Result = std::expected<T, Error>;

    using Vec3 = std::array<float, 3>;
    using Vec4 = std::array<float, 4>;
    using Mat4 = std::array<float, 16>;   ///< A column after another, as OpenGL and Qt keep them

    // ───────────── what is drawn: numbers of the app's, of no API ─────────────

    /** Three tenths of 32 bits and a sign: GL_INT_2_10_10_10_REV, VK_FORMAT_A2B10G10R10_SNORM_PACK32. */
    [[nodiscard]] constexpr auto packed(const Vec3& way, int side = 0) noexcept -> std::uint32_t
    {
        const auto tenth = [](float x) {
            const float scaled = (x < -1.0F ? -1.0F : x > 1.0F ? 1.0F : x) * 511.0F;
            return static_cast<std::uint32_t>(static_cast<std::int32_t>(scaled + (scaled < 0.0F ? -0.5F : 0.5F))) & 1023U;
        };
        return tenth(way[0]) | tenth(way[1]) << 10U | tenth(way[2]) << 20U | (static_cast<std::uint32_t>(side) & 3U) << 30U;
    }
    static_assert(packed({ 1.0F, 0.0F, 0.0F }) == 511U);
    static_assert(packed({ 0.0F, -1.0F, 0.0F }) == 513U << 10U);   // -511 in ten bits
    static_assert(packed({ 0.0F, 0.0F, 0.0F }, -1) == 3U << 30U);

    /** A mesh's corner, as the GPU reads it. */
    struct Vertex
    {
        std::array<std::int16_t, 4>  at;        ///< Where, in Scene::reach's units; the fourth, how opaque. All of 32767
        std::uint32_t                normal;    ///< packed()
        std::uint32_t                tangent;   ///< packed(), its side the bitangent's: cross(normal, tangent) times it
        std::array<std::uint16_t, 2> uv;        ///< Of 65535, the pictures' top at 0

        friend auto operator==(const Vertex&, const Vertex&) -> bool = default;
    };
    static_assert(sizeof(Vertex) == 20);

    struct MeshData
    {
        std::span<const Vertex>        vertices;
        std::span<const std::uint32_t> indices;      ///< Three a triangle, counterclockwise from outside
        std::uint32_t                  opaque = ~0U;   ///< So many of the indices come before the see-through ones; all of them, unless said
    };

    /** A picture: a KTX2 file (vkl built with VKL_KTX), or RGBA8 pixels when it has a size. The first row is the top. */
    struct Picture
    {
        std::span<const std::byte> bytes;
        std::uint32_t              width  = 0;
        std::uint32_t              height = 0;
    };

    /** What a surface is, in three pictures. */
    struct MaterialData
    {
        Picture color;    ///< sRGB
        Picture normal;   ///< x along the picture, y up it
        Picture arm;      ///< Ambient occlusion, roughness, and metalness; or, with Scene::relief, the height
    };

    /** The camera, the lamp, the place and the skin: what the shaders read, by std140. */
    struct Scene
    {
        Mat4                clip_from_world;    ///< OpenGL's: y up, depth -1 to 1 (Qt's and glm's own)
        Mat4                world_from_model;
        Mat4                sun_from_world;     ///< sun_view()
        Vec4                eye;                ///< In the world
        Vec4                to_sun;             ///< Towards the lamp, of length 1; w: how opaque all of it is
        Vec4                sunlight;           ///< What a white wall facing it sends back
        std::array<Vec4, 9> wall;               ///< What one sends back from the rest of the place (pbr.slang's wallFacing)
        float               reach  = 1.0F;      ///< What a Vertex's 1 is, in the model's units
        float               paler  = 1.0F;      ///< Times the picture's color
        float               relief = 0.0F;      ///< Over 0: the arm's blue is a height, so deep, in the pictures' own width
        float               rows   = 1.0F;      ///< The Renderer's own: which way a drawn picture's rows go
        float               shadows   = 1.0F;     ///< 0: nothing stands in the lamp's way, and cast() draws nothing
        float               occlusion = whole;    ///< The arm's ambient occlusion no finer than so many texels a side; 0: none of it
        float               bumps     = 1.0F;     ///< Times how steep the normals' picture is
        float               unused    = 0.0F;

        static constexpr float whole = 65536.0F;   ///< As fine as its picture
    };
    static_assert(sizeof(Scene) == 3 * 64 + 3 * 16 + 9 * 16 + 32);

    /**
     * Scene::sun_from_world for a lamp to_sun away that lights what is within
     * reach of the middle of the world. What stands between, up to far, casts
     * its shadow too.
     */
    [[nodiscard]] auto sun_view(const Vec3& to_sun, float reach, float far) -> Mat4;

    // ───────────── what an API does its own way ─────────────

    /** The library's programs: one for what the eye sees, one for what the lamp does. */
    enum class Program : std::uint8_t
    {
        skin,
        sun,
    };

    struct PipelineDesc
    {
        Program       program;
        bool          see_through = false;   ///< Blended over what is there, which stays in the depth buffer
        std::uint32_t samples     = 1;
    };

    struct TargetDesc
    {
        std::uint32_t width;
        std::uint32_t height;
        std::uint32_t samples = 1;       ///< Averaged into the picture at the end
        bool          shadow  = false;   ///< Only how far, with one sample: the picture is what a Sampler2DShadow compares with
    };

    /**
     * The few things below, on one API; <pbr/gl.hpp> and <pbr/vulkan.hpp> have
     * them. An API of your own is another specialization of it, for which
     * Drawable holds.
     */
    template <Api A>
    struct Backend;

    /** A named picture for a draw. */
    template <typename Texture>
    struct Named
    {
        std::string_view name;
        const Texture*   texture;
    };

    template <typename B>
    concept Drawable = requires(typename B::Device& device, typename B::Frame& frame, typename B::Mesh& mesh, typename B::Target& target,
                                typename B::Pipeline& pipeline, typename B::Block& block, const Scene& scene,
                                std::span<const Named<typename B::Texture>> textures) {
        { B::mesh(device, MeshData{}) } -> std::same_as<Result<typename B::Mesh>>;
        { B::texture(device, Picture{}) } -> std::same_as<Result<typename B::Texture>>;
        { B::target(device, TargetDesc{}) } -> std::same_as<Result<typename B::Target>>;
        { B::pipeline(device, PipelineDesc{}) } -> std::same_as<Result<typename B::Pipeline>>;
        { B::block(device) } -> std::same_as<Result<typename B::Block>>;
        { B::fill(device, frame, block, scene) } -> std::same_as<Result<void>>;
        { B::begin(frame, target, Vec4{}) };
        { B::draw(frame, target, pipeline, block, textures, mesh, 0U, 0U) } -> std::same_as<Result<void>>;
        { B::end(frame, target) };
        { B::picture(target) } -> std::same_as<const typename B::Texture&>;
        { B::most_samples(device) } -> std::same_as<std::uint32_t>;
        { B::rows } -> std::convertible_to<float>;
    };

    template <Api A>
    using Device = typename Backend<A>::Device;    ///< What makes the API's objects
    template <Api A>
    using Frame = typename Backend<A>::Frame;      ///< What records this frame's drawing
    template <Api A>
    using Texture = typename Backend<A>::Texture;

    /** Samples a pixel, for the edges' smoothness: 1, 2, 4 or 8, and 4 always there. */
    inline constexpr std::uint32_t usual_samples = 4;
    /** The most this GPU has of them. */
    template <Api A>
    [[nodiscard]] auto most_samples(const Device<A>& device) -> std::uint32_t
    {
        return std::min(Backend<A>::most_samples(device), 8U);
    }

    // ───────────── the classes, on any of them ─────────────

    /** A mesh on the GPU. */
    template <Api A>
    class Mesh
    {
        using B = Backend<A>;

    public:
        [[nodiscard]] static auto create(Device<A>& device, const MeshData& data) -> Result<Mesh>
        {
            if (data.vertices.empty() || data.indices.empty()) return std::unexpected{ Error{ "a mesh with nothing in it" } };
            auto made = B::mesh(device, data);
            if (!made) return std::unexpected{ std::move(made.error()) };
            const auto all = static_cast<std::uint32_t>(data.indices.size());
            return Mesh{ std::move(*made), std::min(data.opaque, all), all };
        }

        [[nodiscard]] auto buffers() const noexcept OWL_LIFETIMEBOUND -> const typename B::Mesh& { return mesh_; }
        [[nodiscard]] auto opaque() const noexcept -> std::uint32_t { return opaque_; }
        [[nodiscard]] auto all() const noexcept -> std::uint32_t { return all_; }

    private:
        Mesh(typename B::Mesh mesh, std::uint32_t opaque, std::uint32_t all) noexcept : mesh_{ std::move(mesh) }, opaque_{ opaque }, all_{ all } {}
        typename B::Mesh mesh_;
        std::uint32_t    opaque_;
        std::uint32_t    all_;
    };

    /** A surface's three pictures on the GPU. */
    template <Api A>
    class Material
    {
        using B = Backend<A>;

    public:
        [[nodiscard]] static auto create(Device<A>& device, const MaterialData& data) -> Result<Material>
        {
            auto color = B::texture(device, data.color);
            if (!color) return std::unexpected{ Error{ "its color: " + color.error().message } };
            auto normal = B::texture(device, data.normal);
            if (!normal) return std::unexpected{ Error{ "its normals: " + normal.error().message } };
            auto arm = B::texture(device, data.arm);
            if (!arm) return std::unexpected{ Error{ "its roughness: " + arm.error().message } };
            return Material{ std::move(*color), std::move(*normal), std::move(*arm) };
        }

        [[nodiscard]] auto color() const noexcept OWL_LIFETIMEBOUND -> const Texture<A>& { return color_; }
        [[nodiscard]] auto normal() const noexcept OWL_LIFETIMEBOUND -> const Texture<A>& { return normal_; }
        [[nodiscard]] auto arm() const noexcept OWL_LIFETIMEBOUND -> const Texture<A>& { return arm_; }

    private:
        Material(Texture<A> color, Texture<A> normal, Texture<A> arm) noexcept
            : color_{ std::move(color) }, normal_{ std::move(normal) }, arm_{ std::move(arm) } {}
        Texture<A> color_;
        Texture<A> normal_;
        Texture<A> arm_;
    };

    /** How far the lamp sees, in a square picture: the depth itself, which the GPU compares with (pbr.slang's sunAt). */
    template <Api A>
    class ShadowMap
    {
        using B = Backend<A>;

    public:
        [[nodiscard]] static auto create(Device<A>& device, std::uint32_t side = 1024) -> Result<ShadowMap>
        {
            return B::target(device, { .width = side, .height = side, .shadow = true }).transform([](auto target) { return ShadowMap{ std::move(target) }; });
        }

        [[nodiscard]] auto picture() const noexcept OWL_LIFETIMEBOUND -> const Texture<A>& { return B::picture(target_); }
        [[nodiscard]] auto target() noexcept OWL_LIFETIMEBOUND -> typename B::Target& { return target_; }

    private:
        explicit ShadowMap(typename B::Target target) noexcept : target_{ std::move(target) } {}
        typename B::Target target_;
    };

    /** Where a scene is drawn: a picture of its own, with a depth buffer and several samples a pixel. */
    template <Api A>
    class Canvas
    {
        using B = Backend<A>;

    public:
        /** samples: the ones of the Renderer that draws in it. */
        [[nodiscard]] static auto create(Device<A>& device, std::uint32_t width, std::uint32_t height, std::uint32_t samples = usual_samples)
            -> Result<Canvas>
        {
            if (!std::has_single_bit(samples) || samples > most_samples<A>(device))
                return std::unexpected{ Error{ std::to_string(samples) + " samples a pixel: this GPU has up to " + std::to_string(most_samples<A>(device)) } };
            return B::target(device, { .width = width, .height = height, .samples = samples }).transform([&](auto target) {
                return Canvas{ std::move(target), width, height, samples };
            });
        }

        /** Premultiplied by its alpha, 0 where nothing was drawn, in the screen's code. Its first row is the bottom on OpenGL, the top on Vulkan. */
        [[nodiscard]] auto picture() const noexcept OWL_LIFETIMEBOUND -> const Texture<A>& { return B::picture(target_); }
        [[nodiscard]] auto target() noexcept OWL_LIFETIMEBOUND -> typename B::Target& { return target_; }
        [[nodiscard]] auto width() const noexcept -> std::uint32_t { return width_; }
        [[nodiscard]] auto height() const noexcept -> std::uint32_t { return height_; }
        [[nodiscard]] auto samples() const noexcept -> std::uint32_t { return samples_; }

    private:
        Canvas(typename B::Target target, std::uint32_t width, std::uint32_t height, std::uint32_t samples) noexcept
            : target_{ std::move(target) }, width_{ width }, height_{ height }, samples_{ samples } {}
        typename B::Target target_;
        std::uint32_t      width_;
        std::uint32_t      height_;
        std::uint32_t      samples_;
    };

    /** Something else of the app's, drawn among a Renderer's own: into what is bound, by the API's own calls. */
    template <typename F>
    concept Drawing = std::same_as<std::invoke_result_t<F&>, Result<void>>;

    /** Nothing else. */
    struct NoMore
    {
        auto operator()() const -> Result<void> { return {}; }
    };

    /**
     * Draws meshes in one light: what the lamp sees first (cast), then what
     * the eye does (draw). Its programs are the same for any material.
     */
    template <Api A>
    class Renderer
    {
        using B = Backend<A>;
        static_assert(Drawable<B>);

    public:
        /** samples: its canvases'. Vulkan's programs are made for a number of them; OpenGL's take any. */
        [[nodiscard]] static auto create(Device<A>& device, std::uint32_t samples = usual_samples) -> Result<Renderer>
        {
            auto skin = B::pipeline(device, { .program = Program::skin, .samples = samples });
            if (!skin) return std::unexpected{ std::move(skin.error()) };
            auto glass = B::pipeline(device, { .program = Program::skin, .see_through = true, .samples = samples });
            if (!glass) return std::unexpected{ std::move(glass.error()) };
            auto sun = B::pipeline(device, { .program = Program::sun });
            if (!sun) return std::unexpected{ std::move(sun.error()) };
            auto block = B::block(device);
            if (!block) return std::unexpected{ std::move(block.error()) };
            return Renderer{ std::move(*skin), std::move(*glass), std::move(*sun), std::move(*block) };
        }

        /** What cast() and draw() read from here on, this frame. */
        [[nodiscard]] auto light(Device<A>& device, Frame<A>& frame, Scene scene) -> Result<void>
        {
            scene.rows = B::rows;
            shadows_   = scene.shadows > 0.0F;
            return B::fill(device, frame, block_, scene);
        }

        /** What the lamp sees of mesh, and of more; with no Scene::shadows, only an empty map, however small. */
        template <Drawing More = NoMore>
        [[nodiscard]] auto cast(Frame<A>& frame, const Mesh<A>& mesh, ShadowMap<A>& shadow, More more = {}) -> Result<void>
        {
            auto& target = shadow.target();
            B::begin(frame, target, { 1.0F, 1.0F, 1.0F, 1.0F });   // White: nothing, as far as can be
            Result<void> drawn;
            // What is see-through casts none
            if (shadows_) drawn = B::draw(frame, target, sun_, block_, {}, mesh.buffers(), 0U, mesh.opaque()).and_then(more);
            B::end(frame, target);
            return drawn;
        }

        /**
         * mesh in canvas, then more of the app's own, then what of mesh is
         * see-through. place: the place's light, as pbr.slang's spotOf reads
         * it, a level for each roughness.
         */
        template <Drawing More = NoMore>
        [[nodiscard]] auto draw(Frame<A>& frame, const Mesh<A>& mesh, const Material<A>& material, const ShadowMap<A>& shadow,
                                const Texture<A>& place, Canvas<A>& canvas, More more = {}) -> Result<void>
        {
            const std::array<Named<Texture<A>>, 5> pictures{ { { "color_map", &material.color() },
                                                               { "normal_map", &material.normal() },
                                                               { "arm_map", &material.arm() },
                                                               { "place_map", &place },
                                                               { "sun_map", &shadow.picture() } } };
            auto&      target = canvas.target();
            const auto part   = [&](const typename B::Pipeline& with, std::uint32_t from, std::uint32_t to) -> Result<void> {
                if (from == to) return {};
                return B::draw(frame, target, with, block_, pictures, mesh.buffers(), from, to - from);
            };
            B::begin(frame, target, {});
            auto drawn = part(skin_, 0U, mesh.opaque()).and_then(more).and_then([&] { return part(glass_, mesh.opaque(), mesh.all()); });
            B::end(frame, target);
            return drawn;
        }

    private:
        Renderer(typename B::Pipeline skin, typename B::Pipeline glass, typename B::Pipeline sun, typename B::Block block) noexcept
            : skin_{ std::move(skin) }, glass_{ std::move(glass) }, sun_{ std::move(sun) }, block_{ std::move(block) } {}
        typename B::Pipeline skin_;
        typename B::Pipeline glass_;
        typename B::Pipeline sun_;
        typename B::Block    block_;
        bool                 shadows_ = true;   ///< The last light()'s
    };

    namespace detail
    {
        /** One of the library's programs, compiled in (src/pbr/shaders_*.cpp). */
        struct Text
        {
            std::string_view name;
            std::string_view text;
        };
        [[nodiscard]] auto gles_text(std::string_view entry) -> std::string_view;   ///< Empty if there is none
        [[nodiscard]] auto spirv() -> std::span<const std::uint32_t>;

        /** One level of a picture: RGBA8. */
        struct Level
        {
            std::uint32_t          width;
            std::uint32_t          height;
            std::vector<std::byte> bytes;
        };
        /** RGBA8 pixels and their halves, down to 1x1, each a mean of the one before. */
        [[nodiscard]] auto pyramid(const Picture& pixels) -> Result<std::vector<Level>>;
    }
}
