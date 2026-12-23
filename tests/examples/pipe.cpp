// vkshd + vkpipe end to end, on the GPU:
//   compute: pipeline and shader objects both double 1000 values, bound by name;
//   graphics: pipeline and shader objects both draw the full-screen triangle into
//   an offscreen image, and the pixels are read back and checked;
//   hot reload (*2 -> *3, then a broken edit that keeps the old code), the disk
//   cache, and the errors (wrong stage, unknown name, missing binding);
//   Slang: a whole pipeline in one file, entry points by name, imports, a
//   ParameterBlock with a texture and a sampler, push constants.
#include <vkpipe/vkpipe.hpp>
#include <vkl/cmd.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <numeric>
#include <string>
#include <vector>

namespace
{
    int failures = 0;

    void expect(bool ok, std::string_view what)
    {
        vkl::println("{} {}", ok ? "[PASS]" : "[FAIL]", what);
        if (!ok) ++failures;
    }

    template <typename T>
    auto ok(const vkc::Result<T>& result) -> bool
    {
        if (!result) vkl::println("{}", result.error().report());
        return result.has_value();
    }

    namespace fs = std::filesystem;
    using vkc::Stage;
    using vkl::Layout;
    using vkl::file::type;
    constexpr std::uint32_t count = 1000;

    auto make_values() -> vkl::ref_ptr<vkl::GpuBuffer>
    {
        auto buffer = vkl::global::alloc->create_buffer({ .size = count * sizeof(std::uint32_t), .usage = vkl::BufferUsage::eStorageBuffer,
                                                          .memory = vke::Memory::Readback, .name = "pipe test values" });
        if (!buffer) return {};
        std::vector<std::uint32_t> values(count);
        std::iota(values.begin(), values.end(), 1U);
        std::memcpy((*buffer)->mapped().data(), values.data(), values.size() * sizeof(std::uint32_t));
        return std::move(*buffer);
    }

    /** Every value multiplied by 'factor'? */
    auto multiplied(const vkl::GpuBuffer& buffer, std::uint32_t factor) -> bool
    {
        std::vector<std::uint32_t> result(count);
        std::memcpy(result.data(), buffer.mapped().data(), result.size() * sizeof(std::uint32_t));
        for (std::uint32_t i = 0; i < count; ++i)
            if (result[i] != (i + 1) * factor) return false;
        return true;
    }

    /** Records one dispatch of 'what' (a pipeline or shader objects) over a fresh buffer; returns the factor seen. */
    template <typename Program>
    auto run_compute(const Program& what, std::uint32_t factor) -> bool
    {
        auto buffer = make_values();
        vkl::CmdBuffer cmd;
        auto recorded = vkpipe::use(cmd, what).bind("values", buffer).dispatch((count + 63) / 64);
        if (!ok(recorded)) return false;
        cmd.to_host();
        return std::move(cmd).run().has_value() && multiplied(*buffer, factor);
    }

    constexpr vk::Extent2D canvas{ 64, 64 };

