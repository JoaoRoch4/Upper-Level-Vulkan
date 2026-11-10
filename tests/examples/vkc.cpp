// vkc end to end: each starter file is created, compiled (only when it changed), validated,
// loaded as a vk::ShaderModule and run on the GPU; the doubled numbers prove the SPIR-V is right.
// Then every error path: compiler error, invalid SPIR-V, missing tool, wrong type, existing file.
#include <vkc/vkc.hpp>
#include <vkl/cmd.hpp>
#include <vkl/debug.hpp>
#include <vkl/make.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/log.hpp>
#include <vkl/os_process.hpp>
#include <vkl/vk_names.hpp>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <numeric>
#include <span>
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

    /** Prints the error report when a step fails: the test log then says why. */
    template <typename T>
    auto ok(const vkc::Result<T>& result) -> bool
    {
        if (!result) vkl::println("{}", result.error().report());
        return result.has_value();
    }

    using vkl::file::type;
    namespace fs = std::filesystem;

    /**
     * Runs a starter compute shader (doubles a uint buffer at set 0, binding 0)
     * over 1000 values and checks every one. Plain Vulkan-Hpp: this is what a
     * vkc user writes after load<vk::ShaderModule>().
     */
    auto doubles(vk::ShaderModule module, std::string_view entry = "main") -> bool
    {
        const vk::Device device = vkl::global::gpu->device();
        constexpr std::uint32_t count = 1000;   // not a multiple of 64: the shader's bounds check matters

        auto buffer = vkl::global::alloc->create_buffer({ .size   = count * sizeof(std::uint32_t),
                                                          .usage  = vkl::BufferUsage::eStorageBuffer,
                                                          .memory = vke::Memory::Readback,   // CPU writes and reads it
                                                          .name   = "vkc test values" });
        if (!buffer) return false;
        std::vector<std::uint32_t> values(count);
        std::iota(values.begin(), values.end(), 1U);
        std::memcpy((*buffer)->mapped().data(), values.data(), values.size() * sizeof(std::uint32_t));

        const vk::DescriptorSetLayoutBinding binding{ 0, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute };
        // Each one checked before the next uses it (a failed layout used to reach createPipelineLayout as null)
        auto set_layout = vkl::make(device, vk::DescriptorSetLayoutCreateInfo{}.setBindings(binding), "vkc test set");
        if (!set_layout) return false;
        auto layout = vkl::make(device, vk::PipelineLayoutCreateInfo{}.setSetLayouts(**set_layout), "vkc test layout");
        if (!layout) return false;
        const std::string name{ entry };
        const auto stage       = vk::PipelineShaderStageCreateInfo{}.setStage(vk::ShaderStageFlagBits::eCompute).setModule(module).setPName(name.c_str());
        // Pipelines take a cache argument and come in batches: not in vkl::Create
        auto [r3, pipeline]    = device.createComputePipelineUnique({}, vk::ComputePipelineCreateInfo{}.setStage(stage).setLayout(**layout));
        if (r3 != vk::Result::eSuccess) return false;
        const vk::DescriptorPoolSize size{ vk::DescriptorType::eStorageBuffer, 1 };
        auto pool = vkl::make(device, vk::DescriptorPoolCreateInfo{}.setMaxSets(1).setPoolSizes(size), "vkc test pool");
        if (!pool) return false;
        auto [r5, sets] = device.allocateDescriptorSets(vk::DescriptorSetAllocateInfo{ **pool, **set_layout });
        if (r5 != vk::Result::eSuccess) return false;
        const vk::DescriptorBufferInfo whole{ (*buffer)->buffer(), 0, vk::WholeSize };
        device.updateDescriptorSets(vk::WriteDescriptorSet{ sets.front(), 0, 0, vk::DescriptorType::eStorageBuffer, {}, whole }, {});

        vkl::CmdBuffer cmd;
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, **layout, 0, sets.front(), {});
        cmd.dispatch((count + 63) / 64, 1, 1);
        cmd.to_host();   // shader writes -> visible to the memcpy below
        if (!std::move(cmd).run()) return false;

        std::vector<std::uint32_t> result(count);
        std::memcpy(result.data(), (*buffer)->mapped().data(), result.size() * sizeof(std::uint32_t));
        for (std::uint32_t i = 0; i < count; ++i)
            if (result[i] != (i + 1) * 2) return false;
        return true;
    }

    /** The whole path for one type: create -> build -> load -> run. */
    template <type T>
    void round_trip(const fs::path& dir, std::string_view label)
    {
        auto source = vkc::file<T>::create("double", dir);
        expect(ok(source), std::format("{}: create the starter", label));
        if (!source) return;
        auto spv = source->build();
        expect(ok(spv), std::format("{}: build + validate", label));
        if (!spv) return;
        auto module = spv->template load<vk::ShaderModule>();
        expect(ok(module), std::format("{}: load<vk::ShaderModule>", label));
        if (module) expect(doubles(**module), std::format("{}: runs on the GPU, 1000 values doubled", label));
    }

    auto rewrite(const fs::path& path, std::string_view text) -> void
    {
        std::ofstream out{ path, std::ios::trunc };
        out << text;
    }
}

