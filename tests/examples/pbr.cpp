// pbr on its three APIs: one function, render<Api>(), draws the same scene
// with each, and the pictures are compared. A ball over a floor, lit by one
// lamp (its shadow on the floor), and a see-through pane beside it; then the
// same floor with a relief, and a material out of KTX2 files.
#include <pbr/gl.hpp>
#include <pbr/vulkan.hpp>
#include <vkc/vkc.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/debug.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>
#if VKL_KTX
#include <ktx.h>
#endif

namespace
{
    using pbr::Api;
    using pbr::Mat4;
    using pbr::Vec3;

    int failures = 0;

    void expect(bool ok, std::string_view what)
    {
        vkl::println("{} {}", ok ? "[PASS]" : "[FAIL]", what);
        if (!ok) ++failures;
    }

    template <typename T>
    auto ok(const pbr::Result<T>& result) -> bool
    {
        if (!result) vkl::println("{}", result.error().message);
        return result.has_value();
    }

    constexpr std::uint32_t side = 256;
    using Pixels = std::vector<std::byte>;   // RGBA8, the first row on top

    // ───────────── the scene, of no API ─────────────

    struct Shapes
    {
        std::vector<pbr::Vertex>   vertices;
        std::vector<std::uint32_t> indices;
        std::uint32_t              opaque = 0;
    };
    constexpr float reach = 2.0F;

    auto corner(const Vec3& at, const Vec3& normal, const Vec3& tangent, float u, float v, float opaque = 1.0F) -> pbr::Vertex
    {
        const auto place = [](float x) { return static_cast<std::int16_t>(std::lround(x * 32767.0F)); };
        const auto spot  = [](float x) { return static_cast<std::uint16_t>(std::lround(x * 65535.0F)); };
        return { .at      = { place(at[0] / reach), place(at[1] / reach), place(at[2] / reach), place(opaque) },
                 .normal  = pbr::packed(normal),
                 .tangent = pbr::packed(tangent, 1),
                 .uv      = { spot(u), spot(v) } };
    }

    auto shapes() -> Shapes
    {
        Shapes made;
        const auto quad = [&made](std::uint32_t first) {
            for (const std::uint32_t i : { 0U, 1U, 2U, 2U, 1U, 3U }) made.indices.push_back(first + i);
        };
        // The floor, at y = -1, seen from above
        for (const auto& [x, z] : { std::pair{ -1.6F, 1.6F }, { 1.6F, 1.6F }, { -1.6F, -1.6F }, { 1.6F, -1.6F } })
            made.vertices.push_back(corner({ x, -1.0F, z }, { 0, 1, 0 }, { 1, 0, 0 }, 0.5F + x / 3.2F, 0.5F + z / 3.2F));
        quad(0);
        // The ball, of radius 0.6
        constexpr std::uint32_t around = 48, down = 24;
        const auto              first  = static_cast<std::uint32_t>(made.vertices.size());
        for (std::uint32_t j = 0; j <= down; ++j)
            for (std::uint32_t i = 0; i <= around; ++i)
            {
                const float u = static_cast<float>(i) / around, v = static_cast<float>(j) / down;
                const float turn = 2.0F * std::numbers::pi_v<float> * u, tilt = std::numbers::pi_v<float> * v;
                const Vec3  out{ std::sin(tilt) * std::sin(turn), std::cos(tilt), std::sin(tilt) * std::cos(turn) };
                made.vertices.push_back(corner({ out[0] * 0.6F - 0.3F, out[1] * 0.6F, out[2] * 0.6F }, out, { std::cos(turn), 0, -std::sin(turn) }, u, v));
            }
        for (std::uint32_t j = 0; j < down; ++j)
            for (std::uint32_t i = 0; i < around; ++i)
            {
                const std::uint32_t at = first + j * (around + 1) + i;
                for (const std::uint32_t k : { 0U, around + 1, 1U, 1U, around + 1, around + 2 }) made.indices.push_back(at + k);
            }
        made.opaque = static_cast<std::uint32_t>(made.indices.size());
        // The pane, half see-through, in front and to the right: part of it over nothing
        const auto pane = static_cast<std::uint32_t>(made.vertices.size());
        for (const auto& [x, y] : { std::pair{ 0.9F, 0.2F }, { 1.5F, 0.2F }, { 0.9F, 1.4F }, { 1.5F, 1.4F } })
            made.vertices.push_back(corner({ x, y, 0.8F }, { 0, 0, 1 }, { 1, 0, 0 }, x / 2.0F, y / 2.0F, 0.5F));
        quad(pane);
        return made;
    }

