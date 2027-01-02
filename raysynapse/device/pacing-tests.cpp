#include "pacing.hpp"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace raysynapse;
using gpu::FramePacer;
using gpu::scaledTarget;
using Status = FramePacer::Status;

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "pacing: FAILED %s\n", what);
        ++failures;
    }
}
template <class F> void rejects(F&& f, const char* what) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return;
    }
    expect(false, what);
}
bool near(double a, double b) {
    return std::abs(a - b) < 1e-6;
}

constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double nan = std::numeric_limits<double>::quiet_NaN();

void rates() {
    for (const double bad : {-1., .5, 1000.5, inf, -inf, nan})
        rejects([&] { FramePacer p(bad); }, "bad rate rejected");

    FramePacer p(50);
    expect(p.step(10).status == Status::draw, "first frame draws");
    rejects([&] { p.setRate(nan); }, "bad rate change rejected");
    expect(p.rate() == 50 && p.step(10.005).status == Status::wait, "a rejected rate keeps the schedule");
    p.setRate(50);
    expect(p.step(10.006).status == Status::wait, "the current rate keeps the schedule");
    p.setRate(25);
    const auto changed = p.step(10.007);
    expect(changed.status == Status::draw && near(changed.deadline, 10.047), "a new rate restarts");
    p.reset();
    const auto again = p.step(10.008);
    expect(again.status == Status::draw && near(again.deadline, 10.048), "reset restarts");

    FramePacer open;
    for (const double now : {5., 5., 5.001, 4.}) {
        const auto s = open.step(now);
        expect(s.status == Status::draw && s.deadline == now && s.skipped == 0, "uncapped always draws");
    }
    expect(open.step(nan).status == Status::invalid, "uncapped still validates time");
    open.setRate(50);
    expect(open.step(6).status == Status::draw && open.step(6.001).status == Status::wait,
           "a cap can be enabled");
    open.setRate(0);
    expect(open.step(6.002).status == Status::draw, "a cap can be removed");
}

// 100 seconds of a 120 Hz display capped at 50. The average must be exact and
// every frame must use the first refresh at or after its deadline.
void noDrift() {
    for (const double start : {0., 1e6}) {
        FramePacer p(50);
        int drawn = 0;
        bool prompt = true;
        std::uint64_t skipped = 0;
        for (int i = 0; i <= 12000; ++i) {
            const double now = start + i / 120.;
            const auto s = p.step(now);
            if (s.status != Status::draw)
                continue;
            const double late = now - (start + drawn / 50.);
            prompt = prompt && late >= -FramePacer::tolerance - 1e-6 && late < 1 / 120. + 1e-6;
            skipped += s.skipped;
            ++drawn;
        }
        expect(drawn == 5001 && skipped == 0, "120 to 50 Hz keeps the average");
        expect(prompt, "120 to 50 Hz uses the nearest later refresh");
    }
}

void refresh() {
    // Callback jitter must not break the even 120 to 60 cadence.
    const double jitter[] = {.0003, 0, -.0003};
    FramePacer half(60);
    bool even = true;
    for (int i = 0; i < 1200; ++i)
        even = even && (half.step(3 + i / 120. + jitter[i % 3]).status == Status::draw) == (i % 2 == 0);
    expect(even, "jittered 120 to 60 Hz stays even");

    // A cap above the refresh rate cannot add frames and must not remove any.
    for (const double rate : {144., 1000.}) {
        FramePacer p(rate);
        bool all = true;
        for (int i = 0; i < 600; ++i)
            all = all && p.step(i / 60.).status == Status::draw;
        expect(all, "a cap above refresh draws every refresh");
    }
}

