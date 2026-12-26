// vkg end to end on a real GLES 3.2 context (Mesa's llvmpipe here, the Adreno on the phone):
// the same starter GLSL as the Vulkan tests is translated by vkc (BuildDesc::gles), then
//   compute: 1000 values doubled, and multiplied by a push constant;
//   graphics: the starter triangle into an FBO, read back through a PBO + fence, pixels checked
//             with the same expectations as on Vulkan (the picture isn't flipped);
//   video:   an external texture (samplerExternalOES) fed by an EGLImage, as MediaCodec does;
//   errors:  unknown name, missing binding, 2D texture on an external sampler, wrong stage;
//   compressed: an ASTC 4x4 block and an RGBA8 mip pyramid sampled back, and the
//               levels the texture refuses (the thumbnails' path on the phone);
//   ktx2 (VKL_KTX): a UASTC file loaded with all its levels, upright as on Vulkan.
#include <vkc/vkc.hpp>
#include <vkg/vkg.hpp>
#include <vkl/log.hpp>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <vector>
#if VKL_KTX
#include <ktx.h>
#endif

namespace
{
    int failures = 0;

    void expect(bool ok, std::string_view what)
    {
        vkl::println("{} {}", ok ? "[PASS]" : "[FAIL]", what);
        if (!ok) ++failures;
    }

    template <typename T, typename E>
    auto ok(const std::expected<T, E>& result) -> bool
    {
        if (!result) vkl::println("{}", result.error().report());
        return result.has_value();
    }

    namespace fs = std::filesystem;

    /** A GLES 3.2 context with no window: what Qt's render thread has on the phone, minus the screen. */
    struct Egl
    {
        EGLDisplay display = EGL_NO_DISPLAY;
        EGLContext context = EGL_NO_CONTEXT;

        auto open() -> bool
        {
            const auto get_display = std::bit_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
            if (get_display == nullptr) return false;
            display = get_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
            if (eglInitialize(display, nullptr, nullptr) == EGL_FALSE || eglBindAPI(EGL_OPENGL_ES_API) == EGL_FALSE) return false;
            const std::array<EGLint, 5> attributes{ EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE };
            context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes.data());
            return context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context) == EGL_TRUE;
        }

        ~Egl()
        {
            if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
            if (display != EGL_NO_DISPLAY) eglTerminate(display);
        }
    };

    auto bytes_of(const std::vector<std::uint32_t>& values) -> std::span<const std::byte> { return std::as_bytes(std::span{ values }); }

    auto as_uints(const std::vector<std::byte>& bytes) -> std::vector<std::uint32_t>
    {
        std::vector<std::uint32_t> out(bytes.size() / 4);
        std::memcpy(out.data(), bytes.data(), out.size() * 4);
        return out;
    }

    /**
     * The color at a pixel given as on Vulkan (row 0 at the top). GL rows go
     * bottom-up, and vkc flips Y so the picture matches Vulkan's: Vulkan row y
     * is GL row height - 1 - y.
     */
    auto at(const std::vector<std::byte>& rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) -> std::array<int, 4>
    {
        const std::size_t i = (std::size_t{ height - 1 - y } * width + x) * 4;
        return { std::to_integer<int>(rgba[i]), std::to_integer<int>(rgba[i + 1]), std::to_integer<int>(rgba[i + 2]), std::to_integer<int>(rgba[i + 3]) };
    }

    auto close_to(std::array<int, 4> pixel, std::array<int, 4> expected) -> bool
    {
        for (std::size_t c = 0; c < 4; ++c)
            if (std::abs(pixel[c] - expected[c]) > 2) return false;
        return true;
    }

    void write(const fs::path& path, std::string_view text) { std::ofstream{ path, std::ios::trunc } << text; }

    /** For a step whose input failed: vkg objects have no empty state to default to. */
    template <typename T>
    auto skipped() -> vkg::Result<T>
    {
        return std::unexpected{ vkg::Error{ .kind = vkg::ErrorKind::WrongType, .message = "skipped: an earlier step failed" } };
    }
}