    /** side x side pixels, each what of says at (x, y). */
    template <typename F>
    auto picture(std::uint32_t across, std::uint32_t down, F of) -> Pixels
    {
        Pixels made;
        for (std::uint32_t y = 0; y < down; ++y)
            for (std::uint32_t x = 0; x < across; ++x)
                for (const int channel : of(x, y)) made.push_back(static_cast<std::byte>(channel));
        return made;
    }

    struct Pictures
    {
        // Tiles, with a groove around each: 16 of 64 pixels
        static auto groove(std::uint32_t x, std::uint32_t y) -> bool { return x % 16 < 2 || y % 16 < 2; }
        Pixels color = picture(64, 64, [](std::uint32_t x, std::uint32_t y) -> std::array<int, 4> {
            return (x / 16 + y / 16) % 2 == 0 ? std::array{ 220, 120, 80, 255 } : std::array{ 180, 180, 190, 255 };
        });
        Pixels normal = picture(64, 64, [](std::uint32_t x, std::uint32_t y) -> std::array<int, 4> {
            return groove(x, y) ? std::array{ 160, 100, 220, 255 } : std::array{ 128, 128, 255, 255 };
        });
        // Its blue is the metalness, or with a relief the height
        Pixels arm = picture(64, 64, [](std::uint32_t x, std::uint32_t y) -> std::array<int, 4> { return { groove(x, y) ? 120 : 255, 110, groove(x, y) ? 0 : 255, 255 }; });
        // A sky, brighter on top (lightIn's code)
        Pixels place = picture(64, 32, [](std::uint32_t, std::uint32_t y) -> std::array<int, 4> { return { 120 - static_cast<int>(y) * 2, 130 - static_cast<int>(y) * 2, 140 - static_cast<int>(y), 110 }; });
    };

    auto times(const Mat4& a, const Mat4& b) -> Mat4
    {
        Mat4 made{};
        for (std::size_t c = 0; c < 4; ++c)
            for (std::size_t r = 0; r < 4; ++r)
                for (std::size_t k = 0; k < 4; ++k) made.at(c * 4 + r) += a.at(k * 4 + r) * b.at(c * 4 + k);
        return made;
    }