auto main() -> int
{
    if (!vkl::global::init(vkl::GpuFactory{}.app_name("vkc example"))) return 1;
    const fs::path dir = fs::temp_directory_path() / "vkl-vkc-test";
    fs::remove_all(dir);

    // ── 0. the process runner every compiler goes through: output of both streams, exit code ──
    {
#if defined(_WIN32)
        const std::array<std::string, 4> argv{ "cmd", "/c", "echo vkc out & echo vkc err 1>&2 & exit /b 3", "" };
        auto ran = vkl::os::run_program(std::span{ argv }.first(3));
#else
        const std::array<std::string, 3> argv{ "sh", "-c", "echo vkc out; echo vkc err >&2; exit 3" };
        auto ran = vkl::os::run_program(argv);
#endif
        expect(ran && ran->exit_code == 3 && ran->output.find("vkc out") != std::string::npos
                   && ran->output.find("vkc err") != std::string::npos,
               "run_program: stdout + stderr captured, exit code kept");
        const std::array<std::string, 1> missing{ "vkc-no-such-program" };
        expect(!vkl::os::run_program(missing) || vkl::os::run_program(missing)->exit_code != 0, "run_program: a missing program fails");
    }

    // ── 1. SPIR-V by hand (assembled, no compiler), GLSL, HLSL (dxc, or glslang without it) ──
    // Without glslang (wine runs the Windows build, with no Windows glslang) the compiler steps are skipped
    const bool glslang = vkc::find(vkc::tool::glslang).has_value();
    const auto skip    = [](std::string_view what) { vkl::println("[SKIP] {} (no glslang)", what); };
    if (glslang)
    {
        round_trip<type::glsl>(dir, "GLSL");
        round_trip<type::hlsl>(dir, "HLSL");
    }
    else skip("GLSL and HLSL round trips");
    {
        auto spv = vkc::file<type::spirv>::create("handmade", dir);
        expect(ok(spv), "SPIR-V: assembled from text by SPIRV-Tools");
        if (spv)
        {
            expect(ok(spv->validate()), "SPIR-V: valid for Vulkan 1.3");
            auto text = spv->disassemble();
            expect(text && text->find("OpEntryPoint GLCompute %main \"main\"") != std::string::npos, "SPIR-V: disassembles back");
            auto words = spv->load();   // load<>(): the words
            expect(words && words->front() == vkc::spirv::magic, "load<>(): the words, magic first");
            auto module = spv->load<vk::ShaderModule>();
            expect(ok(module) && doubles(**module), "SPIR-V: runs on the GPU, 1000 values doubled");
            expect(spv->address().str().ends_with("handmade.spv") && spv->address().url().starts_with("vscode://file/"),
                   "address(): str() and an editor link");
        }
    }

    // ── 2. incremental: nothing changed -> nothing compiled; a change -> only that file ──
    if (!glslang) skip("incremental builds, clean, rebuild, compiler errors");
    else
    {
        auto again = vkc::build(dir);
        expect(ok(again) && again->size() == 2 && !(*again)[0].compiled && !(*again)[1].compiled,
               "build(dir) again: both up to date, nothing ran");
        rewrite(dir / "double.comp.glsl", std::string{ "// touched\n" } + [&] {
            std::ifstream in{ dir / "double.comp.glsl" };
            return std::string{ std::istreambuf_iterator<char>{ in }, {} };
        }());
        fs::last_write_time(dir / "double.comp.glsl", fs::file_time_type::clock::now() + std::chrono::seconds{ 2 });
        auto touched = vkc::build(dir);
        expect(ok(touched) && touched->size() == 2 && (*touched)[0].compiled != (*touched)[1].compiled,
               "source changed: only that one compiled");
        auto other_flags = vkc::build(dir, { .debug_info = !vkl::build::debug });
        expect(ok(other_flags) && (*other_flags)[0].compiled && (*other_flags)[1].compiled,
               "different flags: the stamp differs, both compiled");
        auto only_glsl = vkc::build<type::glsl>(dir);
        expect(ok(only_glsl) && only_glsl->size() == 1, "build<type::glsl>: only the GLSL file");
        auto by_tool = vkc::build<vkc::tool::glslang>(dir);
        expect(ok(by_tool) && by_tool->size() == 2, "build<tool::glslang>: GLSL and HLSL, both through glslang");
    }

    // ── 3. clean and rebuild ──
    if (glslang)
    {
        auto cleaned = vkc::clean(dir);
        expect(cleaned && *cleaned == 2 && !fs::exists(dir / "spv"), "clean: both .spv and their stamps gone, spv/ too");
        expect(fs::exists(dir / "handmade.spv"), "clean: a .spv vkc didn't build stays");
        auto rebuilt = vkc::rebuild(dir);
        expect(ok(rebuilt) && rebuilt->size() == 2 && (*rebuilt)[0].compiled && (*rebuilt)[1].compiled, "rebuild: all compiled again");
    }

    // ── 4. errors, each with the words needed to fix it ──
    {
        auto twice = vkc::file<type::spirv>::create("handmade", dir);
        expect(!twice && twice.error().kind == vkc::ErrorKind::Exists, "create over an existing file: Exists");

        if (glslang)
        {
            rewrite(dir / "broken.comp.glsl", "#version 460\nlayout(local_size_x = 1) in;\nvoid main() { undeclared = 1; }\n");
            auto broken = vkc::build_file(dir / "broken.comp.glsl");
            expect(!broken && broken.error().kind == vkc::ErrorKind::ToolFailed && broken.error().output.find("undeclared") != std::string::npos
                       && !broken.error().command.empty(),
                   "compiler error: ToolFailed, with the compiler's message and the command");
            if (!broken) vkl::println("{}", broken.error().report());
            expect(!fs::exists(dir / "spv" / "broken.comp.glsl.spv"), "failed build leaves no .spv behind");
            fs::remove(dir / "broken.comp.glsl");
        }

        auto bad = vkc::spirv::assemble("OpCapability Shader\n");   // assembles, but no memory model
        auto invalid = bad ? vkc::spirv::Validator{}.validate(*bad) : vkc::Result<void>{};
        expect(!invalid && invalid.error().kind == vkc::ErrorKind::InvalidSpirv && !invalid.error().output.empty(),
               "invalid module: InvalidSpirv, with spirv-val's message");

        auto no_stage = vkc::file<type::glsl>::create("x", dir, { .stage = vkc::Stage::vertex });
        if (no_stage) fs::rename(no_stage->address().path(), dir / "nostage.glsl");
        auto stageless = vkc::build_file(dir / "nostage.glsl");
        expect(!stageless && stageless.error().kind == vkc::ErrorKind::WrongType, "no stage in the name: WrongType says how to name it");
        fs::remove(dir / "nostage.glsl");

        auto glsl_file = vkc::file<type::glsl>::create("other", dir);   // creating needs no compiler
        auto wrong_tool = vkc::build_file(dir / "other.comp.glsl", { .with = vkc::tool::dxc });
        expect(glsl_file && !wrong_tool && wrong_tool.error().kind == vkc::ErrorKind::WrongType, "dxc for GLSL: WrongType");

        auto opened = vkc::file<type::hlsl>::open(dir / "other.comp.glsl");
        expect(!opened && opened.error().kind == vkc::ErrorKind::WrongType, "open a .glsl as HLSL: WrongType");

        // Slang: runs if slangc is installed, else the error says where to get it
        auto slang = vkc::file<type::slang>::create("double", dir);
        expect(ok(slang), "Slang: create the starter");
        if (slang)
        {
            auto built = slang->build();
            if (vkc::find(vkc::tool::slangc))
            {
                auto module = built ? built->load<vk::ShaderModule>() : vkc::Result<vk::UniqueShaderModule>{ std::unexpected{ built.error() } };
                expect(ok(module) && doubles(**module), "Slang: built with slangc, runs on the GPU");
            }
            else
                expect(!built && built.error().kind == vkc::ErrorKind::ToolMissing && built.error().output.starts_with("install:"),
                       "Slang without slangc: ToolMissing, with where to install it");
        }
    }

    expect(vkl::debug::stats().errors == 0, "zero validation errors through all of it (sync validation on)");
    vkl::global::shutdown();
    vkl::println("\n{} failure(s)", failures);
    return failures == 0 ? 0 : 1;
}
