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
#include <format>
#include <memory>
#include <optional>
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
        std::uint32_t              width   = 0;
        std::uint32_t              height  = 0;
        bool                       repeats = false;   ///< Past its edges, it again; else its last texels
    };

    /** What a surface is, in three pictures, which repeat. One left out is of the same all over, and only an Item's numbers count: white, flat, and all of it rough and of metal. */
    struct MaterialData
    {
        Picture color{};    ///< sRGB
        Picture normal{};   ///< x along the picture, y up it
        Picture arm{};      ///< Ambient occlusion, roughness, and metalness; or, with Scene::relief, the height
    };

    /** Where a thing is: the three rows of its matrix that say something. */
    using Place = std::array<Vec4, 3>;
    [[nodiscard]] constexpr auto place_of(const Mat4& world_from_model) noexcept -> Place
    {
        const Mat4& m = world_from_model;
        return { { { m[0], m[4], m[8], m[12] }, { m[1], m[5], m[9], m[13] }, { m[2], m[6], m[10], m[14] } } };
    }

    /** One thing's own: where it is, and what its material's pictures are times. It goes with its draw: any GPU takes 128 bytes so. */
    struct Item
    {
        Place place{ { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } } };
        Vec4  tint{ 1, 1, 1, 1 };   ///< Of the color, in light and not in the screen's code; the last, how opaque
        Vec4  laid{ 1, 1, 0, 0 };   ///< A Vertex's uv times the first two and the others more: past 1, the pictures repeat
        float reach  = 1.0F;        ///< What a Vertex's 1 is, in the model's units
        float rough  = 1.0F;
        float metal  = 1.0F;
        float glow   = 0.0F;        ///< The light it gives by itself, of its own color
        float clear  = 0.0F;        ///< 1: the color's alpha says how opaque each texel is
        float bumps  = 1.0F;        ///< Times how steep the normals' picture is
        /// The mesh's box, for a skin with its own shader: its middle and half its sides, in its maker's units
        std::array<float, 3> middle{};
        std::array<float, 3> half{ 1, 1, 1 };
    };
    static_assert(sizeof(Item) == 128);

    /** The camera, the lamp, the place and the skin: what the shaders read, by std140. */
    struct Scene
    {
        Mat4                clip_from_world;    ///< OpenGL's: y up, depth -1 to 1 (Qt's and glm's own)
        Mat4                world_from_model;   ///< Where the mesh is, for a draw() of only one
        Mat4                sun_from_world;     ///< sun_view()
        Vec4                eye;                ///< In the world
        Vec4                to_sun;             ///< Towards the lamp, of length 1; w: how opaque all of it is
        Vec4                sunlight;           ///< What a white wall facing it sends back
        std::array<Vec4, 9> wall;               ///< What one sends back from the rest of the place (pbr.slang's wallFacing)
        float               reach  = 1.0F;      ///< And what its Vertex's 1 is, in the model's units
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

    /**
     * A skin's own fragment shader, "skinFragment", in the place of the
     * library's: for what no pictures and numbers say. shaders/pbr/surface.slang
     * has what it builds on. In both languages, or the one its API reads.
     */
    struct SkinCode
    {
        std::span<const std::byte> spirv;   ///< Vulkan's
        std::string_view           gles;    ///< OpenGL's and OpenGL ES's, as vkc writes it (3.10)
    };

    struct PipelineDesc
    {
        Program       program;
        bool          see_through = false;   ///< Blended over what is there, which stays in the depth buffer
        std::uint32_t samples     = 1;
        std::optional<SkinCode> code{};      ///< Of Program::skin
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
                                std::span<const Named<typename B::Texture>> textures, const Item& item) {
        { B::mesh(device, MeshData{}) } -> std::same_as<Result<typename B::Mesh>>;
        { B::texture(device, Picture{}) } -> std::same_as<Result<typename B::Texture>>;
        { B::target(device, TargetDesc{}) } -> std::same_as<Result<typename B::Target>>;
        { B::pipeline(device, PipelineDesc{}) } -> std::same_as<Result<typename B::Pipeline>>;
        { B::block(device) } -> std::same_as<Result<typename B::Block>>;
        { B::fill(device, frame, block, scene) } -> std::same_as<Result<void>>;
        { B::begin(frame, target, Vec4{}) };
        { B::draw(frame, target, pipeline, block, item, textures, mesh, 0U, 0U) } -> std::same_as<Result<void>>;
        { B::end(frame, target) };
        { B::picture(target) } -> std::same_as<const typename B::Texture&>;
        { B::reads(std::as_const(pipeline), std::string_view{}) } -> std::same_as<bool>;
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

    /** A surface's three pictures on the GPU. Several may share one. */
    template <Api A>
    class Material
    {
        using B = Backend<A>;

    public:
        using Shared = std::shared_ptr<const Texture<A>>;

        [[nodiscard]] static auto create(Device<A>& device, const MaterialData& data) -> Result<Material>
        {
            auto color = picture(device, data.color, { 255, 255, 255 });
            if (!color) return std::unexpected{ Error{ "its color: " + color.error().message } };
            auto normal = picture(device, data.normal, { 128, 128, 255 });
            if (!normal) return std::unexpected{ Error{ "its normals: " + normal.error().message } };
            auto arm = picture(device, data.arm, { 255, 255, 255 });
            if (!arm) return std::unexpected{ Error{ "its roughness: " + arm.error().message } };
            return of(std::move(*color), std::move(*normal), std::move(*arm));
        }

        /** Of pictures that are there already: none of them null. */
        [[nodiscard]] static auto of(Shared color, Shared normal, Shared arm) -> Material { return Material{ std::move(color), std::move(normal), std::move(arm) }; }

        /** The pictures of an OwnSkin's shader, by their numbers: own_map0, own_map1... */
        static constexpr std::size_t most_own = 8;   ///< With the light's two, any GPU has room
        [[nodiscard]] auto with(std::vector<Shared> own) && -> Result<Material>
        {
            if (own.size() > most_own) return std::unexpected{ Error{ std::format("{} pictures of its own: {} at most", own.size(), most_own) } };
            own_ = std::move(own);
            return std::move(*this);
        }
        [[nodiscard]] auto own() const noexcept OWL_LIFETIMEBOUND -> std::span<const Shared> { return own_; }

        /** data on the GPU, to repeat; if it is empty, one texel of plain. */
        [[nodiscard]] static auto picture(Device<A>& device, Picture data, std::array<std::uint8_t, 3> plain) -> Result<Shared>
        {
            const std::array texel{ std::byte{ plain[0] }, std::byte{ plain[1] }, std::byte{ plain[2] }, std::byte{ 255 } };
            if (data.bytes.empty()) data = { .bytes = texel, .width = 1, .height = 1 };
            data.repeats = true;
            return B::texture(device, data).transform([](Texture<A> made) -> Shared { return std::make_shared<const Texture<A>>(std::move(made)); });
        }

        [[nodiscard]] auto color() const noexcept OWL_LIFETIMEBOUND -> const Texture<A>& { return *color_; }
        [[nodiscard]] auto normal() const noexcept OWL_LIFETIMEBOUND -> const Texture<A>& { return *normal_; }
        [[nodiscard]] auto arm() const noexcept OWL_LIFETIMEBOUND -> const Texture<A>& { return *arm_; }

    private:
        Material(Shared color, Shared normal, Shared arm) noexcept
            : color_{ std::move(color) }, normal_{ std::move(normal) }, arm_{ std::move(arm) } {}
        Shared color_;
        Shared normal_;
        Shared arm_;
        std::vector<Shared> own_;
    };

    /** A skin with its own shader, ready to draw with: as many things may wear it as like. For a Renderer of as many samples. */
    template <Api A>
    class OwnSkin
    {
        using B = Backend<A>;

    public:
        [[nodiscard]] static auto create(Device<A>& device, const SkinCode& code, std::uint32_t samples = usual_samples) -> Result<OwnSkin>
        {
            const auto made = [&](bool see_through) {
                return B::pipeline(device, { .program = Program::skin, .see_through = see_through, .samples = samples, .code = code });
            };
            auto solid = made(false);
            if (!solid) return std::unexpected{ std::move(solid.error()) };
            auto glass = made(true);
            if (!glass) return std::unexpected{ std::move(glass.error()) };
            return OwnSkin{ std::move(*solid), std::move(*glass) };
        }

        [[nodiscard]] auto pipeline(bool see_through) const noexcept OWL_LIFETIMEBOUND -> const typename B::Pipeline& { return see_through ? glass_ : solid_; }

    private:
        OwnSkin(typename B::Pipeline solid, typename B::Pipeline glass) noexcept : solid_{ std::move(solid) }, glass_{ std::move(glass) } {}
        typename B::Pipeline solid_;
        typename B::Pipeline glass_;
    };

    /** One of the things of a scene: some of a mesh's triangles, what they wear, and the rest of it. */
    template <Api A>
    struct Thing
    {
        const Mesh<A>*     mesh     = nullptr;
        const Material<A>* material = nullptr;
        Item               item{};
        std::uint32_t      first       = 0;       ///< Of the mesh's indices
        std::uint32_t      count       = 0;
        bool               see_through = false;   ///< Drawn over what is behind it, and with no shadow
        const OwnSkin<A>*  skin        = nullptr;  ///< Its material's own shader, if it has one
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
     * the eye does (draw). Its programs are the same for any material. Of a
     * scene, all of its things at once; of one mesh, it is one thing, or two if
     * some of it is see-through.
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
            alone_     = { .place = place_of(scene.world_from_model), .reach = scene.reach };
            return B::fill(device, frame, block_, scene);
        }

        /** What the lamp sees of things, and of more; with no Scene::shadows, only an empty map, however small. */
        template <Drawing More = NoMore>
        [[nodiscard]] auto cast(Frame<A>& frame, std::span<const Thing<A>> things, ShadowMap<A>& shadow, More more = {}) -> Result<void>
        {
            auto& target = shadow.target();
            B::begin(frame, target, { 1.0F, 1.0F, 1.0F, 1.0F });   // Nothing, as far as can be
            Result<void> drawn;
            for (const Thing<A>& thing : things)
                if (shadows_ && !thing.see_through) drawn = std::move(drawn).and_then([&] { return part(frame, target, sun_, {}, thing); });
            if (shadows_) drawn = std::move(drawn).and_then(more);
            B::end(frame, target);
            return drawn;
        }
        template <Drawing More = NoMore>
        [[nodiscard]] auto cast(Frame<A>& frame, const Mesh<A>& mesh, ShadowMap<A>& shadow, More more = {}) -> Result<void>
        {
            return cast(frame, both(mesh, nullptr), shadow, std::move(more));
        }

        /**
         * things in canvas, then more of the app's own, then the things that
         * are see-through, in their order: give the farthest first. place: the
         * place's light, as pbr.slang's spotOf reads it, a level for each
         * roughness.
         */
        template <Drawing More = NoMore>
        [[nodiscard]] auto draw(Frame<A>& frame, std::span<const Thing<A>> things, const ShadowMap<A>& shadow, const Texture<A>& place, Canvas<A>& canvas,
                                More more = {}) -> Result<void>
        {
            auto&      target = canvas.target();
            const auto those  = [&](bool see_through) {
                Result<void> drawn;
                for (const Thing<A>& thing : things)
                {
                    if (thing.see_through != see_through) continue;
                    const std::array<Named<Texture<A>>, 5> pictures{ { { "color_map", &thing.material->color() },
                                                                       { "normal_map", &thing.material->normal() },
                                                                       { "arm_map", &thing.material->arm() },
                                                                       { "place_map", &place },
                                                                       { "sun_map", &shadow.picture() } } };
                    drawn = std::move(drawn).and_then([&] {
                        return thing.skin == nullptr ? part(frame, target, see_through ? glass_ : skin_, pictures, thing)
                                                     : own_part(frame, target, thing.skin->pipeline(see_through), pictures, thing);
                    });
                }
                return drawn;
            };
            B::begin(frame, target, {});
            auto drawn = those(false).and_then(more).and_then([&] { return those(true); });
            B::end(frame, target);
            return drawn;
        }
        /** mesh where Scene::world_from_model has it, what of it is see-through last. */
        template <Drawing More = NoMore>
        [[nodiscard]] auto draw(Frame<A>& frame, const Mesh<A>& mesh, const Material<A>& material, const ShadowMap<A>& shadow, const Texture<A>& place,
                                Canvas<A>& canvas, More more = {}) -> Result<void>
        {
            return draw(frame, both(mesh, &material), shadow, place, canvas, std::move(more));
        }

    private:
        Renderer(typename B::Pipeline skin, typename B::Pipeline glass, typename B::Pipeline sun, typename B::Block block) noexcept
            : skin_{ std::move(skin) }, glass_{ std::move(glass) }, sun_{ std::move(sun) }, block_{ std::move(block) } {}

        [[nodiscard]] auto part(Frame<A>& frame, typename B::Target& target, const typename B::Pipeline& with, std::span<const Named<Texture<A>>> pictures,
                                const Thing<A>& thing) -> Result<void>
        {
            if (thing.count == 0) return {};
            return B::draw(frame, target, with, block_, thing.item, pictures, thing.mesh->buffers(), thing.first, thing.count);
        }
        /** By its own shader, which reads what it likes of all there is. */
        [[nodiscard]] auto own_part(Frame<A>& frame, typename B::Target& target, const typename B::Pipeline& with, std::span<const Named<Texture<A>>> usual,
                                    const Thing<A>& thing) -> Result<void>
        {
            static constexpr std::array<std::string_view, Material<A>::most_own> names{ "own_map0", "own_map1", "own_map2", "own_map3",
                                                                                        "own_map4", "own_map5", "own_map6", "own_map7" };
            std::array<Named<Texture<A>>, 5 + Material<A>::most_own> pictures{};
            std::size_t count = 0;
            const auto  give  = [&](const Named<Texture<A>>& one) {
                if (B::reads(with, one.name)) pictures.at(count++) = one;
            };
            for (const auto& one : usual) give(one);
            const auto own = thing.material->own();
            for (std::size_t i = 0; i < own.size(); ++i) give({ names.at(i), own[i].get() });
            return part(frame, target, with, std::span{ pictures }.first(count), thing);
        }
        /** The two parts of a mesh of one material. */
        [[nodiscard]] auto both(const Mesh<A>& mesh, const Material<A>* material) const -> std::array<Thing<A>, 2>
        {
            const Thing<A> solid{ .mesh = &mesh, .material = material, .item = alone_, .count = mesh.opaque() };
            Thing<A>       glass = solid;
            glass.first          = mesh.opaque();
            glass.count          = mesh.all() - mesh.opaque();
            glass.see_through    = true;
            return { solid, glass };
        }

        typename B::Pipeline skin_;
        typename B::Pipeline glass_;
        typename B::Pipeline sun_;
        typename B::Block    block_;
        bool                 shadows_ = true;   ///< The last light()'s
        Item                 alone_{};          ///< And its only mesh's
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