    auto scene(float relief) -> pbr::Scene
    {
        // The eye at (0, 1.5, 5), looking at the middle
        const float   tilt = std::atan2(1.5F, 5.0F), away = std::hypot(1.5F, 5.0F);
        const float   s = std::sin(tilt), c = std::cos(tilt), near = 0.1F, far = 20.0F, zoom = 2.2F;
        const Mat4    view{ 1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, 0, -away, 1 };
        const Mat4    lens{ zoom, 0, 0, 0, 0, zoom, 0, 0, 0, 0, (far + near) / (near - far), -1, 0, 0, 2 * far * near / (near - far), 0 };
        constexpr Mat4 same{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        const float   length = std::sqrt(0.5F * 0.5F + 1.0F + 0.4F * 0.4F);
        const Vec3    to_sun{ -0.5F / length, 1.0F / length, 0.4F / length };
        pbr::Scene    made{ .clip_from_world  = times(lens, view),
                            .world_from_model = same,
                            .sun_from_world   = pbr::sun_view(to_sun, 2.4F, 8.0F),
                            .eye              = { 0.0F, 1.5F, 5.0F, 1.0F },
                            .to_sun           = { to_sun[0], to_sun[1], to_sun[2], 1.0F },
                            .sunlight         = { 2.0F, 1.9F, 1.7F, 0.0F },
                            .wall             = {} };
        made.wall[0] = { 0.35F, 0.4F, 0.5F, 0.0F };
        made.wall[1] = { 0.15F, 0.15F, 0.2F, 0.0F };
        made.reach   = reach;
        made.relief  = relief;
        return made;
    }

    // ───────────── the same code for any API ─────────────

    /** What of the scene is drawn: all of it as one mesh, or its parts as things, some more than once. */
    enum class What { whole, parts, many, own };

    /**
     * A skin with its own shader: checks in space, of no picture, and above
     * the middle a picture of its own. Compiled as an app's tools would, or empty
     * without slangc.
     */
    struct OwnCode
    {
        Pixels      spirv;
        std::string gles;

        [[nodiscard]] auto there() const -> bool { return !spirv.empty(); }
        [[nodiscard]] auto code() const -> pbr::SkinCode { return { .spirv = spirv, .gles = gles }; }
    };
    auto own_code() -> const OwnCode&
    {
        static const OwnCode made = [] {
            OwnCode    code;
            const auto folder = std::filesystem::temp_directory_path() / "vkl_example_pbr_own";
            std::filesystem::create_directories(folder);
            std::ofstream{ folder / "checks.slang" } << R"(import surface;
[[vk::binding(7)]] Sampler2D own_map1;
[shader("fragment")]
float4 skinFragment(OwnFragment from, bool front : SV_IsFrontFace) : SV_Target
{
    Fragment skin = from.skin();
    Seen    seen = seenOf(skin, front);
    Surface made = plainSurface(skin, seen);
    float3  cell = floor((from.own - middleOf()) / halfOf() * 4.0);
    float   odd  = frac((cell.x + cell.y + cell.z) * 0.5) * 2.0;
    made.paint   = from.own.y > middleOf().y ? own_map1.Sample(skin.spot.xy).rgb : lerp(float3(0.02, 0.02, 0.6), float3(0.8, 0.7, 0.02), odd);
    made.metal   = 0.0;
    made.rough   = 0.5;
    return finished(skin, seen, made, sunOn(skin, seen));
}
)";
            const auto built = vkc::build_file(folder / "checks.slang", { .output = folder / "spv", .debug_info = false, .includes = { PBR_SHADERS }, .gles = true, .gles_version = 310 });
            if (!built)
            {
                vkl::println("{}", built.error().report());
                return code;
            }
            const auto file = [](const std::filesystem::path& path) {
                std::ifstream in{ path, std::ios::binary };
                return std::string{ std::istreambuf_iterator<char>{ in }, {} };
            };
            code.gles              = file(vkc::gles_of(built->output));
            const std::string words = file(built->output);
            const auto        bytes = std::as_bytes(std::span{ words });
            code.spirv.assign(bytes.begin(), bytes.end());
            return code;
        }();
        return made;
    }

    /** Things out of the one mesh: its parts as they are, or a floor whose tiles repeat, the ball in a mirror, squeezed, of plain numbers, and glowing. */
    template <Api A>
    auto things(What what, const Shapes& shape, const pbr::Mesh<A>& mesh, const pbr::Material<A>& material, const pbr::Material<A>& plain, const pbr::OwnSkin<A>* own)
        -> std::vector<pbr::Thing<A>>
    {
        const auto all    = static_cast<std::uint32_t>(shape.indices.size());
        const auto thing  = [&](std::uint32_t first, std::uint32_t end) { return pbr::Thing<A>{ .mesh = &mesh, .material = &material, .item = { .reach = reach }, .first = first, .count = end - first }; };
        auto       floor  = thing(0, 6);
        const auto ball   = thing(6, shape.opaque);
        auto       pane   = thing(shape.opaque, all);
        pane.see_through  = true;
        if (what == What::parts) return { floor, ball, pane };
        if (what == What::own)
        {
            // The ball's box; and the pane, see-through by the same shader
            auto checked        = ball;
            checked.material    = &plain;
            checked.skin        = own;
            checked.item.middle = { -0.3F, 0.0F, 0.0F };
            checked.item.half   = { 0.6F, 0.6F, 0.6F };
            pane.material       = &plain;
            pane.skin           = own;
            pane.item.middle    = { 1.2F, 2.0F, 0.8F };
            return { floor, checked, pane };
        }
        floor.item.laid = { 3.0F, 3.0F, 0.25F, 0.0F };
        auto mirrored   = ball;
        mirrored.item.place = pbr::place_of({ -0.6F, 0, 0, 0, 0, 0.6F, 0, 0, 0, 0, 0.6F, 0, 0.75F, -0.6F, 0.0F, 1 });
        auto squeezed     = ball;
        squeezed.material = &plain;
        squeezed.item.place = pbr::place_of({ 0.5F, 0, 0, 0, 0, 1.2F, 0, 0, 0, 0, 0.5F, 0, -0.7F, -0.2F, 0.3F, 1 });
        squeezed.item.tint  = { 0.8F, 0.05F, 0.05F, 1.0F };
        squeezed.item.rough = 0.4F;
        squeezed.item.metal = 0.0F;
        auto glowing     = ball;
        glowing.material = &plain;
        glowing.item.place = pbr::place_of({ 0.3F, 0, 0, 0, 0, 0.3F, 0, 0, 0, 0, 0.3F, 0, 0.1F, 0.9F, 0.0F, 1 });
        glowing.item.tint = { 0.1F, 0.9F, 0.1F, 1.0F };
        glowing.item.glow = 3.0F;
        return { floor, mirrored, squeezed, glowing, pane };
    }