auto main() -> int
{
    // ── 0. the shaders, translated once (on the PC this is build time; the phone only gets .gles files) ──
    const fs::path dir = fs::temp_directory_path() / "vkl-gles-test";
    fs::remove_all(dir);
    if (!vkc::find(vkc::tool::glslang))
    {
        vkl::println("[SKIP] everything: no glslang to build the shaders");
        return 0;
    }
    using vkl::file::type;
    static_cast<void>(vkc::file<type::glsl>::create("double", dir));
    static_cast<void>(vkc::file<type::glsl>::create("triangle", dir, { .stage = vkc::Stage::vertex }));
    static_cast<void>(vkc::file<type::glsl>::create("triangle", dir, { .stage = vkc::Stage::fragment }));
    write(dir / "scale.comp.glsl", R"(#version 460
// Multiplies every value by a push constant
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) buffer Values { uint v[]; } values;
layout(push_constant) uniform Push { uint factor; } push;
void main()
{
    const uint i = gl_GlobalInvocationID.x;
    if (i < values.v.length()) values.v[i] *= push.factor;
}
)");
    write(dir / "video.frag.glsl", R"(#version 460
// The decoder's frame: a sampler2D for Vulkan, a samplerExternalOES on GLES
// vkg:external frame
layout(set = 0, binding = 1) uniform sampler2D frame;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 pixel;
void main() { pixel = texture(frame, uv); }
)");
    write(dir / "picture.frag.glsl", R"(#version 460
// An ordinary 2D texture (a thumbnail)
layout(set = 0, binding = 1) uniform sampler2D picture;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 pixel;
void main() { pixel = texture(picture, uv); }
)");
    write(dir / "lod.frag.glsl", R"(#version 460
// One mip level of a texture, picked by hand (the pyramid test)
layout(set = 0, binding = 1) uniform sampler2D picture;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 pixel;
void main() { pixel = textureLod(picture, uv, 2.0); }
)");
    auto built = vkc::build(dir, { .gles = true });
    expect(ok(built) && built->size() == 7, "vkc: 7 sources -> SPIR-V + GLSL ES 3.20");
    if (!built) return 1;
    const auto gles = [&dir](std::string_view source) { return vkc::gles_of(dir / "spv" / (std::string{ source } + ".spv")); };
    const auto text = [](const fs::path& p) { std::ifstream in{ p }; return std::string{ std::istreambuf_iterator<char>{ in }, {} }; };
    const std::string video_text = text(gles("video.frag.glsl"));
    expect(video_text.find("#extension GL_OES_EGL_image_external_essl3 : require") != std::string::npos
               && video_text.find("samplerExternalOES frame") != std::string::npos && video_text.find("// vkg binding frame external 1") != std::string::npos,
           "// vkg:external frame -> samplerExternalOES + the extension");
    expect(text(gles("double.comp.glsl")).find("#version 320 es") != std::string::npos, "output is GLSL ES 3.20");

    // ── 1. a GLES 3.2 context, and vkg loaded through its loader (Qt: QOpenGLContext::getProcAddress) ──
    Egl egl;
    if (!egl.open())
    {
        vkl::println("[SKIP] GLES runs: no EGL/GLES 3.2 context here");
        return failures == 0 ? 0 : 1;
    }
    expect(ok(vkg::init(eglGetProcAddress)), "vkg::init: every GL function found");

    {
        // ── 2. compute: double, then a push constant ──
        constexpr std::uint32_t    count = 1000;
        std::vector<std::uint32_t> values(count);
        std::iota(values.begin(), values.end(), 1U);
        auto buffer = vkg::Buffer::create({ .size = count * 4, .usage = vkg::Usage::storage, .data = bytes_of(values) });
        auto cs     = vkg::shader<vkg::Stage::compute>::load(gles("double.comp.glsl"));
        expect(ok(cs) && cs->bindings().size() == 1 && cs->bindings()[0].name == "values" && cs->reflection().local_size[0] == 64,
               "shader<compute>: \"values\" and workgroup 64 from the vkg header");
        expect(cs && cs->data()->source.starts_with("#version"), "the driver gets the text from its #version on (ANGLE wants it on the first line)");
        auto doubling = cs ? vkg::pipeline<vkg::kind::compute>::create({ .shader = *cs }) : skipped<vkg::pipeline<vkg::kind::compute>>();
        if (ok(buffer) && ok(doubling))
        {
            auto ran     = vkg::use(*doubling).bind("values", *buffer).dispatch((count + 63) / 64);
            auto doubled = as_uints(buffer->read());
            bool right   = ran.has_value();
            for (std::uint32_t i = 0; i < count && right; ++i) right = doubled[i] == (i + 1) * 2;
            expect(right, "compute: 1000 values doubled (same GLSL as on Vulkan)");

            auto scale = vkg::shader<vkg::Stage::compute>::load(gles("scale.comp.glsl"));
            auto scaling = scale ? vkg::pipeline<vkg::kind::compute>::create({ .shader = *scale }) : skipped<vkg::pipeline<vkg::kind::compute>>();
            if (ok(scaling))
            {
                const std::uint32_t factor = 5;
                auto again  = vkg::use(*scaling).bind("values", *buffer).push(factor).dispatch((count + 63) / 64);
                auto scaled = as_uints(buffer->read());
                right       = again.has_value();
                for (std::uint32_t i = 0; i < count && right; ++i) right = scaled[i] == (i + 1) * 10;
                expect(right, "push constant (a UBO on GLES, offsets checked at link): values x5");
                auto forgot = vkg::use(*scaling).bind("values", *buffer).dispatch(1);
                expect(!forgot, "push constants never pushed: refused");
            }

            auto unknown = vkg::use(*doubling).bind("valeus", *buffer).dispatch(1);
            expect(!unknown && unknown.error().message.find("\"values\" (storage buffer at 0)") != std::string::npos, "unknown name: lists what exists");
            auto missing = vkg::use(*doubling).dispatch(1);
            expect(!missing && missing.error().message.find("never bound") != std::string::npos, "binding left out: refused");
        }
        auto wrong_stage = vkg::shader<vkg::Stage::vertex>::load(gles("double.comp.glsl"));
        expect(!wrong_stage && wrong_stage.error().kind == vkg::ErrorKind::WrongType, "a compute shader asked as vertex: WrongType");

        // ── 3. graphics: the starter triangle into a 64x64 FBO, read back without stalling ──
        constexpr std::uint32_t size = 64;
        auto vs = vkg::shader<vkg::Stage::vertex>::load(gles("triangle.vert.glsl"));
        auto fs = vkg::shader<vkg::Stage::fragment>::load(gles("triangle.frag.glsl"));
        auto color  = vkg::Texture::create({ .width = size, .height = size });
        auto target = color ? vkg::Target::create(*color) : skipped<vkg::Target>();
        auto draw   = vs && fs ? vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *vs, .fragment = *fs }) : skipped<vkg::pipeline<vkg::kind::graphics>>();
        if (ok(vs) && ok(fs) && ok(target) && ok(draw))
        {
            auto drawn    = vkg::use(*draw).into(*target).draw(3);
            auto readback = vkg::Readback::start(*target, 0, 0, size, size);
            expect(ok(drawn) && ok(readback), "graphics: drawn into the FBO, readback started (PBO + fence)");
            if (readback)
            {
                int polls = 0;
                while (!readback->ready() && polls < 1000) ++polls;   // a frame later, in the app
                const auto pixels = readback->pixels();
                // Fragment = (uv, 0.5, 1) with uv = pixel center / 64, rows counted from the top as on Vulkan
                const auto channel = [](std::uint32_t p) { return static_cast<int>((static_cast<float>(p) + 0.5F) / 64.0F * 255.0F + 0.5F); };
                bool right = true;
                for (const auto& [x, y] : { std::pair{ 16U, 48U }, std::pair{ 0U, 0U }, std::pair{ 63U, 63U } })
                {
                    const auto p = at(pixels, size, size, x, y);
                    if (!close_to(p, { channel(x), channel(y), 128, 255 }))
                    {
                        vkl::println("       ({}, {}) = {} {} {} {}, expected {} {} 128 255", x, y, p[0], p[1], p[2], p[3], channel(x), channel(y));
                        right = false;
                    }
                }
                expect(right, "graphics: the same pixels as the Vulkan test (picture not flipped)");
            }

            // ── 4. video: an EGLImage-backed external texture, the way MediaCodec frames arrive ──
            const auto image_target = std::bit_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
            const auto create_image = std::bit_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
            const auto destroy_image = std::bit_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
            const auto gen_textures = std::bit_cast<PFNGLGENTEXTURESPROC>(eglGetProcAddress("glGenTextures"));
            const auto bind_texture = std::bit_cast<PFNGLBINDTEXTUREPROC>(eglGetProcAddress("glBindTexture"));
            const auto delete_textures = std::bit_cast<PFNGLDELETETEXTURESPROC>(eglGetProcAddress("glDeleteTextures"));
            // The "decoded frame": left half red, right half blue
            std::vector<std::byte> frame_pixels(std::size_t{ size } * size * 4);
            for (std::uint32_t y = 0; y < size; ++y)
                for (std::uint32_t x = 0; x < size; ++x)
                {
                    const std::size_t i = (std::size_t{ y } * size + x) * 4;
                    frame_pixels[i]     = std::byte{ x < size / 2 ? std::uint8_t{ 255 } : std::uint8_t{ 0 } };
                    frame_pixels[i + 2] = std::byte{ x < size / 2 ? std::uint8_t{ 0 } : std::uint8_t{ 255 } };
                    frame_pixels[i + 3] = std::byte{ 255 };
                }
            auto source = vkg::Texture::create({ .width = size, .height = size, .pixels = frame_pixels });
            EGLImageKHR image = EGL_NO_IMAGE_KHR;
            GLuint      external_id = 0;
            if (source && image_target && create_image)
            {
                // EGLClientBuffer is a pointer; EGL_GL_TEXTURE_2D_KHR wants the texture name in it
                image = create_image(egl.display, egl.context, EGL_GL_TEXTURE_2D_KHR, std::bit_cast<EGLClientBuffer>(std::uintptr_t{ source->id() }), nullptr);
                gen_textures(1, &external_id);
                bind_texture(GL_TEXTURE_EXTERNAL_OES, external_id);
                image_target(GL_TEXTURE_EXTERNAL_OES, image);
            }
            expect(image != EGL_NO_IMAGE_KHR, "EGLImage from a texture, bound to GL_TEXTURE_EXTERNAL_OES (the MediaCodec path)");

            auto video_fs = vkg::shader<vkg::Stage::fragment>::load(gles("video.frag.glsl"));
            auto video    = video_fs ? vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *vs, .fragment = *video_fs }) : skipped<vkg::pipeline<vkg::kind::graphics>>();
            if (ok(video) && image != EGL_NO_IMAGE_KHR)
            {
                const vkg::Texture external = vkg::Texture::adopt_external(external_id, size, size);
                auto shown = vkg::use(*video).bind("frame", external).into(*target).draw(3);
                auto back  = vkg::Readback::start(*target, 0, 0, size, size);
                if (ok(shown) && ok(back))
                {
                    const auto pixels = back->pixels();
                    expect(close_to(at(pixels, size, size, 16, 32), { 255, 0, 0, 255 }) && close_to(at(pixels, size, size, 48, 32), { 0, 0, 255, 255 }),
                           "video: samplerExternalOES shows the frame (left red, right blue)");
                }
                auto wrong = vkg::use(*video).bind("frame", *source).into(*target).draw(3);
                expect(!wrong && wrong.error().message.find("external") != std::string::npos, "a 2D texture on the external sampler: refused");
            }

            auto picture_fs = vkg::shader<vkg::Stage::fragment>::load(gles("picture.frag.glsl"));
            auto picture    = picture_fs ? vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *vs, .fragment = *picture_fs }) : skipped<vkg::pipeline<vkg::kind::graphics>>();
            if (ok(picture) && source)
            {
                auto shown = vkg::use(*picture).bind("picture", *source).into(*target).draw(3);
                auto back  = vkg::Readback::start(*target, 0, 0, size, size);
                if (ok(shown) && ok(back))
                {
                    const auto pixels = back->pixels();
                    expect(close_to(at(pixels, size, size, 16, 32), { 255, 0, 0, 255 }) && close_to(at(pixels, size, size, 48, 32), { 0, 0, 255, 255 }),
                           "2D texture (thumbnail path): same picture");
                }
            }
            if (image != EGL_NO_IMAGE_KHR) destroy_image(egl.display, image);
            if (external_id != 0) delete_textures(1, &external_id);
        }

        // ── 5. compressed and mipmapped textures (the thumbnails: ASTC 4x4 with mip levels) ──
        auto plain_fs = vkg::shader<vkg::Stage::fragment>::load(gles("picture.frag.glsl"));
        auto lod_fs   = vkg::shader<vkg::Stage::fragment>::load(gles("lod.frag.glsl"));
        auto plain    = vs && plain_fs ? vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *vs, .fragment = *plain_fs }) : skipped<vkg::pipeline<vkg::kind::graphics>>();
        auto lod      = vs && lod_fs ? vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *vs, .fragment = *lod_fs }) : skipped<vkg::pipeline<vkg::kind::graphics>>();
        /** Draws texture through program into a side x side target; true when every pixel is colour (within 1). */
        const auto every_pixel = [](const vkg::pipeline<vkg::kind::graphics>& program, const vkg::Texture& texture, std::uint32_t side, std::array<int, 4> colour) -> bool {
            auto into   = vkg::Texture::create({ .width = side, .height = side });
            auto canvas = into ? vkg::Target::create(*into) : skipped<vkg::Target>();
            if (!ok(canvas)) return false;
            auto shown = vkg::use(program).bind("picture", texture).into(*canvas).draw(3);
            auto back  = shown ? vkg::Readback::start(*canvas, 0, 0, side, side) : skipped<vkg::Readback>();
            if (!ok(shown) || !ok(back)) return false;
            const auto pixels = back->pixels();
            for (std::uint32_t y = 0; y < side; ++y)
                for (std::uint32_t x = 0; x < side; ++x)
                {
                    const auto p = at(pixels, side, side, x, y);
                    for (std::size_t c = 0; c < 4; ++c)
                        if (std::abs(p[c] - colour[c]) > 1)
                        {
                            vkl::println("       ({}, {}) = {} {} {} {}, expected {} {} {} {}", x, y, p[0], p[1], p[2], p[3], colour[0], colour[1], colour[2], colour[3]);
                            return false;
                        }
                }
            return true;
        };

        // ── 4b. Slang: one file with five entry points, each a GLES text of its own ──
        if (!vkc::find(vkc::tool::slangc)) vkl::println("[SKIP] Slang (no slangc)");
        else
        {
            const fs::path slang = dir / "slang";
            fs::create_directories(slang);
            write(slang / "all.slang", R"(// vkg:external frame
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> values;
[[vk::binding(1, 0)]] Texture2D<float4>        picture;
[[vk::binding(2, 0)]] SamplerState             smooth;
[[vk::binding(3, 0)]] Sampler2D                frame;

struct Varyings
{
    float4 position : SV_Position;
    float2 uv;
};

[shader("vertex")]
Varyings vertexMain(uint id : SV_VulkanVertexID)
{
    Varyings o;
    o.uv       = float2((id << 1) & 2, id & 2);
    o.position = float4(o.uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

[shader("fragment")] float4 gradient(Varyings i) : SV_Target { return float4(i.uv, 0.5, 1.0); }
[shader("fragment")] float4 textured(Varyings i) : SV_Target { return picture.Sample(smooth, i.uv); }
[shader("fragment")] float4 video(Varyings i) : SV_Target { return frame.Sample(i.uv); }

[shader("compute")] [numthreads(64, 1, 1)]
void scaled(uint3 id : SV_DispatchThreadID, uniform uint factor)
{
    uint count, stride;
    values.GetDimensions(count, stride);
    if (id.x < count) values[id.x] *= factor;
}
)");
            const auto     one     = vkc::build(slang, { .gles = true });
            const fs::path spv     = slang / "spv" / "all.slang.spv";
            const auto     file    = [&spv](std::string_view entry) { return vkc::gles_of(spv, entry); };
            const auto     texts   = { "vertexMain", "gradient", "textured", "video", "scaled" };
            expect(ok(one) && std::ranges::all_of(texts, [&](const char* entry) { return fs::exists(file(entry)); }) && !fs::exists(vkc::gles_of(spv)),
                   "Slang: five entry points, five .gles, named after them");
            expect(text(file("video")).contains("samplerExternalOES frame") && !text(file("textured")).contains("OES"),
                   "Slang: // vkg:external reaches the entry point that uses it, and only that one");

            auto slang_vs = vkg::shader<vkg::Stage::vertex>::load(file("vertexMain"));
            auto gradient = vkg::shader<vkg::Stage::fragment>::load(file("gradient"));
            auto textured = vkg::shader<vkg::Stage::fragment>::load(file("textured"));
            expect(ok(slang_vs) && ok(gradient) && ok(textured) && slang_vs->bindings().empty() && gradient->bindings().empty()
                       && textured->bindings().size() == 1 && textured->bindings()[0].name == "picture",
                   "Slang: each text declares only what its entry point uses");
            auto painted = slang_vs && textured ? vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *slang_vs, .fragment = *textured })
                                                : skipped<vkg::pipeline<vkg::kind::graphics>>();
            const std::vector<std::uint32_t> orange(4, 0xFF0A78FA);   // 250, 120, 10, 255 in memory order
            auto swatch = vkg::Texture::create({ .width = 2, .height = 2, .pixels = bytes_of(orange) });
            expect(ok(painted) && ok(swatch) && every_pixel(*painted, *swatch, 8, { 250, 120, 10, 255 }),
                   "Slang: Texture2D + SamplerState, joined for GLES, sampled by the texture's name");

            auto scaled  = vkg::shader<vkg::Stage::compute>::load(file("scaled"));
            auto program = scaled ? vkg::pipeline<vkg::kind::compute>::create({ .shader = *scaled }) : skipped<vkg::pipeline<vkg::kind::compute>>();
            const std::vector<std::uint32_t> before{ 1, 2, 3, 4 };
            auto numbers = vkg::Buffer::create({ .size = 16, .usage = vkg::Usage::storage, .data = bytes_of(before) });
            const std::uint32_t factor = 7;
            const bool ran = ok(program) && ok(numbers) && ok(vkg::use(*program).bind("values", *numbers).push(factor).dispatch(1));
            expect(ran && as_uints(numbers->read()) == std::vector<std::uint32_t>{ 7, 14, 21, 28 }, "Slang: compute with a uniform parameter, pushed");

            expect(vkc::build(slang, { .gles = true }).transform([](const auto& b) { return !b[0].compiled; }).value_or(false), "Slang: again, nothing to do");
            fs::remove(file("video"));
            expect(vkc::build(slang, { .gles = true }).transform([](const auto& b) { return b[0].compiled; }).value_or(false) && fs::exists(file("video")),
                   "Slang: one text missing, built again");
            const auto older = vkc::build(slang, { .gles = true, .gles_version = 310 });
            expect(older && (*older)[0].compiled && text(file("vertexMain")).contains("#version 310 es"), "Slang: asked for GLSL ES 3.10, built again as that");
            expect(vkc::clean(slang).has_value() && !fs::exists(slang / "spv"), "Slang: clean leaves no .gles behind");

            write(slang / "all.slang", "[shader(\"vertex\")] float4 main(uint id : SV_VertexID) : SV_Position { return float4(id); }\n");
            const auto es = vkc::build(slang, { .gles = true });
            expect(!es && es.error().message.contains("SV_VulkanVertexID"), "Slang: SV_VertexID has no GLES form, and the error says what to write");
        }

        // astc_void_extent_block_samples_its_colour: one ASTC "void-extent" block, written by hand.
        // Bytes 0-7 say "LDR void extent, the whole block" (0x1FC, then all coordinates 1);
        // bytes 8-15 are R, G, B, A as UNORM16 little-endian: 0xFFFF, 0x0000, 0x8080, 0xFFFF = (255, 0, 128, 255).
        if (!vkg::supports(vkg::Format::astc_4x4))
            vkl::println("[SKIP] astc: no GL_KHR_texture_compression_astc_ldr");
        else if (ok(plain))
        {
            constexpr std::array<std::uint8_t, 16> block{ 0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,   //
                                                          0xFF, 0xFF, 0x00, 0x00, 0x80, 0x80, 0xFF, 0xFF };
            const std::array levels{ vkg::Level{ .width = 4, .height = 4, .bytes = std::as_bytes(std::span{ block }) } };
            auto astc = vkg::Texture::create({ .format = vkg::Format::astc_4x4, .levels = levels });
            expect(ok(astc) && every_pixel(*plain, *astc, 4, { 255, 0, 128, 255 }), "astc 4x4: a void-extent block samples its colour");
            // The same block, for 64 pixels
            const std::array wide{ vkg::Level{ .width = 8, .height = 8, .bytes = std::as_bytes(std::span{ block }) } };
            auto astc8 = vkg::Texture::create({ .format = vkg::Format::astc_8x8, .levels = wide });
            expect(ok(astc8) && every_pixel(*plain, *astc8, 8, { 255, 0, 128, 255 }), "astc 8x8: a void-extent block samples its colour");
        }

        // rgba8_mip_levels_upload: an 8x8 RGBA8 pyramid, one colour per level; level 2 (2x2) is blue.
        if (ok(lod))
        {
            const auto filled = [](std::uint32_t side, std::array<std::uint8_t, 4> colour) {
                std::vector<std::byte> out(std::size_t{ side } * side * 4);
                for (std::size_t i = 0; i < out.size(); ++i) out[i] = std::byte{ colour[i % 4] };
                return out;
            };
            const auto red = filled(8, { 255, 0, 0, 255 }), green = filled(4, { 0, 255, 0, 255 });
            const auto blue = filled(2, { 0, 0, 255, 255 }), white = filled(1, { 255, 255, 255, 255 });
            const std::array levels{ vkg::Level{ .width = 8, .height = 8, .bytes = red }, vkg::Level{ .width = 4, .height = 4, .bytes = green },
                                     vkg::Level{ .width = 2, .height = 2, .bytes = blue }, vkg::Level{ .width = 1, .height = 1, .bytes = white } };
            auto pyramid = vkg::Texture::create({ .levels = levels });
            expect(ok(pyramid) && pyramid->width() == 8 && pyramid->height() == 8 && every_pixel(*lod, *pyramid, 2, { 0, 0, 255, 255 }),
                   "rgba8 mip levels: textureLod 2 reads the third level");
        }

        // level_with_wrong_byte_count_is_refused: ASTC 8x8 is 2x2 blocks of 16 bytes = 64, not 16.
        {
            const std::array<std::byte, 16> sixteen{};
            const std::array levels{ vkg::Level{ .width = 8, .height = 8, .bytes = sixteen } };
            auto wrong = vkg::Texture::create({ .format = vkg::Format::astc_4x4, .levels = levels });
            expect(!wrong && wrong.error().kind == vkg::ErrorKind::WrongType && wrong.error().message.find("64") != std::string::npos,
                   "a level with the wrong byte count: refused before GL");
        }

        // An 8x8 block is the whole 8x8 level: 16 bytes, not 4x4's 64.
        {
            const std::array<std::byte, 64> four_blocks{};
            const std::array levels{ vkg::Level{ .width = 8, .height = 8, .bytes = four_blocks } };
            auto wrong = vkg::Texture::create({ .format = vkg::Format::astc_8x8, .levels = levels });
            expect(!wrong && wrong.error().message.contains("ASTC 8x8 wants 16"), "astc 8x8: 4x4's bytes are refused");
        }

        // level_not_half_of_previous_is_refused: after 8x8 comes 4x4, not 3x3.
        {
            const std::vector<std::byte> eight(8 * 8 * 4), three(3 * 3 * 4);
            const std::array levels{ vkg::Level{ .width = 8, .height = 8, .bytes = eight }, vkg::Level{ .width = 3, .height = 3, .bytes = three } };
            auto wrong = vkg::Texture::create({ .levels = levels });
            expect(!wrong && wrong.error().kind == vkg::ErrorKind::WrongType && wrong.error().message.find("4x4") != std::string::npos,
                   "a level that isn't half the one before: refused");
        }

