// vkl::exception and vkl::diagnose: provoke real failures, print the reports,
// and check that each piece of the diagnosis is there (or absent) as it should be.
// VKL_COLOR=always shows the colored report with clickable links even in a pipe.
#include <vkl/diagnosis.hpp>
#include <vkl/log.hpp>
#include "../common/validation_gate.hpp"
#include <vkl/gpu_global.hpp>
#include <vkl/vk_names.hpp>
#include <source_location>
#include <string>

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
        if (vkl::test::validation_checks())
            expect(!e.validation().empty() && e.validation().front().find("VUID-VkBufferCreateInfo") != std::string::npos,
                   "the validation message that came just before is attached");
        else
            vkl::println("[SKIP] the validation message that came just before is attached (no validation layer under wine)");
    }

    // ── 3. the registry alone: listed or not, per command ──
    const auto present = vkl::diagnose(vk::Result::eErrorOutOfDateKHR, "vkQueuePresentKHR");
    expect(present.listed == true && present.meaning.empty() && !present.explanation.empty(),
           "OUT_OF_DATE on present: listed; no vk.xml comment, so vkl's explanation fills in");
    const auto lost = vkl::diagnose(vk::Result::eErrorDeviceLost, "vkCreateBuffer");
    expect(lost.listed == false && lost.severity == vke::Severity::Fatal, "DEVICE_LOST from vkCreateBuffer: NOT listed");
    const auto bare = vkl::diagnose(vk::Result::eTimeout);
    expect(!bare.listed.has_value() && bare.severity == vke::Severity::Status, "no command: the listed check is skipped");

    vkl::global::shutdown();
    vkl::println("\n{} failure(s)", failures);
    return failures == 0 ? 0 : 1;
}