    /** The scene drawn once; what is the API's own is made by the caller. */
    template <Api A>
    auto render(pbr::Device<A>& device, pbr::Frame<A>& frame, const pbr::Scene& of, const pbr::MaterialData& skin, std::uint32_t samples, What what)
        -> pbr::Result<pbr::Canvas<A>>
    {
        const Shapes   shape = shapes();
        const Pictures pictures;
        auto mesh = pbr::Mesh<A>::create(device, { .vertices = shape.vertices, .indices = shape.indices, .opaque = shape.opaque });
        if (!mesh) return std::unexpected{ mesh.error() };
        auto material = pbr::Material<A>::create(device, skin);
        if (!material) return std::unexpected{ material.error() };
        auto plain = pbr::Material<A>::create(device, {});
        if (!plain) return std::unexpected{ plain.error() };
        std::optional<pbr::OwnSkin<A>> own;
        if (what == What::own)
        {
            auto made = pbr::OwnSkin<A>::create(device, own_code().code(), samples);
            if (!made) return std::unexpected{ made.error() };
            own.emplace(std::move(*made));
            // Two of its own, of which the shader reads the second
            auto one = pbr::Material<A>::picture(device, skin.normal, {}), other = pbr::Material<A>::picture(device, skin.color, {});
            if (!one || !other) return std::unexpected{ pbr::Error{ "its own pictures" } };
            plain = std::move(*plain).with({ *one, *other });
            if (!plain) return std::unexpected{ plain.error() };
        }
        const auto those = things<A>(what, shape, *mesh, *material, *plain, own ? &*own : nullptr);
        auto place = pbr::Backend<A>::texture(device, { .bytes = pictures.place, .width = 64, .height = 32 });
        if (!place) return std::unexpected{ place.error() };
        auto shadow = pbr::ShadowMap<A>::create(device);
        if (!shadow) return std::unexpected{ shadow.error() };
        auto canvas = pbr::Canvas<A>::create(device, side, side, samples);
        if (!canvas) return std::unexpected{ canvas.error() };
        auto renderer = pbr::Renderer<A>::create(device, samples);
        if (!renderer) return std::unexpected{ renderer.error() };

        // Twice: the second frame finds everything as the first left it
        for (int i = 0; i < 2; ++i)
        {
            auto drawn = renderer->light(device, frame, of)
                             .and_then([&] { return what == What::whole ? renderer->cast(frame, *mesh, *shadow) : renderer->cast(frame, those, *shadow); })
                             .and_then([&] {
                                 return what == What::whole ? renderer->draw(frame, *mesh, *material, *shadow, *place, *canvas)
                                                            : renderer->draw(frame, those, *shadow, *place, *canvas);
                             });
            if (!drawn) return std::unexpected{ drawn.error() };
        }
        return std::move(*canvas);
    }

    // ───────────── what each API does its own way: a context, and reading back ─────────────

    /** A context with no window: OpenGL ES 3.2, or OpenGL 4.5's core. */
    struct Egl
    {
        EGLDisplay display = EGL_NO_DISPLAY;
        EGLContext context = EGL_NO_CONTEXT;

