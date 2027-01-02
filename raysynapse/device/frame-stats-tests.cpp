#include "frame-stats.hpp"
#include "../render/renderer.hpp"
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>

using namespace raysynapse;
using Stats = gpu::FrameStats;
using Status = Stats::Status;

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "frame-stats: FAILED %s\n", what);
        ++failures;
    }
}

const render::ViewInput view{
    .camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 10.f}, .width = 64, .height = 48};
constexpr std::uint64_t pixels = 64 * 48;

// Synthetic fixture. Index values do not affect the counts: [0, 3) is one
// triangle and [3, 9) two. Materials 0 and 2 are opaque, 1 blends.
render::Scene fixture() {
    render::Scene s;
    s.indices.resize(9);
    s.materials.resize(3);
    s.materials[1].blend = true;
    return s;
}
void place(render::Scene& s, unsigned material, unsigned first, unsigned count, float z = 0) {
    render::Node node;
    node.local[3].z = z;
    node.world = node.local;
    s.nodes.push_back(node);
    s.draws.push_back({unsigned(s.nodes.size() - 1), material, first, count, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
}
bool same(const Stats::Pass& pass, std::uint64_t instances, std::uint64_t calls, std::uint64_t triangles,
          std::uint64_t binds) {
    return pass == Stats::Pass{instances, calls, triangles, binds};
}

// Direct packets, including host extensions, are accepted. Layered packets
// belong to Pipeline and must not compile.
template <class P>
concept Recordable = requires(Stats& s, const render::Scene& scene, const P& p) { s.record(scene, p); };
struct Tagged : render::FramePacket<> {
    int frame = 0;
};
static_assert(Recordable<render::FramePacket<>> && Recordable<Tagged>);
static_assert(!Recordable<render::FramePacket<1>>);
static_assert(Stats::describe(Status::accepted)[0] == 'a');
} // namespace

int main() {
    {
        Stats s;
        expect(s.totals() == Stats::Totals{} && !s.cpuMilliseconds(), "a fresh collector is empty");
    }

    // Empty scene: the view counts, no draws.
    {
        const render::Scene empty{};
        render::Renderer<> r(empty);
        Stats s;
        expect(s.record(empty, r.prepare(view)) == Status::accepted, "empty scene accepted");
        const auto& t = s.totals();
        expect(t.views == 1 && t.pixels == pixels, "empty scene counts one view");
        expect(t.opaque == Stats::Pass{} && t.transparent == Stats::Pass{}, "empty scene has no draws");
    }

    // Repeated placements: four opaque and two blended copies of one triangle.
    render::Scene repeated = fixture();
    for (int i = 0; i < 4; ++i)
        place(repeated, 0, 0, 3);
    for (int i = 0; i < 2; ++i)
        place(repeated, 1, 0, 3);
    repeated.instanceRuns = true;
    {
        render::Renderer<> r(repeated);
        Stats s;
        expect(s.record(repeated, r.prepare(view)) == Status::accepted, "repeated scene accepted");
        expect(same(s.totals().opaque, 4, 1, 4, 1), "four opaque copies merge into one call");
        expect(same(s.totals().transparent, 2, 1, 2, 1), "equal-depth blended copies merge");
        expect(s.record(repeated, r.prepare(view)) == Status::accepted, "second frame accepted");
        const auto& t = s.totals();
        expect(t.views == 2 && t.pixels == 2 * pixels && same(t.opaque, 8, 2, 8, 2) &&
                   same(t.transparent, 4, 2, 4, 2),
               "totals accumulate across frames");
    }
    {
        auto holed = repeated;
        holed.nodes[1].visible = false;
        render::Renderer<> r(holed);
        Stats s;
        expect(s.record(holed, r.prepare(view)) == Status::accepted && same(s.totals().opaque, 3, 2, 3, 1),
               "a hidden copy splits the run");
    }
    {
        auto single = repeated;
        single.instanceRuns = false;
        render::Renderer<> r(single);
        Stats s;
        expect(s.record(single, r.prepare(view)) == Status::accepted && same(s.totals().opaque, 4, 4, 4, 1) &&
                   same(s.totals().transparent, 2, 2, 2, 1),
               "disabled batching issues one call per placement");
    }

    // Nonrepeated placements: changed material or range never merges.
    {
        render::Scene mixed = fixture();
        mixed.instanceRuns = true;
        place(mixed, 0, 0, 3);     // triangle
        place(mixed, 2, 0, 3);     // same range, other material
        place(mixed, 0, 3, 6);     // two triangles
        place(mixed, 1, 3, 6);     // near blended pair
        place(mixed, 1, 0, 3, -1); // far blended triangle, sorted first
        render::Renderer<> r(mixed);
        Stats s;
        expect(s.record(mixed, r.prepare(view)) == Status::accepted, "mixed scene accepted");
        expect(same(s.totals().opaque, 3, 3, 4, 3), "distinct opaque placements keep calls and rebind");
        expect(same(s.totals().transparent, 2, 2, 3, 1), "back-to-front blended order is not merged");
    }

    // Negative controls. Every rejection leaves the totals untouched.
    {
        render::Scene scene = fixture();
        place(scene, 0, 0, 3);
        place(scene, 1, 3, 6);
        render::Renderer<> r(scene);
        Stats s;
        expect(s.record(scene, r.prepare(view)) == Status::accepted, "control frame accepted");
        const auto before = s.totals();
        const render::FramePacket<> good = r.prepare(view);
        const auto rejects = [&](const render::FramePacket<>& packet, Status expected, const char* what) {
            expect(s.record(scene, packet) == expected && s.totals() == before, what);
        };
        auto bad = good;
        bad.opaque.push_back(7);
        rejects(bad, Status::malformed, "unknown draw ID");
        bad = good;
        bad.view.screen = glm::vec4(0);
        rejects(bad, Status::malformed, "zero-sized view");
        bad = good;
        bad.view.screen.x = 64.5f;
        rejects(bad, Status::malformed, "fractional width");
        bad = good;
        bad.view.screen.y = std::numeric_limits<float>::quiet_NaN();
        rejects(bad, Status::malformed, "NaN height");
        bad = good;
        bad.view.screen.x = 2 * Stats::maxSide;
        rejects(bad, Status::malformed, "oversized width");
        bad = good;
        bad.instances.pop_back();
        rejects(bad, Status::malformed, "instance buffer shorter than the scene");
        bad = good;
        bad.instances.push_back({});
        rejects(bad, Status::malformed, "instance buffer longer than the scene");
        bad = good;
        bad.view.sampling = render::Sampling::temporal;
        rejects(bad, Status::sampled, "temporal sampling");
        bad = good;
        bad.view.sampling = render::Sampling::progressive;
        rejects(bad, Status::sampled, "progressive sampling");
        bad = good;
        bad.wireframe.push_back(false);
        rejects(bad, Status::malformed, "wireframe flags for another material set");
        bad = good;
        bad.gpuDriven = true;
        rejects(bad, Status::gpuDriven, "GPU-driven flag");
        bad = good;
        bad.wireframe[0] = true;
        rejects(bad, Status::wireframe, "wireframe flag");

        auto indirect = view;
        indirect.gpuDriven = true;
        rejects(r.prepare(indirect), Status::gpuDriven, "GPU-driven frame from the renderer");
        auto accumulated = view;
        accumulated.sampling = render::Sampling::temporal;
        rejects(r.prepare(accumulated), Status::sampled, "temporal frame from the renderer");
        accumulated.sampling = render::Sampling::progressive;
        rejects(r.prepare(accumulated), Status::sampled, "progressive frame from the renderer");
        scene.materials[0].wireframe = true;
        rejects(r.prepare(view), Status::wireframe, "wireframe frame from the renderer");
        scene.materials[0].wireframe = false;
        scene.draws[1].indexCount = 12;
        rejects(r.prepare(view), Status::malformed, "draw range outside the scene indices");
        scene.draws[1].indexCount = 6;

        expect(s.record(scene, good) == Status::accepted && s.totals().views == before.views + 1,
               "a valid packet is accepted after rejections");
    }

    // Bounds: 32 maximal views reach 2^53 pixels exactly. One more saturates.
    {
        const render::Scene empty{};
        render::FramePacket<> huge;
        huge.view.screen = glm::vec4(Stats::maxSide, Stats::maxSide, 0, 0);
        Stats s;
        bool all = true;
        for (int i = 0; i < 32; ++i)
            all = s.record(empty, huge) == Status::accepted && all;
        const auto full = s.totals();
        expect(all && full.pixels == Stats::limit && full.views == 32, "maximal views reach the limit");
        expect(s.record(empty, huge) == Status::saturated && s.totals() == full,
               "saturation preserves totals");
    }

    // CPU timing, exceptions and reset.
    {
        Stats s;
        int ran = 0;
        const auto t = s.time([&] { ++ran; });
        const auto ms = s.cpuMilliseconds();
        expect(ran == 1 && t.count() >= 0 && s.totals().timed == 1 && ms && *ms >= 0,
               "time runs the command once and records CPU time");
        expect(s.totals().views == 0 && s.totals().opaque == Stats::Pass{}, "timing does not count draws");
        const auto before = s.totals();
        bool thrown = false;
        try {
            s.time([] { throw std::runtime_error("command failed"); });
        } catch (const std::runtime_error&) {
            thrown = true;
        }
        expect(thrown && s.totals() == before, "a throwing command propagates and adds nothing");

        render::Scene scene = fixture();
        place(scene, 0, 0, 3);
        render::Renderer<> r(scene);
        expect(s.record(scene, r.prepare(view)) == Status::accepted, "timed collector counts frames");
        s.clear();
        expect(s.totals() == Stats::Totals{} && !s.cpuMilliseconds(), "clear resets every counter");
        expect(s.record(scene, r.prepare(view)) == Status::accepted && s.totals().views == 1 &&
                   same(s.totals().opaque, 1, 1, 1, 1),
               "counting resumes after clear");
    }

    if (failures == 0)
        std::puts("frame-stats: all checks passed");
    return failures == 0 ? 0 : 1;
}