    /**
     * Draws three vertices into a 64x64 RGBA8 image and reads it back, empty
     * on failure. More than one sample draws into a multisampled image first,
     * resolved into the one read.
     */
    template <typename Program>
    auto drawn(const Program& what, vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1) -> std::vector<std::uint8_t>
    {
        const bool multisampled = samples != vk::SampleCountFlagBits::e1;
        auto image = vkl::global::alloc->create_image({ .extent = canvas, .format = vk::Format::eR8G8B8A8Unorm,
                                                        .usage  = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                                                        .name   = "pipe test target" });
        auto readback = vkl::global::alloc->create_buffer({ .size = canvas.width * canvas.height * 4, .usage = vkl::BufferUsage::eTransferDst,
                                                            .memory = vke::Memory::Readback, .name = "pipe test pixels" });
        auto many = vkl::global::alloc->create_image({ .extent = canvas, .format = vk::Format::eR8G8B8A8Unorm,
                                                       .usage  = vk::ImageUsageFlagBits::eColorAttachment, .samples = samples,
                                                       .name   = "pipe test samples" });
        if (!image || !readback || !many) return {};
        const vk::Device device = vkl::global::gpu->device();
        const auto view_of = [device](const vkl::GpuImage& of) {
            return device.createImageViewUnique(vk::ImageViewCreateInfo{ {}, of.image(), vk::ImageViewType::e2D,
                                                                          vk::Format::eR8G8B8A8Unorm, {}, vkl::color_range }).value;
        };
        const auto view      = view_of(**image);
        const auto many_view = view_of(**many);
        if (!view || !many_view) return {};

        vkl::CmdBuffer cmd;
        cmd.use((*image)->state(), vke::Use::ColorTarget);
        if (multisampled) cmd.use((*many)->state(), vke::Use::ColorTarget);
        {
            const auto scope = cmd.render({ .view = multisampled ? *many_view : *view, .extent = canvas,
                                            .clear   = vk::ClearColorValue{ 0.0F, 0.0F, 0.0F, 0.0F },
                                            .resolve = multisampled ? *view : vk::ImageView{} });
            if (!ok(vkpipe::use(cmd, what).viewport(canvas).draw(3))) return {};
        }
        cmd.use((*image)->state(), vke::Use::CopySrc);
        cmd.copyImageToBuffer((*image)->image(), Layout::eCopySrc, (*readback)->buffer(),
                              vk::BufferImageCopy{ 0, 0, 0, vkl::color_layer, { 0, 0, 0 }, { canvas.width, canvas.height, 1 } });
        cmd.to_host();
        if (!std::move(cmd).run()) return {};

        std::vector<std::uint8_t> pixels(canvas.width * canvas.height * 4);
        std::memcpy(pixels.data(), (*readback)->mapped().data(), pixels.size());
        return pixels;
    }

    /**
     * The starter triangle, which covers the whole image. Its fragment shader
     * writes (uv, 0.5, 1), uv = pixel center / 64, so every pixel's color is
     * known in advance.
     */
    template <typename Program>
    auto run_graphics(const Program& what) -> bool
    {
        const std::vector<std::uint8_t> pixels = drawn(what);
        if (pixels.empty()) return false;
        for (const auto& [x, y] : { std::pair{ 16U, 48U }, std::pair{ 0U, 0U }, std::pair{ 63U, 63U } })
        {
            const auto* p      = &pixels[(y * canvas.width + x) * 4];
            const auto  expect_channel = [](std::uint32_t pixel) { return static_cast<int>((static_cast<float>(pixel) + 0.5F) / 64.0F * 255.0F + 0.5F); };
            const bool  close  = std::abs(p[0] - expect_channel(x)) <= 2 && std::abs(p[1] - expect_channel(y)) <= 2 && std::abs(p[2] - 128) <= 2 && p[3] == 255;
            if (!close)
            {
                vkl::println("       pixel ({}, {}) = {} {} {} {}, expected about {} {} 128 255", x, y, p[0], p[1], p[2], p[3], expect_channel(x), expect_channel(y));
                return false;
            }
        }
        return true;
    }

    /** Pixels a shape covers in part: its edge, when more than one sample is taken. */
    auto half_covered(const std::vector<std::uint8_t>& pixels) -> int
    {
        int found = 0;
        for (std::size_t i = 3; i < pixels.size(); i += 4)   // alpha: 0 outside, 1 inside
            if (pixels[i] > 0 && pixels[i] < 255) ++found;
        return found;
    }

    auto read(const fs::path& path) -> std::string
    {
        std::ifstream in{ path };
        return std::string{ std::istreambuf_iterator<char>{ in }, {} };
    }

    /** Rewrites a source and moves its time forward: vkc sees a change even within the same second. */
    void edit(const fs::path& path, const std::string& text)
    {
        std::ofstream{ path, std::ios::trunc } << text;
        fs::last_write_time(path, fs::file_time_type::clock::now() + std::chrono::seconds{ 5 });
    }