        explicit Egl(Api api)
        {
            const auto get_display = std::bit_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
            if (get_display == nullptr) return;
            display = get_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
            if (eglInitialize(display, nullptr, nullptr) == EGL_FALSE) return;
            const bool es = api == Api::opengles;
            eglBindAPI(es ? EGL_OPENGL_ES_API : EGL_OPENGL_API);
            const std::array<EGLint, 7> attributes{ EGL_CONTEXT_MAJOR_VERSION, es ? 3 : 4, EGL_CONTEXT_MINOR_VERSION, es ? 1 : 5,
                                                    es ? EGL_NONE : EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE };
            context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes.data());
            if (context != EGL_NO_CONTEXT) eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
        }
        ~Egl()
        {
            if (context == EGL_NO_CONTEXT) return;
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(display, context);
        }
        Egl(const Egl&)                    = delete;
        auto operator=(const Egl&) -> Egl& = delete;
    };

    template <Api A>
        requires(A != Api::vulkan)
    auto drawn(const pbr::Scene& of, const pbr::MaterialData& skin, std::uint32_t samples, What what = What::whole) -> Pixels
    {
        const Egl egl{ A };
        if (egl.context == EGL_NO_CONTEXT) return {};
        if (auto loaded = vkg::init(&eglGetProcAddress); !loaded)
        {
            vkl::println("{}", loaded.error().report());
            return {};
        }
        pbr::Device<A> device;
        pbr::Frame<A>  frame;
        auto canvas = render<A>(device, frame, of, skin, samples, what);
        if (!ok(canvas)) return {};
        auto back = vkg::Readback::start(canvas->target().whole, 0, 0, side, side);
        if (!back) return {};
        const Pixels rows = back->pixels();   // from the bottom
        Pixels       made;
        for (std::uint32_t y = side; y-- > 0;)
        {
            const auto row = std::span{ rows }.subspan(std::size_t{ y } * side * 4, std::size_t{ side } * 4);
            made.insert(made.end(), row.begin(), row.end());
        }
        return made;
    }

    template <Api A>
        requires(A == Api::vulkan)
    auto drawn(const pbr::Scene& of, const pbr::MaterialData& skin, std::uint32_t samples, What what = What::whole) -> Pixels
    {
        auto device = pbr::Device<A>::create(vkl::global::alloc);
        if (!ok(device)) return {};
        auto readback = vkl::global::alloc->create_buffer({ .size = side * side * 4, .usage = vkl::BufferUsage::eTransferDst, .memory = vke::Memory::Readback, .name = "pbr test pixels" });
        if (!readback) return {};
        vkl::CmdBuffer cmd;
        pbr::Frame<A>  frame{ .cmd = cmd, .sampler = device->sampler() };
        auto           canvas = render<A>(*device, frame, of, skin, samples, what);
        if (!ok(canvas)) return {};
        auto& image = *canvas->target().image;
        cmd.use(image.state(), vke::Use::CopySrc);
        cmd.copyImageToBuffer(image.image(), vkl::Layout::eCopySrc, (*readback)->buffer(), vk::BufferImageCopy{ 0, 0, 0, vkl::color_layer, { 0, 0, 0 }, { side, side, 1 } });
        cmd.to_host();
        if (!std::move(cmd).run()) return {};
        const auto mapped = (*readback)->mapped();
        return { mapped.begin(), mapped.begin() + side * side * 4 };
    }

    // ───────────── what the pictures must be ─────────────

    auto at(const Pixels& pixels, std::uint32_t x, std::uint32_t y) -> std::array<int, 4>
    {
        std::array<int, 4> made{};
        for (std::size_t c = 0; c < 4; ++c) made.at(c) = std::to_integer<int>(pixels[(std::size_t{ y } * side + x) * 4 + c]);
        return made;
    }
    auto light(const std::array<int, 4>& pixel) -> int { return pixel[0] + pixel[1] + pixel[2]; }

    /** How many of the pixels aren't the same, give or take what two rasterizers round, from 0 to 1. */
    auto differing(const Pixels& one, const Pixels& other) -> double
    {
        if (one.size() != other.size() || one.empty()) return 1.0;
        std::size_t different = 0;
        for (std::size_t i = 0; i < one.size(); i += 4)
        {
            int most = 0;
            for (std::size_t c = 0; c < 4; ++c) most = std::max(most, std::abs(std::to_integer<int>(one[i + c]) - std::to_integer<int>(other[i + c])));
            if (most > 12) ++different;
        }
        return static_cast<double>(different) / static_cast<double>(one.size() / 4);
    }

    /** $PBR_SHOTS keeps the pictures, over grey, as .ppm. */
    void keep(const Pixels& pixels, const std::string& name)
    {
        const char* folder = std::getenv("PBR_SHOTS");
        if (folder == nullptr || pixels.empty()) return;
        std::ofstream file{ std::string{ folder } + "/" + name + ".ppm", std::ios::binary };
        file << "P6\n" << side << ' ' << side << "\n255\n";
        for (std::size_t i = 0; i < pixels.size(); i += 4)
            for (std::size_t c = 0; c < 3; ++c)
                file.put(static_cast<char>(std::to_integer<int>(pixels[i + c]) + 60 * (255 - std::to_integer<int>(pixels[i + 3])) / 255));
    }