#if VKL_KTX
        // ── 6. KTX2 files (the thumbnails' files): UASTC transcoded to what this GL samples ──
        if (ok(plain))
        {
            // An 8x8 picture, top half red and bottom half blue, rows from the top as in any picture
            // file; its pyramid down to 1x1, encoded to UASTC by the libktx itself.
            ktxTextureCreateInfo info{};
            info.vkFormat      = 37;   // VK_FORMAT_R8G8B8A8_UNORM
            info.baseWidth     = 8;
            info.baseHeight    = 8;
            info.baseDepth     = 1;
            info.numDimensions = 2;
            info.numLevels     = 4;
            info.numLayers     = 1;
            info.numFaces      = 1;
            ktxTexture2* made  = nullptr;
            bool         made_ok = ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &made) == KTX_SUCCESS;
            for (std::uint32_t level = 0, side = 8; made_ok && level < 4; ++level, side /= 2)
            {
                std::vector<std::uint8_t> rgba(std::size_t{ side } * side * 4);
                for (std::uint32_t y = 0; y < side; ++y)
                    for (std::uint32_t x = 0; x < side; ++x)
                    {
                        const std::size_t i = (std::size_t{ y } * side + x) * 4;
                        const bool        top = side == 1 || y < side / 2;
                        rgba[i] = top ? 255 : 0, rgba[i + 2] = top ? 0 : 255, rgba[i + 3] = 255;
                    }
                made_ok = ktxTexture_SetImageFromMemory(ktxTexture(made), level, 0, 0, rgba.data(), rgba.size()) == KTX_SUCCESS;
            }
            ktxBasisParams params{};
            params.structSize = sizeof(params);
            params.uastc      = KTX_TRUE;
            ktx_uint8_t* file  = nullptr;
            ktx_size_t   bytes = 0;
            made_ok = made_ok && ktxTexture2_CompressBasisEx(made, &params) == KTX_SUCCESS
                 && ktxTexture_WriteToMemory(ktxTexture(made), &file, &bytes) == KTX_SUCCESS;
            if (made != nullptr) ktxTexture2_Destroy(made);
            expect(made_ok, "ktx2: an 8x8 UASTC file with 4 levels, made by the libktx");
            if (made_ok)
            {
                const auto loaded = vkg::Texture::from_ktx2(std::as_bytes(std::span{ file, bytes }));
                expect(ok(loaded) && loaded->width() == 8 && loaded->height() == 8 && loaded->levels() == 4,
                       "ktx2: loaded as an 8x8 texture with its 4 levels");
                if (loaded)
                {
                    auto canvas = vkg::Texture::create({ .width = 8, .height = 8 });
                    auto board = canvas ? vkg::Target::create(*canvas) : skipped<vkg::Target>();
                    auto shown  = board ? vkg::use(*plain).bind("picture", *loaded).into(*board).draw(3) : skipped<void>();
                    auto back   = shown ? vkg::Readback::start(*board, 0, 0, 8, 8) : skipped<vkg::Readback>();
                    if (ok(back))
                    {
                        const auto pixels = back->pixels();
                        const auto near   = [](std::array<int, 4> p, std::array<int, 4> want) {
                            for (std::size_t c = 0; c < 4; ++c)
                                if (std::abs(p[c] - want[c]) > 12) return false;
                            return true;
                        };
                        // Picture row 1 is red, row 6 blue: upright, as the same file is on Vulkan
                        expect(near(at(pixels, 8, 8, 4, 1), { 255, 0, 0, 255 }) && near(at(pixels, 8, 8, 4, 6), { 0, 0, 255, 255 }),
                               "ktx2: drawn upright (top red, bottom blue)");
                    }
                }
                std::free(file);   // the libktx's malloc
            }
            // The same picture's file in ASTC 8x8, one block a level: sent as it is, or decoded where this GL has no ASTC
            info.vkFormat = 37;
            made    = nullptr;
            made_ok = ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &made) == KTX_SUCCESS;
            const std::vector<std::uint8_t> pink = [] {
                std::vector<std::uint8_t> out(8 * 8 * 4);
                for (std::size_t i = 0; i < out.size(); ++i) out[i] = std::array<std::uint8_t, 4>{ 240, 80, 160, 255 }[i % 4];
                return out;
            }();
            for (std::uint32_t level = 0, side = 8; made_ok && level < 4; ++level, side /= 2)
                made_ok = ktxTexture_SetImageFromMemory(ktxTexture(made), level, 0, 0, pink.data(), std::size_t{ side } * side * 4) == KTX_SUCCESS;
            ktxAstcParams blocks{};
            blocks.structSize     = sizeof(blocks);
            blocks.threadCount    = 1;
            blocks.blockDimension = KTX_PACK_ASTC_BLOCK_DIMENSION_8x8;
            blocks.mode           = KTX_PACK_ASTC_ENCODER_MODE_LDR;
            file                  = nullptr;
            made_ok = made_ok && ktxTexture2_CompressAstcEx(made, &blocks) == KTX_SUCCESS && ktxTexture2_DeflateZstd(made, 3) == KTX_SUCCESS
                 && ktxTexture_WriteToMemory(ktxTexture(made), &file, &bytes) == KTX_SUCCESS;
            if (made != nullptr) ktxTexture2_Destroy(made);
            expect(made_ok, "ktx2: an 8x8 file in ASTC 8x8 with 4 levels, made by the libktx");
            if (made_ok)
            {
                const auto loaded = vkg::Texture::from_ktx2(std::as_bytes(std::span{ file, bytes }));
                expect(ok(loaded) && loaded->levels() == 4 && every_pixel(*plain, *loaded, 8, { 240, 80, 160, 255 }),
                       vkg::supports(vkg::Format::astc_8x8) ? "ktx2: ASTC 8x8 sampled as it is" : "ktx2: ASTC 8x8 decoded, this GL samples none");
                std::free(file);
            }

            // Half floats: 0.25, 0.5, 4 and 1. What is brighter than white is cut by the RGBA8 it is drawn into
            const std::vector<std::uint16_t> bright = [] {
                std::vector<std::uint16_t> out(4 * 4 * 4);
                for (std::size_t i = 0; i < out.size(); ++i) out[i] = std::array<std::uint16_t, 4>{ 0x3400, 0x3800, 0x4400, 0x3C00 }[i % 4];
                return out;
            }();
            info.vkFormat   = 97;   // VK_FORMAT_R16G16B16A16_SFLOAT
            info.baseWidth  = 4;
            info.baseHeight = 4;
            info.numLevels  = 1;
            made            = nullptr;
            file            = nullptr;
            made_ok = ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &made) == KTX_SUCCESS
                 && ktxTexture_SetImageFromMemory(ktxTexture(made), 0, 0, 0, std::bit_cast<const ktx_uint8_t*>(bright.data()), bright.size() * 2) == KTX_SUCCESS
                 && ktxTexture2_DeflateZstd(made, 3) == KTX_SUCCESS && ktxTexture_WriteToMemory(ktxTexture(made), &file, &bytes) == KTX_SUCCESS;
            if (made != nullptr) ktxTexture2_Destroy(made);
            expect(made_ok, "ktx2: a 4x4 file in half floats, made by the libktx");
            if (made_ok)
            {
                const auto loaded = vkg::Texture::from_ktx2(std::as_bytes(std::span{ file, bytes }));
                expect(ok(loaded) && loaded->levels() == 1 && every_pixel(*plain, *loaded, 8, { 64, 128, 255, 255 }), "ktx2: half floats sampled as they are");
                std::free(file);
            }

            const std::array<std::byte, 64> junk{};
            auto refused = vkg::Texture::from_ktx2(junk);
            expect(!refused && refused.error().kind == vkg::ErrorKind::WrongType, "ktx2: bytes that aren't KTX2 are refused");
        }
#endif
    }   // every vkg object goes while the context is still current

    vkl::println("\n{} failure(s)", failures);
    return failures == 0 ? 0 : 1;
}