    /** One .slang with both stages draws the triangle, through a pipeline and through shader objects. */
    void draws_from_one_file(const fs::path& source, std::string_view what)
    {
        auto vs = vkshd::shader<Stage::vertex>::compile(source);
        auto fs = vkshd::shader<Stage::fragment>::compile(source);
        expect(ok(vs) && ok(fs) && vs->file() == fs->file() && vs->entry() == "vertexMain" && fs->entry() == "fragmentMain",
               std::format("{}: vertex and fragment out of one .spv, by stage", what));
        if (!vs || !fs) return;
        auto draw = vkpipe::pipeline<vkpipe::kind::graphics>::create({ .vertex = *vs, .fragment = *fs, .colors = { vk::Format::eR8G8B8A8Unorm } });
        expect(ok(draw) && run_graphics(**draw), std::format("{}: graphics pipeline, every checked pixel right", what));
        if (!vkl::global::gpu->shader_objects()) return;
        auto objects = vkshd::Objects::graphics(*vs, *fs);
        expect(ok(objects) && run_graphics(**objects), std::format("{}: shader objects, the same pixels", what));
    }

    /** values * texel * factor: the texture and its sampler in a ParameterBlock, the factor pushed. */
    auto run_material(const vkpipe::pipeline<vkpipe::kind::compute>& program) -> bool
    {
        constexpr vk::Extent2D extent{ 4, 4 };
        auto image = vkl::global::alloc->create_image({ .extent = extent, .format = vk::Format::eR8G8B8A8Unorm,
                                                        .usage  = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                                                        .name   = "slang test texture" });
        if (!image) return false;
        const vk::Device device          = vkl::global::gpu->device();
        const auto [view_result, view]   = device.createImageViewUnique({ {}, (*image)->image(), vk::ImageViewType::e2D, vk::Format::eR8G8B8A8Unorm, {}, vkl::color_range });
        const auto [made, sampler]       = device.createSamplerUnique({});
        const auto buffer                = make_values();
        if (view_result != vk::Result::eSuccess || made != vk::Result::eSuccess || !buffer) return false;

        vkl::CmdBuffer cmd;
        cmd.use((*image)->state(), vke::Use::ClearDst);
        cmd.clearColorImage((*image)->image(), Layout::eCopyDst, vk::ClearColorValue{ 5.0F / 255.0F, 0.0F, 0.0F, 1.0F }, vkl::color_range);
        cmd.use((*image)->state(), vke::Use::ShaderRead);
        const std::uint32_t factor   = 3;
        auto                recorded = vkpipe::use(cmd, program)
                                           .bind("values", buffer)
                                           .bind("material.albedo", *view, Layout::eShaderRead)
                                           .bind("material.smooth", *sampler)
                                           .push(factor)
                                           .dispatch((count + 63) / 64);
        if (!ok(recorded)) return false;
        cmd.to_host();
        if (!std::move(cmd).run()) return false;

        vkl::CmdBuffer other;
        auto wrong = vkpipe::use(other, program).bind("values", *sampler).dispatch(1);
        return multiplied(*buffer, 15) && !wrong && wrong.error().message.contains("not a sampler");
    }