#if VKL_KTX
    enum class Kind { astc, basis, bc7 };

    /** pixels (64x64) as a KTX2 file, with its levels: in ASTC 8x8, what the apps carry, or for a desktop. */
    auto ktx2_of(const Pixels& pixels, Kind kind = Kind::astc) -> Pixels
    {
        const auto levels = pbr::detail::pyramid({ .bytes = pixels, .width = 64, .height = 64 });
        ktxTextureCreateInfo info{};
        info.vkFormat      = 37;   // VK_FORMAT_R8G8B8A8_UNORM
        info.baseWidth     = 64;
        info.baseHeight    = 64;
        info.baseDepth     = 1;
        info.numDimensions = 2;
        info.numLevels     = static_cast<ktx_uint32_t>(levels->size());
        info.numLayers     = 1;
        info.numFaces      = 1;
        ktxTexture2* made  = nullptr;
        if (ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &made) != KTX_SUCCESS) return {};
        for (ktx_uint32_t i = 0; i < info.numLevels; ++i)
        {
            const auto& bytes = levels->at(i).bytes;
            ktxTexture_SetImageFromMemory(ktxTexture(made), i, 0, 0, std::bit_cast<const ktx_uint8_t*>(bytes.data()), bytes.size());
        }
        ktxAstcParams blocks{};
        blocks.structSize     = sizeof(blocks);
        blocks.threadCount    = 1;
        blocks.blockDimension = KTX_PACK_ASTC_BLOCK_DIMENSION_8x8;
        blocks.mode           = KTX_PACK_ASTC_ENCODER_MODE_LDR;
        ktx_uint8_t* file = nullptr;
        ktx_size_t   size = 0;
        Pixels       out;
        ktxBasisParams basis{};
        basis.structSize  = sizeof(basis);
        basis.threadCount = 1;
        basis.uastc       = KTX_TRUE;
        const bool packed = kind == Kind::astc ? ktxTexture2_CompressAstcEx(made, &blocks) == KTX_SUCCESS
                                               : ktxTexture2_CompressBasisEx(made, &basis) == KTX_SUCCESS
                                                     && (kind == Kind::basis || ktxTexture2_TranscodeBasis(made, KTX_TTF_BC7_RGBA, 0) == KTX_SUCCESS);
        if (packed && ktxTexture2_DeflateZstd(made, 3) == KTX_SUCCESS
            && ktxTexture_WriteToMemory(ktxTexture(made), &file, &size) == KTX_SUCCESS)
        {
            const auto bytes = std::as_bytes(std::span{ file, size });
            out.assign(bytes.begin(), bytes.end());
        }
        std::free(file);   // the libktx's malloc
        ktxTexture2_Destroy(made);
        return out;
    }
#endif
}

