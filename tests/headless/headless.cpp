// Headless smoke test: no window, no SDL.
// Creates the GPU context, uploads a texture, then makes two deliberate mistakes
// and checks that the validation messenger catches each one by name.
#include <vkl/barrier.hpp>
#include <vkl/blit.hpp>
#include <vkl/build.hpp>
#include <vkl/command_pool.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/texture_factory.hpp>
#include <vkl/vk_names.hpp>
#include <array>
#include <cstdint>
#include <format>
#include <print>

namespace
{
    using vkl::Access;
    using vkl::BufferUsage;
    using vkl::Layout;
    using vkl::ImageUsage;
    using vkl::Stage;

    constexpr std::uint32_t side = 64;

    /** 64x64 RGBA checkerboard generated entirely at compile time: 16 KB baked into the binary. */
    consteval auto make_checker() -> std::array<std::uint8_t, std::size_t{ side } * side * 4U>
    {
        std::array<std::uint8_t, std::size_t{ side } * side * 4U> px{};
        for (std::size_t y = 0; y < side; ++y)
        {
            for (std::size_t x = 0; x < side; ++x)
            {
                const bool         dark  = ((x / 8U) + (y / 8U)) % 2U == 0U;   // 8x8 squares
                const std::uint8_t value = dark ? std::uint8_t{ 40 } : std::uint8_t{ 220 };
                const std::size_t  i     = (y * side + x) * 4U;                // RGBA texel start
                px[i + 0] = value;
                px[i + 1] = value;
                px[i + 2] = value;
                px[i + 3] = 255;
            }
        }
        return px;
    }
    constexpr auto checker = make_checker();
    static_assert(checker[3] == 255 && checker[0] == 40, "first texel: opaque dark square");

    class Checker
    {
    public:
        Checker() noexcept : failures_{ 0 } {}

        void expect(bool ok, std::string_view what)
        {
            std::println("{} {}", ok ? "[PASS]" : "[FAIL]", what);
            if (!ok) ++failures_;
        }

        [[nodiscard]] auto failures() const noexcept -> int { return failures_; }

    private:
        int failures_;
    };

    auto errors() -> std::uint32_t { return vkl::debug::stats().errors; }

    auto run(Checker& check) -> void
    {
        auto ctx = vkl::global::init(vkl::GpuFactory{}.app_name("vkl headless"));
        check.expect(ctx.has_value(), "GPU context + VMA allocator");
        if (!ctx)
        {
            std::println("       reason: {}", vke::to_string(ctx.error()));
            return;
        }

        {
            auto textures = vkl::TextureFactory::create(vkl::global::alloc);
            check.expect(textures.has_value(), "texture factory");
            if (!textures) return;

            auto tex = textures->from_rgba(checker, { side, side }, vke::ColorSpace::Srgb, "checker");
            check.expect(tex.has_value(), "upload 64x64 checker to device memory");
            if (!tex) return;
            auto png = textures->load("test.png");   // copied next to the binary by CMake
            check.expect(png.has_value() && (*png)->extent().width == 256U, "decode test.png with stb and upload");

            check.expect(errors() == 0, "clean upload path: zero validation errors");
            check.expect((*tex)->state().current() == vke::Use::ShaderRead, "uploaded texture rests in ShaderRead");

            // blit_fit: 256x256 PNG into a 160x90 target = pillarbox, 90x90 at x=35
            constexpr vk::Extent2D target_size{ 160, 90 };
            static_assert(vkl::fit({ 256, 256 }, target_size) == vkl::Rect{ 35, 0, 90, 90 });

            auto target = vkl::global::alloc->create_image({
                .extent = target_size,
                .format = vk::Format::eR8G8B8A8Unorm,
                .usage  = ImageUsage::eTransferDst | ImageUsage::eSampled,
                .name   = "blit target",
            });
            auto blit_pool = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::OneShot);
            check.expect(png.has_value() && target.has_value() && blit_pool.has_value(), "blit target + pool");
            if (!png || !target || !blit_pool) return;

            // Barriers come from the image states; the target then goes to ShaderRead
            // through the same table (no hand-written Transition anywhere)
            bool read_again_recorded = true;
            const bool blitted = (*blit_pool)->submit_now([&](vk::CommandBuffer cmd) {
                vkl::blit_fit(cmd, (*png)->state(), (*target)->state());
                (*target)->state().use(cmd, vke::Use::ShaderRead);
                read_again_recorded = (*png)->state().use(cmd, vke::Use::ShaderRead);   // already there
            }).has_value();
            check.expect(blitted && errors() == 0, "blit_fit: clear + scaled blit, zero sync errors");
            check.expect((*png)->state().current() == vke::Use::ShaderRead, "blit_fit gives the source back as found");
            check.expect(!read_again_recorded, "read after read: use() records no barrier");

            auto pool    = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::OneShot);
            auto staging = vkl::global::alloc->create_buffer({
                .size   = checker.size(),
                .usage  = BufferUsage::eTransferSrc,
                .memory = vke::Memory::Upload,
                .name   = "hazard staging",
            });
            check.expect(pool.has_value() && staging.has_value(), "test pool + staging buffer");
            if (!pool || !staging) return;