    void test_slang(const fs::path& dir)
    {
        // ── one file, the whole pipeline ──
        const auto starter = vkc::file<type::slang>::create("tri", dir, { .stage = Stage::vertex });
        expect(ok(starter) && !vkc::file<type::slang>::create("tri", dir, { .stage = Stage::fragment }),
               "Slang starter: vertex and fragment are the same file");
        draws_from_one_file(dir / "tri.slang", "Slang starter");

        // SV_VertexID is what everyone writes: slangc makes it VertexIndex - BaseVertex, which needs shaderDrawParameters
        std::string classic = read(dir / "tri.slang");
        classic.replace(classic.find("SV_VulkanVertexID"), std::string_view{ "SV_VulkanVertexID" }.size(), "SV_VertexID");
        edit(dir / "classic.slang", classic);
        draws_from_one_file(dir / "classic.slang", "SV_VertexID");

        // ── two compute shaders in a file: each with its own bindings, named in BuildDesc::entry ──
        edit(dir / "many.slang", R"([[vk::binding(0, 0)]] RWStructuredBuffer<uint> values;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> unrelated;

[shader("compute")] [numthreads(64, 1, 1)]
void twice(uint3 id : SV_DispatchThreadID)
{
    uint count, stride;
    values.GetDimensions(count, stride);
    if (id.x < count) values[id.x] *= 2;
}

[shader("compute")] [numthreads(8, 1, 1)]
void other(uint3 id : SV_DispatchThreadID) { unrelated[id.x] = values[id.x]; }
)");
        auto twice = vkshd::shader<Stage::compute>::compile(dir / "many.slang", { .entry = "twice" });
        auto other = vkshd::shader<Stage::compute>::compile(dir / "many.slang", { .entry = "other" });
        expect(ok(twice) && ok(other) && twice->bindings().size() == 1 && other->bindings().size() == 2,
               "two compute shaders in one .slang: each one lists only what it uses");
        expect(twice && other && twice->local_size()[0] == 64 && other->local_size()[0] == 8, "and has its own workgroup size");
        if (twice)
        {
            auto program = vkpipe::pipeline<vkpipe::kind::compute>::create({ .shader = *twice });
            expect(ok(program) && run_compute(**program, 2), "the one asked by name runs");
        }
        const auto refused = [&dir](std::string entry, std::string_view why) {
            const auto result = vkshd::shader<Stage::compute>::compile(dir / "many.slang", { .entry = std::move(entry) });
            return !result && result.error().kind == vkc::ErrorKind::WrongType && result.error().message.contains(why)
                && result.error().message.contains("twice (compute)");
        };
        expect(refused("main", "BuildDesc::entry"), "no name given and two that fit: the error lists them");
        expect(refused("thrice", "\"thrice\""), "a name that isn't there: the same");
        const auto no_vertex = vkshd::shader<Stage::vertex>::compile(dir / "many.slang");
        expect(!no_vertex && no_vertex.error().message.contains("no vertex shader"), "a stage it doesn't have: refused");

        // ── import: editing the module reloads the shader that imports it ──
        edit(dir / "math.slang", "module math;\n\npublic uint scaled(uint value) { return value * 2; }\n");
        edit(dir / "uses.slang", R"(import math;
RWStructuredBuffer<uint> values;

[shader("compute")] [numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint count, stride;
    values.GetDimensions(count, stride);
    if (id.x < count) values[id.x] = scaled(values[id.x]);
}
)");
        auto uses = vkshd::shader<Stage::compute>::compile(dir / "uses.slang");
        auto live = uses ? vkpipe::pipeline<vkpipe::kind::compute>::create({ .shader = *uses })
                         : vkc::Result<vkl::ref_ptr<vkpipe::pipeline<vkpipe::kind::compute>>>{ std::unexpected{ uses.error() } };
        expect(ok(live) && run_compute(**live, 2), "import: the module's function runs");
        edit(dir / "math.slang", "module math;\n\npublic uint scaled(uint value) { return value * 3; }\n");
        const auto report = vkpipe::reload_all();
        expect(report.errors.empty() && live && run_compute(**live, 3), "the imported file edited: hot reload sees it");

        // ── ParameterBlock, a sampler of its own, and a uniform parameter of the function (a push constant) ──
        edit(dir / "material.slang", R"(struct Material
{
    Texture2D<float4> albedo;
    SamplerState      smooth;
};
ParameterBlock<Material> material;
RWStructuredBuffer<uint> values;

[shader("compute")] [numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID, uniform uint factor)
{
    uint count, stride;
    values.GetDimensions(count, stride);
    float texel = material.albedo.SampleLevel(material.smooth, float2(0.5), 0).r;
    if (id.x < count) values[id.x] *= factor * uint(round(texel * 255.0));
}
)");
        auto material = vkshd::shader<Stage::compute>::compile(dir / "material.slang");
        if (ok(material))
        {
            for (const vkshd::Binding& b : material->bindings())
                vkl::println("       {} (set {}, binding {}, {})", b.name, b.set, b.binding, vk::to_string(b.type));
            auto program = vkpipe::pipeline<vkpipe::kind::compute>::create({ .shader = *material });
            expect(ok(program) && run_material(**program), "ParameterBlock: texture and sampler bound apart, the uniform parameter pushed");
        }
        else expect(false, "material.slang compiles");
    }
}

