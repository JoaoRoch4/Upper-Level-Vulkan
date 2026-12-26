// pbr::Pace against made-up graphics cards: how long a frame takes is a sum
// here, so what it decides is the same on any machine.
#include <pbr/pace.hpp>
#include <vkl/log.hpp>
#include <algorithm>
#include <cmath>
#include <string_view>

namespace
{
    int failures = 0;

    void expect(bool ok, std::string_view what)
    {
        vkl::println("{} {}", ok ? "[PASS]" : "[FAIL]", what);
        if (!ok) ++failures;
    }

    /** What a frame costs, in seconds: some of it whatever its size, some by the pixel; it is shown at the display's next turn. */
    struct Card
    {
        float fixed;
        float pixels;                   ///< With all of them
        float display = 1.0F / 60.0F;   ///< Or 0: as soon as it is done

        [[nodiscard]] auto frame(float share) const -> float
        {
            const float work = fixed + pixels * share * share;
            return display > 0.0F ? std::ceil(work / display - 1e-3F) * display : work;
        }
    };

    struct Run
    {
        int   changes = 0;   ///< After it had a while to settle
        float late    = 0;   ///< Of the frames after that
        float share   = 1;
    };

    /** So many seconds of card, the first few not counted. */
    auto run(pbr::Pace& pace, const Card& card, float seconds, float settle = 3.0F) -> Run
    {
        Run made;
        int frames = 0;
        int late   = 0;
        for (float now = 0.0F; now < seconds;)
        {
            const float took    = card.frame(pace.share());
            now                += took;
            const bool changed  = pace.took(took);
            if (now < settle) continue;
            ++frames;
            late         += took > 1.2F / 60.0F ? 1 : 0;
            made.changes += changed ? 1 : 0;
        }
        made.late  = static_cast<float>(late) / static_cast<float>(std::max(frames, 1));
        made.share = pace.share();
        return made;
    }
}

int main()
{
    constexpr float ms = 0.001F;
    {
        pbr::Pace  pace;
        const auto far = run(pace, { .fixed = 2 * ms, .pixels = 5 * ms }, 20.0F);
        expect(far.share == 1.0F && far.changes == 0, "a light scene keeps all of its pixels");

        // The model comes close: the same triangles, and many more pixels
        const auto near = run(pace, { .fixed = 2 * ms, .pixels = 30 * ms }, 60.0F);
        expect(near.late < 0.05F, "a heavy one comes in time, with fewer of them");
        expect(near.share >= 0.6F, "and with no fewer than it has to");
        expect(near.changes <= 12, "and doesn't go back and forth");

        const auto back = run(pace, { .fixed = 2 * ms, .pixels = 5 * ms }, 60.0F, 0.0F);
        expect(back.share == 1.0F, "far again, they all come back");
    }
    {
        // 90 a second by the display, 60 asked for
        pbr::Pace  pace;
        const auto made = run(pace, { .fixed = 3 * ms, .pixels = 24 * ms, .display = 1.0F / 90.0F }, 60.0F);
        expect(made.late < 0.05F && made.share < 1.0F, "a faster display's frames, two turns at a time");
    }
    {
        pbr::Pace  pace;
        const auto made = run(pace, { .fixed = 2 * ms, .pixels = 30 * ms, .display = 0.0F }, 60.0F);
        expect(made.late < 0.1F && made.share >= 0.6F, "and with no display to wait for");
    }
    {
        pbr::Pace  pace;
        const auto made = run(pace, { .fixed = 40 * ms, .pixels = 1 * ms }, 60.0F);
        expect(made.share == 1.0F && made.changes <= 8, "where the processor is what is slow, the pixels stay");
    }
    {
        pbr::Pace  pace{ { .frame = 1.0F / 60.0F, .least = 0.7F } };
        const auto made = run(pace, { .fixed = 2 * ms, .pixels = 200 * ms }, 30.0F);
        expect(made.share >= 0.7F, "never less than asked for");
        pace.restart();
        expect(pace.share() == 1.0F && pace.of(1000) == 1000, "and something else starts whole");
    }
    {
        pbr::Pace pace;
        bool      changed = false;
        for (int i = 0; i < 300; ++i) changed = pace.took(i % 20 == 0 ? 0.12F : 1.0F / 60.0F) || changed;
        expect(!changed, "one frame held by something else says nothing");
        for (int i = 0; i < 100; ++i) changed = pace.took(3.0F) || changed;
        expect(!changed, "nor does a while without drawing");
        expect(pace.of(1) == 1, "a picture has a pixel at least");
    }
    vkl::println("{}", failures == 0 ? "ALL PASSED" : "FAILED");
    return failures == 0 ? 0 : 1;
}