            // ── mistake 1: claim the image is in TransferDst when it is really ShaderReadOnly ──
            const std::uint32_t before_layout = errors();
            static_cast<void>((*pool)->submit_now([&](vk::CommandBuffer cmd) {
                // Raw, untracked call: the only way left to write a wrong old layout
                vkl::transition(cmd, (*tex)->image(), *vkl::barrier(vke::Use::CopyDst, vke::Use::ShaderRead));
            }));
            check.expect(errors() > before_layout, "wrong old layout is reported");

            // ── mistake 2: two copies into the same texels with no barrier between them ──
            const std::uint32_t before_hazard = errors();
            static_cast<void>((*pool)->submit_now([&](vk::CommandBuffer cmd) {
                (*tex)->state().use(cmd, vke::Use::CopyDst);   // correct barrier first
                const vk::BufferImageCopy region{ 0, 0, 0, vkl::color_layer, { 0, 0, 0 }, { side, side, 1 } };
                const vk::Buffer src = (*staging)->buffer();
                const vk::Image  dst = (*tex)->image();
                cmd.copyBufferToImage(src, dst, Layout::eCopyDst, region);
                cmd.copyBufferToImage(src, dst, Layout::eCopyDst, region);   // write-after-write
            }));
            check.expect(errors() > before_hazard, "write-after-write hazard is reported (sync validation)");
        }   // texture, staging, pools and factory release their references here

        vkl::DeletionQueue& deletion = vkl::global::gpu->deletion();
        check.expect(deletion.pending() == 0, "no ring: released objects were destroyed immediately");

        {
            const std::uint32_t before_ring = errors();

            auto pool = vkl::CommandPool::create(vkl::global::gpu, vke::PoolUsage::PerFrame);
            check.expect(pool.has_value(), "per-frame pool");
            if (!pool) return;
            auto ring = vkl::FrameRing::create(*pool, 2);   // attaches: destruction is deferred from here on
            check.expect(ring.has_value(), "frame ring (2 in flight)");
            if (!ring) return;

            auto buffer = vkl::global::alloc->create_buffer({
                .size   = 256,
                .usage  = BufferUsage::eTransferDst,
                .memory = vke::Memory::Upload,
                .name   = "in-flight buffer",
            });
            check.expect(buffer.has_value(), "buffer used by frame 0");
            if (!buffer) return;

            // One frame of the loop: wait -> begin -> (record) -> submit, no swapchain
            const auto frame = [&ring](auto&& record) -> bool {
                if (!ring->wait()) return false;
                auto cmd = ring->begin();
                if (!cmd) return false;
                record(*cmd);
                return ring->submit().has_value();
            };

            // Frame 0 writes the buffer, then the last reference is dropped while the GPU may still run it
            check.expect(frame([&](vk::CommandBuffer cmd) {
                             cmd.fillBuffer((*buffer)->buffer(), 0, vk::WholeSize, 0xABCD1234U);
                         }),
                         "frame 0 submitted");
            *buffer = nullptr;   // last ref_ptr gone: before this change, vmaDestroyBuffer ran right here
            check.expect(deletion.pending() == 1, "released mid-flight: buffer waits in the queue");

            // Empty frames until the frame that could reference it has completed
            int frames_needed = 0;
            while (deletion.pending() > 0 && frames_needed < 4)
            {
                if (!frame([](vk::CommandBuffer) {})) break;
                ++frames_needed;
            }
            check.expect(deletion.pending() == 0, std::format("freed after {} more frame(s)", frames_needed));

            // defer(): an action that drops the last reference to a GPU object.
            // It must run after its frame, and outside the queue's lock: the
            // dropped buffer calls retire() on the same queue (a deadlock otherwise)
            auto kept = vkl::global::alloc->create_buffer({
                .size   = 256,
                .usage  = BufferUsage::eTransferDst,
                .memory = vke::Memory::Upload,
                .name   = "kept by action",
            });
            bool ran = false;
            check.expect(kept.has_value() && frame([&](vk::CommandBuffer cmd) {
                             cmd.fillBuffer((*kept)->buffer(), 0, vk::WholeSize, 0U);
                             deletion.defer([&ran, buffer = std::move(*kept)]() mutable {
                                 ran    = true;
                                 buffer = nullptr;   // retire() from inside an action
                             });
                         }),
                         "frame with a deferred action");
            check.expect(!ran, "deferred action waits for its frame");
            for (int i = 0; i < 4 && deletion.pending() > 0; ++i)
            {
                if (!frame([](vk::CommandBuffer) {})) break;
            }
            check.expect(ran && deletion.pending() == 0, "action ran, and its buffer was retired without deadlock");
            check.expect(errors() == before_ring, "deferred destruction: zero validation errors");
        }   // ring destroyed: detaches and flushes

        check.expect(deletion.pending() == 0, "ring destroyed: queue empty, back to immediate mode");

        // Last references go: the device is destroyed now, with the messenger still alive.
        // Anything that leaked would be reported by vkDestroyDevice as a validation error.
        const std::uint32_t before_teardown = errors();
        vkl::global::shutdown();
        check.expect(errors() == before_teardown, "clean teardown: nothing outlived the device");
    }
}

auto main() -> int
{
    if constexpr (!vkl::build::debug)
    {
        std::println("headless test needs a Debug or RelWithDebInfo build (validation is compiled out)");
        return 0;
    }

    Checker check;
    run(check);

    const auto stats = vkl::debug::stats();
    std::println("\n{} failure(s) | validation messages: {} errors, {} warnings",
                 check.failures(), stats.errors, stats.warnings);
    return check.failures() == 0 ? 0 : 1;
}
