// vkl::exception and vkl::diagnose: provoke real failures, print the reports,
// and check that each piece of the diagnosis is there (or absent) as it should be.
// VKL_COLOR=always shows the colored report with clickable links even in a pipe.
#include <owl/async/thread.h>
#include <vkl/diagnosis.hpp>
#include <vkl/log.hpp>
#include "../common/validation_gate.hpp"
#include <vkl/gpu_global.hpp>
#include <vkl/vk_names.hpp>
#include <vkl/build.hpp>
#include <vkl/crash.hpp>
#include <vkl/os_thread.hpp>
#include <source_location>
#include <string>
#include <thread>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>

namespace
{
    int failures = 0;

    void expect(bool ok, std::string_view what)
    {
        vkl::println("{} {}", ok ? "[PASS]" : "[FAIL]", what);
        if (!ok) ++failures;
    }
}

auto main() -> int
{
    if (!vkl::global::init(vkl::GpuFactory{}.app_name("vkl diagnosis example"))) return 1;
    auto& alloc = vkl::global::alloc;
    using vkl::BufferUsage;

    // ── 1. a request VMA rejects before Vulkan sees it: size 0 ──
    const std::uint32_t throw_line = std::source_location::current().line() + 3;   // the or_throw line below
    try
    {
        [[maybe_unused]] auto buffer = vkl::or_throw(alloc->create_buffer({ .size = 0, .usage = BufferUsage::eTransferDst, .name = "empty" }));
        expect(false, "size 0 must throw");
    }
    catch (const vkl::exception& e)
    {
        e.print();
        const auto& d = e.diagnosis();
        expect(d.name == "VK_ERROR_INITIALIZATION_FAILED", "name from vk.xml");
        expect(!d.meaning.empty(), "meaning from vk.xml's comment");
        expect(d.command == "vmaCreateBuffer", "command recorded at the failure site inside vkl");
        expect(e.inside().has_value() && std::string_view{ e.inside()->where.file_name() }.ends_with("src/alloc.cpp"),
               "inside vkl: the exact file of the failure");
        expect(std::string_view{ e.call().file_name() }.ends_with("diagnosis.cpp") && e.call().line() == throw_line,
               "your code: the exact or_throw line");
        expect(e.report(false).find("gpu heaps") == std::string::npos, "not a memory error: no heap section");
    }

    // ── 2. invalid usage (validation) and far too big (out of memory), same call ──
    try
    {
        [[maybe_unused]] auto buffer = vkl::or_throw(alloc->create_buffer({ .size = 1ULL << 46U, .usage = {},   // 64 TiB, no usage
                                                                             .memory = vke::Memory::GpuOnly, .name = "huge" }));
        expect(false, "64 TiB must throw");
    }
    catch (const vkl::exception& e)
    {
        e.print();
        const auto& d = e.diagnosis();
        expect(d.code == vk::Result::eErrorOutOfDeviceMemory, "out of device memory");
        expect(d.severity == vke::Severity::Recoverable && !d.action.empty(), "severity and action from vkl's table");
        expect(d.listed == true, "vk.xml lists it for vkAllocateMemory (VMA wraps it)");
        expect(e.report(false).find("gpu heaps") != std::string::npos, "memory error: heaps printed");
        if (vkl::build::debug && vkl::test::validation_checks())   // Release has no validation layer, by design
            expect(!e.validation().empty() && e.validation().front().find("VUID-VkBufferCreateInfo") != std::string::npos,
                   "the validation message that came just before is attached");
        else
            vkl::println("[SKIP] the validation message that came just before is attached (no validation layer: Release or wine)");
    }

    // ── 3. the registry alone: listed or not, per command ──
    const auto present = vkl::diagnose(vk::Result::eErrorOutOfDateKHR, "vkQueuePresentKHR");
    expect(present.listed == true && present.meaning.empty() && !present.explanation.empty(),
           "OUT_OF_DATE on present: listed; no vk.xml comment, so vkl's explanation fills in");
    const auto lost = vkl::diagnose(vk::Result::eErrorDeviceLost, "vkCreateBuffer");
    expect(lost.listed == false && lost.severity == vke::Severity::Fatal, "DEVICE_LOST from vkCreateBuffer: NOT listed");
    const auto bare = vkl::diagnose(vk::Result::eTimeout);
    expect(!bare.listed.has_value() && bare.severity == vke::Severity::Status, "no command: the listed check is skipped");

    // ── 4. the thread: a failure on one of vkl's workers names it ──
    {
        vkl::ThreadInfo seen{};
        std::string     report;
        vkl::CrashFiles files{};
        auto            worker = owl::async::thread<std::jthread>::create("diag-worker", [&] {
            try
            {
                [[maybe_unused]] auto buffer = vkl::or_throw(alloc->create_buffer({ .size = 0, .usage = BufferUsage::eTransferDst, .name = "empty" }));
            }
            catch (const vkl::exception& e)
            {
                seen   = e.thread();
                report = e.report(false);
                files  = e.files();
                e.print();   // the crash files section: the paths and why a dump is missing
            }
        });
        worker.join();
        expect(seen.name == vkl::os::thread_name("diag-worker"), "thread: the worker's name, read from the OS");
        expect(seen.id != 0 && seen.id != vkl::os::current_thread_id(), "thread: the worker's id, not main's");
        expect(report.find("thread") != std::string::npos && report.find(seen.name) != std::string::npos,
               "thread: printed in the report");

        // ── crash files: written by the throw, the previous sets deleted ──
        if (!vkl::crash::enabled())   // Release without VKL_CRASH_DIR, or VKL_CRASH=0
            vkl::println("[SKIP] crash files: off (Release without VKL_CRASH_DIR, or VKL_CRASH=0)");
        else
        {
            std::ifstream     text_file{ files.text };
            const std::string text{ std::istreambuf_iterator<char>{ text_file }, {} };
            expect(!text.empty(), "crash: .txt written");
            for (const std::string_view part : { "== log", "== memory", "vkl::Diagnosis", "vkl::ThreadInfo", "diag-worker-owl",
                                                 "// Kernel id" })
                expect(text.find(part) != std::string::npos, std::format("crash .txt has: {}", part));
            if constexpr (vkl::build::debug)   // APP_LOG exists only in Debug/RelWithDebInfo
                expect(text.find("[alloc] buffer of 0 bytes failed") != std::string::npos, "crash .txt has the log line before the failure");
            expect(std::filesystem::exists(files.vram), "crash: .vram.json written");
            expect(!files.process.empty() ? std::filesystem::exists(files.process) : !files.process_error.empty(),
                   std::format("crash: process dump written, or the reason why not ({})",
                               files.process.empty() ? files.process_error : files.process.filename().string()));
            std::size_t     ours = 0;
            std::error_code no_throw;   // an unwritten .txt leaves an empty path: count nothing, the checks above failed already
            for (const auto& entry : std::filesystem::directory_iterator{ files.text.parent_path(), no_throw })
                ours += entry.path().filename().string().starts_with("vkl-crash-") ? 1U : 0U;
            const std::size_t expected = 2U + (files.process.empty() ? 0U : 1U);
            expect(ours == expected, std::format("crash: only the last failure's files ({} of {}): earlier ones deleted", ours, expected));
        }
    }

    // ── 5. editor links: Windows paths become URL paths ──
    expect(vkl::detail::editor_url("/home/joao/a.cpp", 7, 3) == "vscode://file/home/joao/a.cpp:7:3", "link: POSIX path as is");
    expect(vkl::detail::editor_url("C:\\src\\my file.cpp", 3, 0) == "vscode://file/C:/src/my%20file.cpp:3:1",
           "link: C:\\ path -> /C:/ with forward slashes, space as %20, column at least 1");

    vkl::global::shutdown();
    vkl::println("\n{} failure(s)", failures);
    return failures == 0 ? 0 : 1;
}