void discontinuities() {
    FramePacer p(50);
    (void)p.step(0);
    const auto early = p.step(.005);
    expect(early.status == Status::wait && near(early.deadline, .02), "wait reports the deadline");
    expect(p.step(.005).status == Status::wait, "a repeated timestamp waits");

    const auto stall = p.step(1.013);
    expect(stall.status == Status::draw && stall.skipped == 49 && near(stall.deadline, 1.02),
           "a stall skips missed deadlines");
    expect(p.step(1.014).status == Status::wait, "a stall causes no catch-up burst");
    const auto resumed = p.step(1.02);
    expect(resumed.status == Status::draw && resumed.skipped == 0 && near(resumed.deadline, 1.04),
           "the original grid survives a stall");

    for (const double bad : {nan, inf, -inf, 1e300, -1e300}) {
        const auto s = p.step(bad);
        expect(s.status == Status::invalid && s.deadline == 0 && s.skipped == 0, "bad time reported");
    }
    expect(p.step(1.021).status == Status::wait, "bad time leaves the schedule unchanged");

    // A 32-bit millisecond counter wraps after about 49.7 days.
    FramePacer wrapped(50);
    (void)wrapped.step(4294967.295);
    const auto s = wrapped.step(0);
    expect(s.status == Status::draw && s.skipped == 0 && near(s.deadline, .02), "a wrapped clock restarts");
    expect(wrapped.step(.005).status == Status::wait, "pacing continues after a wrap");

    FramePacer extreme(FramePacer::maxRate);
    (void)extreme.step(-FramePacer::maxTime);
    expect(extreme.step(FramePacer::maxTime).status == Status::draw, "the largest jump stays in range");
}

void scaling() {
    const auto is = [](const std::optional<gpu::RenderTarget>& t, unsigned w, unsigned h) {
        return t && t->width == w && t->height == h;
    };
    expect(is(scaledTarget(1920, 1080, 1), 1920, 1080), "native scale is exact");
    expect(is(scaledTarget(1920, 1080, .7f), 1344, 756), "fractional scale rounds");
    expect(is(scaledTarget(1280, 720, 2), 2560, 1440), "supersampling");
    expect(is(scaledTarget(800, 600, 2.5f), 2000, 1500) && is(scaledTarget(320, 180, 8), 2560, 1440), "the scale has no upper end");
    expect(is(scaledTarget(8192, 8192, 1), 8192, 8192), "the side is the only limit by default");
    expect(is(scaledTarget(3, 1, .01f), 1, 1), "at least one pixel");
    expect(scaledTarget(800, 600, 1)->material == UINT32_MAX, "no material by default");

    // Resize, minimise and restore.
    expect(is(scaledTarget(1600, 900, .5f), 800, 450), "resize");
    expect(!scaledTarget(0, 0, .5f) && !scaledTarget(0, 900, .5f) && !scaledTarget(1600, 0, .5f),
           "minimised");
    expect(is(scaledTarget(1600, 900, .5f), 800, 450), "restore");

    expect(is(scaledTarget(16384, 1024, 1), 8192, 512), "portable side limit keeps aspect");
    expect(is(scaledTarget(16384, 1024, 1, 16384), 16384, 1024), "wider D3D12 limit");
    expect(is(scaledTarget(1, 10000, 1, 16384, 100), 1, 100), "extreme aspect stays in budget");
    for (const unsigned w : {1u, 333u, 5793u, 7680u, 16384u, UINT32_MAX})
        for (const unsigned h : {1u, 777u, 4321u, 16384u, UINT32_MAX})
            for (const std::uint64_t budget : {std::uint64_t(1), std::uint64_t(3), std::uint64_t(1) << 25, std::uint64_t(UINT64_MAX)}) {
                const auto t = scaledTarget(w, h, 2, 16384, budget);
                expect(t && std::uint64_t(t->width) * t->height <= budget, "pixel budget");
                if (t)
                    gpu::detail::validateTargets(std::vector<gpu::RenderTarget>{*t}, 0, 16384);
            }

    for (const float bad : {0.f, -1.f, float(inf), float(nan)})
        rejects([&] { (void)scaledTarget(800, 600, bad); }, "bad scale rejected");
    rejects([] { (void)scaledTarget(0, 0, 0); }, "bad scale rejected while minimised");
    rejects([] { (void)scaledTarget(800, 600, 1, 0); }, "zero side limit rejected");
    rejects([] { (void)scaledTarget(800, 600, 1, 8192, 0); }, "zero pixel limit rejected");
}
} // namespace

int main() {
    rates();
    noDrift();
    refresh();
    discontinuities();
    scaling();
    if (failures)
        return 1;
    std::puts("pacing: all checks passed");
    return 0;
}