auto main() -> int
{
    const Pictures          pictures;
    const pbr::MaterialData skin{ .color  = { .bytes = pictures.color, .width = 64, .height = 64 },
                                  .normal = { .bytes = pictures.normal, .width = 64, .height = 64 },
                                  .arm    = { .bytes = pictures.arm, .width = 64, .height = 64 } };

    const bool vulkan = vkl::global::init(vkl::GpuFactory{}.app_name("pbr example")).has_value();
    if (!vulkan) vkl::println("[SKIP] Vulkan: no device here");

    /** The scene on the three of them; what OpenGL ES drew is what the others are compared with. */
    const auto on_all = [vulkan](const pbr::Scene& of, const pbr::MaterialData& with, const std::string& name,
                                 std::uint32_t samples = pbr::usual_samples, What what = What::whole) -> Pixels {
        const Pixels es = drawn<Api::opengles>(of, with, samples, what);
        keep(es, name + "-opengles");
        expect(!es.empty(), name + ": OpenGL ES draws it");
        const Pixels gl = drawn<Api::opengl>(of, with, samples, what);
        keep(gl, name + "-opengl");
        const double off = differing(es, gl);
        expect(off < 0.01, std::format("{}: OpenGL the same ({:.2f}% differs)", name, off * 100));
        if (vulkan)
        {
            const Pixels vk = drawn<Api::vulkan>(of, with, samples, what);
            keep(vk, name + "-vulkan");
            const double away = differing(es, vk);
            expect(away < 0.02, std::format("{}: Vulkan the same ({:.2f}% differs)", name, away * 100));
        }
        return es;
    };

    const Pixels flat = on_all(scene(0.0F), skin, "flat");
    if (!flat.empty())
    {
        expect(at(flat, 4, 4) == std::array{ 0, 0, 0, 0 }, "nothing where nothing was drawn");
        const int pane = at(flat, 203, 72)[3];
        expect(pane > 120 && pane < 136, std::format("the pane over nothing is half there (alpha {})", pane));
    }

    const Pixels deep = on_all(scene(0.06F), skin, "relief");
    expect(differing(flat, deep) > 0.1, "a relief changes the picture");
    if (!deep.empty())
    {
        // Two orange tiles of the ball, and two white ones of the floor: nothing of metal here to mirror the sky
        expect(light(at(deep, 95, 113)) > light(at(deep, 123, 147)) + 60, "the ball is lit from above");
        expect(light(at(deep, 143, 170)) * 4 < light(at(deep, 107, 187)) * 3, "the ball's shadow is on the floor");
    }

    // Without shadows, and with an occlusion as coarse as 4 texels: the skin's red is 120 of 255 in the grooves
    pbr::Scene open = scene(0.06F);
    open.shadows    = 0.0F;
    const Pixels bare = on_all(open, skin, "no-shadows");
    if (!deep.empty() && !bare.empty())
    {
        expect(light(at(bare, 143, 170)) * 3 > light(at(deep, 143, 170)) * 4, "no shadows: the lamp gets under the ball");
        open.occlusion    = 0.0F;
        const Pixels none = on_all(open, skin, "no-occlusion");
        const Pixels soft = [&] {
            open.occlusion = 4.0F;
            return on_all(open, skin, "soft-occlusion");
        }();
        const auto all_of = [](const Pixels& pixels) {
            long sum = 0;
            for (const std::byte byte : pixels) sum += std::to_integer<int>(byte);
            return sum;
        };
        expect(all_of(none) > all_of(soft) && all_of(none) > all_of(bare), "no occlusion: brighter than any");
        expect(differing(bare, soft) > 0.01, "a coarse occlusion is another picture");
        pbr::Scene steep = scene(0.06F);
        steep.bumps      = 3.0F;
        expect(differing(deep, on_all(steep, skin, "steep")) > 0.01, "steeper bumps are another picture");
    }

    // One sample a pixel: what is opaque is there or isn't, and the edges have no halves
    const Pixels hard = on_all(scene(0.0F), skin, "one-sample", 1);
    const auto   part = [](const Pixels& pixels) {
        std::size_t halves = 0;
        for (std::size_t i = 3; i < pixels.size(); i += 4)
        {
            const int alpha = std::to_integer<int>(pixels[i]);
            if (alpha > 0 && alpha < 255 && std::abs(alpha - 128) > 2) ++halves;   // 128: the pane
        }
        return halves;
    };
    expect(!hard.empty() && part(hard) == 0 && part(flat) > 100, std::format("4 samples smooth the edges ({} pixels), 1 doesn't ({})", part(flat), part(hard)));

    // A scene of several things: its parts are the whole, and each may be somewhere else, and something else
    expect(differing(flat, on_all(scene(0.0F), skin, "parts", pbr::usual_samples, What::parts)) == 0.0, "a mesh in three things is the same picture");
    const Pixels many = on_all(scene(0.0F), skin, "many", pbr::usual_samples, What::many);
    if (!many.empty())
    {
        const auto red = at(many, 77, 130), green = at(many, 128, 79);
        expect(red[0] > 2 * red[1] && red[0] > 2 * red[2], std::format("one of no pictures is of its own color ({} {} {})", red[0], red[1], red[2]));
        expect(green[1] > 200 && green[1] > green[0] + 40, std::format("one that glows is bright ({} {} {})", green[0], green[1], green[2]));
        // In a mirror, the front is still the front: lit from above, and not from below
        expect(light(at(many, 172, 147)) > light(at(many, 177, 172)) + 40, "one in a mirror is lit from outside");
    }

    // One whose material has its own shader
    if (!own_code().there()) vkl::println("[SKIP] a material with its own shader: no slangc here");
    else if (const Pixels own = on_all(scene(0.0F), skin, "own", pbr::usual_samples, What::own); !own.empty())
    {
        // Under its middle, blue and yellow checks; over it, its picture's tiles
        std::size_t blue = 0, yellow = 0;
        for (std::uint32_t y = 130; y < 160; ++y)
            for (std::uint32_t x = 90; x < 130; ++x)
            {
                const auto pixel = at(own, x, y);
                blue   += pixel[2] > 2 * pixel[0] ? 1U : 0U;
                yellow += pixel[0] > 2 * pixel[2] ? 1U : 0U;
            }
        expect(blue > 200 && yellow > 200, std::format("its checks are there, of no picture ({} blue pixels, {} yellow)", blue, yellow));
        expect(differing(own, flat) > 0.02 && at(own, 203, 72)[3] > 120 && at(own, 203, 72)[3] < 136, "and a pane of it is still half there");
        auto less = pbr::Material<Api::opengles>::of({}, {}, {}).with(std::vector<pbr::Material<Api::opengles>::Shared>(9));
        expect(!less, "more pictures of its own than there is room for: refused");
    }

#if VKL_KTX
    const Pixels color = ktx2_of(pictures.color), normal = ktx2_of(pictures.normal), arm = ktx2_of(pictures.arm);
    const Pixels packed = on_all(scene(0.0F), { .color = { color }, .normal = { normal }, .arm = { arm } }, "ktx2");
    expect(differing(flat, packed) < 0.35, "ASTC 8x8 files give nearly the pixels' picture");

    // On Vulkan each is a texture in BC7, whatever the file has
    if (vulkan)
    {
        auto made = pbr::Device<Api::vulkan>::create(vkl::global::alloc);
        expect(made.has_value(), "a device for the textures");
        if (!made) return 1;
        pbr::Device<Api::vulkan>& device = *made;
        const bool bc7 = device.textures().supports(vke::Packing::Bc7);
        for (const auto& [kind, name] : { std::pair{ Kind::astc, "ASTC" }, std::pair{ Kind::basis, "Basis" }, std::pair{ Kind::bc7, "BC7" } })
        {
            const Pixels file    = ktx2_of(pictures.color, kind);
            const auto   texture = pbr::Backend<Api::vulkan>::texture(device, { .bytes = file });
            if (kind == Kind::bc7 && !bc7)
            {
                expect(!texture, "a BC7 file on a GPU without it: refused");
                continue;
            }
            const vk::Format wanted = bc7 ? vk::Format::eBc7UnormBlock : vk::Format::eR8G8B8A8Unorm;
            expect(texture && texture->format() == wanted, std::format("a file in {}: {} on the GPU", name, vk::to_string(wanted)));
            const Pixels normals = ktx2_of(pictures.normal, kind), arms = ktx2_of(pictures.arm, kind);
            const Pixels drawing = drawn<Api::vulkan>(scene(0.0F), { .color = { file }, .normal = { normals }, .arm = { arms } }, pbr::usual_samples);
            keep(drawing, std::format("ktx2-{}-vulkan", name));
            // Better files are nearer to the pixels: ASTC 8x8 is the one that loses the most
            const double away = differing(flat, drawing);
            expect(away < (kind == Kind::astc ? 0.35 : 0.05), std::format("{} on Vulkan gives nearly the pixels' picture ({:.2f}% differs)", name, away * 100));
        }
    }
#endif

    // What can't be: an error, and no crash
    {
        const Egl egl{ Api::opengles };
        pbr::Device<Api::opengles> device;
        const auto fine = pbr::Canvas<Api::opengles>::create(device, 8, 8, 64);
        expect(!fine && fine.error().message.starts_with("64 samples"), "more samples than the GPU has: refused");
        const auto nothing = pbr::Mesh<Api::opengles>::create(device, {});
        expect(!nothing, "a mesh with nothing in it: refused");
        const auto junk = pbr::Material<Api::opengles>::create(device, { .color = { pictures.color }, .normal = {}, .arm = {} });
        expect(!junk && junk.error().message.starts_with("its color"), "bytes that are no KTX2 file: refused, and it says which");
    }

    if (vulkan)
    {
        const auto stats = vkl::debug::stats();
        expect(stats.errors == 0, std::format("Vulkan's validation has nothing to say ({} errors)", stats.errors));
        vkl::global::shutdown();
    }
    vkl::println("\n{} failure(s)", failures);
    return failures == 0 ? 0 : 1;
}