auto main() -> int
{
    if (!vkl::global::init(vkl::GpuFactory{}.app_name("vkpipe example"))) return 1;
    const fs::path dir = fs::temp_directory_path() / "vkl-pipe-test";
    fs::remove_all(dir);
    const bool glslang = vkc::find(vkc::tool::glslang).has_value();
    if (!glslang) vkl::println("[SKIP] GLSL sources (no glslang): only the hand-written SPIR-V runs");

    // ── 1. reflection: the shader knows its bindings, stage and workgroup ──
    std::optional<vkshd::shader<Stage::compute>> cs;
    if (glslang)
    {
        static_cast<void>(vkc::file<type::glsl>::create("double", dir));
        auto compiled = vkshd::shader<Stage::compute>::compile(dir / "double.comp.glsl");
        expect(ok(compiled), "compile: vkc builds, SPIRV-Reflect reads");
        if (compiled) cs = std::move(*compiled);
    }
    else
    {
        static_cast<void>(vkc::file<type::spirv>::create("double", dir));
        auto loaded = vkshd::shader<Stage::compute>::load(dir / "double.spv");
        expect(ok(loaded), "load: a hand-written .spv, reflected");
        if (loaded) cs = std::move(*loaded);
    }
    if (!cs) return 1;
    const auto& b = cs->bindings();
    expect(b.size() == 1 && b[0].named("values") && b[0].set == 0 && b[0].binding == 0 && b[0].type == vk::DescriptorType::eStorageBuffer,
           "reflection: \"values\", set 0, binding 0, storage buffer");
    expect(cs->local_size()[0] == 64 && cs->entry() == "main", "reflection: workgroup 64, entry main");
    auto wrong_stage = vkshd::shader<Stage::vertex>::load(cs->file());
    expect(!wrong_stage && wrong_stage.error().kind == vkc::ErrorKind::WrongType, "a compute .spv asked as shader<vertex>: WrongType");

    // ── 2. compute: pipeline (with the disk cache) and shader objects, bound by name ──
    const fs::path cache_file = dir / "pipelines.cache";
    auto cache = vkpipe::Cache::open(cache_file);
    expect(ok(cache) && (*cache)->loaded() == 0, "cache: opened cold (no file yet)");
    auto pipe = vkpipe::pipeline<vkpipe::kind::compute>::create({ .shader = *cs, .cache = cache ? *cache : vkl::ref_ptr<vkpipe::Cache>{} });
    expect(ok(pipe), "compute pipeline: layout from the reflection");
    if (pipe) expect(run_compute(**pipe, 2), "compute pipeline: 1000 values doubled");

    if (vkl::global::gpu->shader_objects())
    {
        auto objects = vkshd::Objects::compute(*cs);
        expect(ok(objects) && run_compute(**objects, 2), "shader objects (compute): 1000 values doubled, no pipeline");
    }
    else vkl::println("[SKIP] shader objects: VK_EXT_shader_object not on this GPU");

    // ── 3. errors from the recording: unknown name, missing binding, wrong program kind ──
    if (pipe)
    {
        auto buffer = make_values();
        vkl::CmdBuffer cmd;
        auto unknown = vkpipe::use(cmd, **pipe).bind("valeus", buffer).dispatch(16);
        expect(!unknown && unknown.error().message.find("\"values\" (set 0, binding 0") != std::string::npos,
               "unknown name: the error lists the bindings that exist");
        auto missing = vkpipe::use(cmd, **pipe).dispatch(16);
        expect(!missing && missing.error().message.find("never bound") != std::string::npos, "binding left out: refused, nothing recorded");
        auto as_draw = vkpipe::use(cmd, **pipe).bind("values", buffer).draw(3);
        expect(!as_draw, "draw() on a compute pipeline: refused");
    }

    // ── 3b. several sets, one number skipped, two kinds of buffer: each binding reaches its own set ──
    if (glslang)
    {
        edit(dir / "sets.comp.glsl", R"(#version 460
layout(local_size_x = 1) in;
layout(set = 0, binding = 3) buffer Out { uint v[4]; } result;
layout(set = 2, binding = 0) uniform Scale { uint by; } scale;
layout(set = 2, binding = 1) buffer In { uint v[4]; } source;
void main() { for (uint i = 0u; i < 4u; ++i) result.v[i] = source.v[i] * scale.by; }
)");
        const auto numbers = [](vkl::BufferUsage usage, std::array<std::uint32_t, 4> values) {
            auto buffer = vkl::global::alloc->create_buffer({ .size = sizeof(values), .usage = usage, .memory = vke::Memory::Readback, .name = "sets test" });
            if (buffer) std::memcpy((*buffer)->mapped().data(), values.data(), sizeof(values));
            return buffer ? std::move(*buffer) : vkl::ref_ptr<vkl::GpuBuffer>{};
        };
        const auto runs = [&](const auto& program) -> bool {
            const auto result = numbers(vkl::BufferUsage::eStorageBuffer, {});
            const auto scale  = numbers(vkl::BufferUsage::eUniformBuffer, { 7 });
            const auto source = numbers(vkl::BufferUsage::eStorageBuffer, { 1, 2, 3, 4 });
            vkl::CmdBuffer cmd;
            if (!ok(vkpipe::use(cmd, program).bind("source", source).bind("scale", scale).bind("result", result).dispatch(1))) return false;   // not in set order
            cmd.to_host();
            if (!std::move(cmd).run()) return false;
            std::array<std::uint32_t, 4> got{};
            std::memcpy(got.data(), result->mapped().data(), sizeof(got));
            return got == std::array<std::uint32_t, 4>{ 7, 14, 21, 28 };
        };
        auto sets = vkshd::shader<Stage::compute>::compile(dir / "sets.comp.glsl");
        if (ok(sets))
        {
            auto program = vkpipe::pipeline<vkpipe::kind::compute>::create({ .shader = *sets });
            expect(ok(program) && runs(**program), "sets 0 and 2, storage and uniform: every buffer where the shader reads it");
            if (vkl::global::gpu->shader_objects())
            {
                auto objects = vkshd::Objects::compute(*sets);
                expect(ok(objects) && runs(**objects), "the same sets through shader objects");
            }
        }
        else expect(false, "sets.comp.glsl compiles");

        edit(dir / "far.comp.glsl", R"(#version 460
layout(local_size_x = 1) in;
layout(set = 32, binding = 0) buffer Out { uint v; } far;
void main() { far.v = 1u; }
)");
        auto far  = vkshd::shader<Stage::compute>::compile(dir / "far.comp.glsl");
        auto none = far ? vkpipe::pipeline<vkpipe::kind::compute>::create({ .shader = *far })
                        : vkc::Result<vkl::ref_ptr<vkpipe::pipeline<vkpipe::kind::compute>>>{};
        expect(ok(far) && !none && none.error().message.find("set 32 is out of reach") != std::string::npos, "set 32: refused before Vulkan sees it");
    }

    // ── 4. graphics: pipeline and shader objects draw the same pixels ──
    if (glslang)
    {
        static_cast<void>(vkc::file<type::glsl>::create("triangle", dir, { .stage = Stage::vertex }));
        static_cast<void>(vkc::file<type::glsl>::create("triangle", dir, { .stage = Stage::fragment }));
        auto vs = vkshd::shader<Stage::vertex>::compile(dir / "triangle.vert.glsl");
        auto fs = vkshd::shader<Stage::fragment>::compile(dir / "triangle.frag.glsl");
        expect(ok(vs) && ok(fs), "vertex + fragment: compiled and reflected");
        if (vs && fs)
        {
            auto draw = vkpipe::pipeline<vkpipe::kind::graphics>::create(
                { .vertex = *vs, .fragment = *fs, .colors = { vk::Format::eR8G8B8A8Unorm }, .cache = cache ? *cache : vkl::ref_ptr<vkpipe::Cache>{} });
            expect(ok(draw) && run_graphics(**draw), "graphics pipeline (dynamic rendering): every checked pixel right");
            if (vkl::global::gpu->shader_objects())
            {
                auto objects = vkshd::Objects::graphics(*vs, *fs);
                expect(ok(objects) && run_graphics(**objects), "shader objects (graphics): same pixels, state set at bind");
                auto blended = vkshd::Objects::graphics(*vs, *fs, { .blend = true });   // the fragments' alpha is 1: over anything, the same pixels
                expect(ok(blended) && run_graphics(**blended), "shader objects with blending: the same pixels");
                auto many = vkshd::Objects::graphics(*vs, *fs, { .colors = vkshd::DrawState::max_colors + 1 });
                expect(!many && many.error().kind == vkc::ErrorKind::WrongType, "nine color attachments: refused");
            }
            // A slanted edge across the image. One sample: a pixel is in or out. Four: the edge gets shades in between
            std::ofstream{ dir / "slope.vert.glsl" } << "#version 460\nlayout(location = 0) out vec2 uv;\nvoid main()\n{\n"
                "    vec2 corner[3] = vec2[](vec2(-1.0, -1.0), vec2(0.7, -1.0), vec2(-1.0, 1.0));\n"
                "    uv = corner[gl_VertexIndex];\n    gl_Position = vec4(uv, 0.0, 1.0);\n}\n";
            constexpr auto four  = vk::SampleCountFlagBits::e4;
            auto           slope = vkshd::shader<Stage::vertex>::compile(dir / "slope.vert.glsl");
            expect(ok(slope), "a triangle with a slanted edge: compiled");
            if (slope)
            {
                const auto edge = [&](vk::SampleCountFlagBits samples) {
                    auto made = vkpipe::pipeline<vkpipe::kind::graphics>::create({ .vertex = *slope, .fragment = *fs,
                        .colors = { vk::Format::eR8G8B8A8Unorm }, .state = { .samples = samples } });
                    return ok(made) ? half_covered(drawn(**made, samples)) : -1;
                };
                expect(edge(vk::SampleCountFlagBits::e1) == 0, "one sample: hard edge");
                expect(edge(four) > 32, "four samples, resolved: soft edge (pipeline)");
                if (vkl::global::gpu->shader_objects())
                {
                    auto made = vkshd::Objects::graphics(*slope, *fs, { .samples = four });
                    expect(ok(made) && half_covered(drawn(**made, four)) > 32, "four samples, resolved: soft edge (shader objects)");
                }
            }
            // Half transparent over nothing. Straight alpha multiplies the color once more; premultiplied leaves it
            std::ofstream{ dir / "veil.frag.glsl" } << "#version 460\nlayout(location = 0) out vec4 pixel;\n"
                                                       "void main() { pixel = vec4(0.4, 0.4, 0.4, 0.5); }\n";
            auto veil = vkshd::shader<Stage::fragment>::compile(dir / "veil.frag.glsl");
            expect(ok(veil), "a half transparent fragment: compiled");
            if (veil)
            {
                const auto middle = [](const std::vector<std::uint8_t>& pixels) {
                    return pixels.empty() ? -1 : static_cast<int>(pixels[(canvas.height / 2 * canvas.width + canvas.width / 2) * 4]);
                };
                const auto by_pipeline = [&](bool premultiplied) {
                    auto made = vkpipe::pipeline<vkpipe::kind::graphics>::create({ .vertex = *vs, .fragment = *veil,
                        .colors = { vk::Format::eR8G8B8A8Unorm }, .state = { .blend = true, .premultiplied = premultiplied } });
                    return ok(made) ? middle(drawn(**made)) : -1;
                };
                const auto by_objects = [&](bool premultiplied) {
                    auto made = vkshd::Objects::graphics(*vs, *veil, { .blend = true, .premultiplied = premultiplied });
                    return ok(made) ? middle(drawn(**made)) : -1;
                };
                expect(by_pipeline(false) == 51 && by_pipeline(true) == 102, "blending: straight alpha 51, premultiplied 102 (pipeline)");
                if (vkl::global::gpu->shader_objects())
                    expect(by_objects(false) == 51 && by_objects(true) == 102, "blending: straight alpha 51, premultiplied 102 (shader objects)");
            }

            // The same vertex shader as words built into a program: no file behind it
            auto words = vkc::load<>(dir / "spv" / "triangle.vert.glsl.spv");
            if (ok(words))
            {
                auto built_in = vkshd::shader<Stage::vertex>::load(*words, "built in");
                expect(ok(built_in), "SPIR-V from memory: loaded and reflected");
                if (built_in)
                {
                    auto made = vkpipe::pipeline<vkpipe::kind::graphics>::create(
                        { .vertex = *built_in, .fragment = *fs, .colors = { vk::Format::eR8G8B8A8Unorm } });
                    expect(ok(made) && run_graphics(**made), "SPIR-V from memory: draws the same pixels");
                }
                auto other = vkshd::shader<Stage::fragment>::load(*words, "built in");
                expect(!other && other.error().file == "built in", "a vertex module loaded as fragment: refused, with its name");
                auto cut = vkshd::shader<Stage::vertex>::load(std::span{ *words }.first(20), "cut short");
                expect(!cut && cut.error().kind == vkc::ErrorKind::InvalidSpirv, "SPIR-V cut short: refused by the validator");
            }
            auto no_viewport = draw ? vkpipe::use(vkl::CmdBuffer{}, **draw).draw(3) : vkc::Result<void>{};
            expect(!no_viewport, "draw() without viewport(): refused");
        }
    }

    // ── 5. hot reload: *2 -> *3 swaps in; a broken edit keeps the running code ──
    if (glslang && pipe)
    {
        const fs::path source  = dir / "double.comp.glsl";
        const std::string text = read(source);
        auto unchanged = vkpipe::reload_all();
        expect(unchanged.reloaded == 0 && unchanged.errors.empty(), "reload_all, nothing edited: nothing rebuilt");

        std::string tripled = text;
        tripled.replace(tripled.find("*= 2u"), 5, "*= 3u");
        edit(source, tripled);
        auto report = vkpipe::reload_all();
        expect(report.errors.empty() && report.reloaded >= 1, std::format("edited: {} program(s) rebuilt", report.reloaded));
        expect(run_compute(**pipe, 3), "after reload: the same pipeline object now triples");

        edit(source, tripled + "\nthis is not GLSL\n");
        auto broken = vkpipe::reload_all();
        expect(!broken.errors.empty() && broken.errors.front().kind == vkc::ErrorKind::ToolFailed, "broken edit: the compiler error comes back");
        if (!broken.errors.empty()) vkl::println("{}", broken.errors.front().report());
        expect(run_compute(**pipe, 3), "broken edit: the old code keeps running");
        edit(source, text);   // back to *2 for whoever runs this next
    }

    // ── 5b. Slang ──
    if (vkc::find(vkc::tool::slangc)) test_slang(dir / "slang");
    else vkl::println("[SKIP] Slang (no slangc)");

    // ── 6. disk cache: saved, and read back by a second open ──
    if (cache && *cache)
    {
        auto saved = (*cache)->save();
        expect(ok(saved) && *saved > 0 && fs::file_size(cache_file) == *saved, std::format("cache: {} bytes saved", saved ? *saved : 0));
        auto again = vkpipe::Cache::open(cache_file);
        expect(ok(again) && (*again)->loaded() == *saved, "cache: a second open loads them (warm start)");
    }

    expect(vkl::debug::stats().errors == 0, "zero validation errors through all of it (sync validation on)");
    cs.reset();   // release before the device goes (it would wait for them otherwise)
    pipe  = vkc::Result<vkl::ref_ptr<vkpipe::pipeline<vkpipe::kind::compute>>>{};
    cache = vkc::Result<vkl::ref_ptr<vkpipe::Cache>>{};
    vkl::global::shutdown();
    vkl::println("\n{} failure(s)", failures);
    return failures == 0 ? 0 : 1;
}
