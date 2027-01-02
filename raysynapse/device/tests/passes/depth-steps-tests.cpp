// SPDX-License-Identifier: MIT
// The steps that read the depth of the camera, with the real effects on the recording device.
#include "../../passes/depth-steps.hpp"
#include "../../transport.hpp"
#include "draw-lists.hpp"
#include "recorded-view.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu;
using test::Recorded;
using test::RecordedView;
using test::lends;
using test::require;
namespace steps = passes::scene;
namespace mx = passes::mixed;
namespace vis = passes::visibility;
using Labels = std::vector<std::string>;
using Loans = std::vector<std::pair<steps::Image, bool>>;
using enum steps::Image;

template<class Error, class Test>
void refuse(std::string_view reason, Test test) {
    try {
        test();
    } catch (const Error& issue) {
        if (issue.what() == reason)
            return;
        throw std::runtime_error(std::string("Expected: ") + std::string(reason) + ", not " + issue.what());
    }
    throw std::runtime_error(std::string("Not refused: ") + std::string(reason));
}

// Another way to pick clusters again. The pass itself has tests of its own.
struct Picks {
    void pickAgain(Recorded&, Recorded::Recorder& recorder) {
        recorder.begin("Pick clusters again");
        recorder.end();
    }
};

constexpr rhi::Extent whole{257, 129};
constexpr mx::Inputs attached{.depth = 1, .color = 2, .motion = 3, .history = {4, 5}};
constexpr unsigned coverage = 64; // Where the shade starts in the light buffer.
constexpr std::uint64_t lightBytes = coverage + 257 * 129 * 8;

// The sun and a lamp march over the depth.
detail::ContactPlan lights() {
    detail::ContactPlan plan{.sun = true};
    plan.count = 2;
    for (auto& f : plan.frames) {
        f.layout = {coverage / 4, whole.width, whole.height, 1};
        f.depth.x = 1;
        f.fans[0] = {0, 0, 3, 2};
        f.lamp.z = 2;
    }
    return plan;
}

struct Frame {
    test::DrawLists lists;
    const steps::Shaders shaders{lists.scene, true, {}};
    Recorded gpu;
    detail::ContactPlan contacts = lights();
    const mx::Camera camera;
    mx::Sequence sequence;
    const mx::Binding shade;
    mx::Recording work;
    RecordedView view;

    explicit Frame(const mx::View& of = {}, bool touching = false)
        : camera(filled(of), attached, touching ? &contacts : nullptr, lightBytes),
          shade(!touching ? mx::Binding{} : mx::Binding{1, 1, whole, 1, 9, lightBytes, coverage, {coverage / 4, whole.width, 0, whole.height}}),
          work(sequence, camera, shade), view(shaders, {.draws = lists.scene.draws}, gpu, camera.view) {
        view.images = attached, view.shade = shade;
    }
    [[nodiscard]] static mx::View filled(mx::View of) {
        of.slot = 1, of.samples = 1, of.raster = of.output = whole;
        return of;
    }
    void pass(const char* label, rhi::Place place, bool before) {
        view.open({.label = label, .place = place, .colour = {.before = before && place != rhi::Place::depth}, .depth = {.before = before}});
        view.close();
    }
    void wholeDepth() {
        pass("Depth", rhi::Place::depth, false);
        work.stored(attached, mx::Producer::fill);
    }
    [[nodiscard]] const Labels& labels() const { return gpu.world->labels; }
};

// Objects behind something, and clusters where there are some.
struct Hiding : Frame {
    vis::DepthPyramid<Recorded> farthest;
    vis::HiddenObjects<Recorded> hiding;
    hidden::Plan plan;
    Picks picks;
    vis::Recovery recovery;
    vis::Rounds rounds;

    explicit Hiding(vis::Recovery how) : recovery(how), rounds(lists.now, nullptr, plan, 65, recovery) {
        const auto matrix = glm::mat4(2);
        constexpr glm::uvec2 pixels{whole.width, whole.height};
        plan.begin(65);
        for (unsigned id = 0; id < 65; ++id)
            plan.add(id, {glm::vec3(0), glm::vec3(1)}, 1000);
        farthest.add(gpu, 3, 1, false);
        hiding.add(gpu, 3, false);
        const auto slot = view.slot();
        require(farthest.reserve(gpu, slot, pixels) == rhi::Fit::yes && hiding.reserve(gpu, slot, plan.boxes.size(), plan.words()) == rhi::Fit::yes,
                "There is memory for the test");
        hiding.begin(gpu, slot, plan, matrix, pixels, true, farthest.begin(gpu, slot, pixels, true, matrix, false));
    }
    void record() {
        steps::visibleParts(view, work, rounds, farthest, recovery.clusters ? &picks : nullptr, hiding,
                            [&](bool before) { pass(before ? "The rest" : "In front", rhi::Place::depth, before); });
    }
};

void whatHides() {
    {
        Hiding both({.clusters = true, .objects = true});
        both.record();
        require(both.labels() == Labels{"In front", "Depth pyramid", "Pick clusters again", "Look for hidden objects", "The rest"},
                "The rest draws after everything has looked at what stands in front");
        require(lends(both.view, Loans{{depth, false}}), "Only the pyramid reads the depth");
        require(both.work.hasDepth(), "The camera draws a depth again that is whole");
    }
    {
        Hiding objects({.objects = true});
        objects.record();
        require(objects.labels() == Labels{"In front", "Depth pyramid", "Look for hidden objects", "The rest"}, "A view without clusters picks some");
    }
    {
        Hiding none({});
        none.record();
        require(none.labels().empty() && none.view.loans.empty() && !none.work.hasDepth(), "Without anything to hide the step costs nothing");
    }
    // No pass can go on with this depth. It has the objects in front alone, and nothing may read it as that of the camera.
    Hiding once({.objects = true, .reload = false});
    once.record();
    require(once.labels() == Labels{"In front", "Depth pyramid", "Look for hidden objects"}, "The rest goes on with a depth that is gone");
    require(!once.work.hasDepth(), "A part of the depth passes for all of it");
}

// What a view prepares, in the one order for all APIs, with and without memory.
void prepares() {
    constexpr glm::uvec2 pixels{whole.width, whole.height};
    const auto matrix = glm::mat4(2);
    Frame frame({});
    auto& gpu = frame.gpu;
    vis::DepthPyramid<Recorded> farthest;
    vis::HiddenObjects<Recorded> hiding;
    farthest.add(gpu, 3, 1, false);
    hiding.add(gpu, 3, false);
    hidden::Plan plan;
    vis::ViewWaits waits;
    const auto fill = [&] {
        plan.begin(65);
        for (unsigned id = 0; id < 65; ++id)
            plan.add(id, {glm::vec3(0), glm::vec3(1)}, 1000);
    };
    unsigned asked = 0;
    const auto look = [&](bool picking, rhi::Fit room) {
        return vis::lookAtOnce(gpu, farthest, hiding, waits, {0, pixels, true, false, picking, matrix, plan}, [&] {
            ++asked;
            return room == rhi::Fit::yes ? farthest.reserve(gpu, 0, pixels) : room;
        });
    };
    plan.begin(65);
    auto now = look(false, rhi::Fit::yes);
    require(!now.culling && !now.looks && !asked && !farthest.has(0), "A view that hides nothing asks for memory");
    fill();
    now = look(true, rhi::Fit::no);
    require(!now.culling && !now.looks && now.seen.cut && !now.seen.fresh, "Something is hidden without a depth to look at");
    require(!plan.active() && plan.refused() == std::string_view(vis::MemoryWait::noMemory) && waits.of(0).rests(), "A view without memory does not say so");
    fill();
    now = look(false, rhi::Fit::yes);
    require(now.culling && now.looks && plan.active() && asked == 2, "A view with memory tests its objects");
    plan.begin(65);
    now = look(true, rhi::Fit::yes);
    require(!now.culling && now.looks && asked == 3, "Clusters look at the depth without an object test");
    // A browser answers later and says why itself.
    fill();
    bool told = false;
    now = vis::look(gpu, farthest, hiding, {0, pixels, true, false, false, matrix, plan}, [] { return rhi::Fit::later; }, [&](bool looks) {
        told = !looks;
        plan.refuse("later");
        return false;
    });
    require(told && !now.culling && plan.refused() == std::string_view("later"), "The API hears that the pyramid is not there yet");
}

void shade() {
    mx::ContactPass<Recorded> marches;
    {
        Frame frame({}, true);
        marches.add(frame.gpu, 3, 1);
        frame.view.atomics = true;
        refuse<std::invalid_argument>("Contact dispatch lacks the selected depth or light buffer",
                                      [&] { steps::contactShadows(frame.view, frame.work, marches); });
        require(frame.labels().empty(), "A refused step has recorded something");
        frame.wholeDepth();
        frame.view.shade.lights = 8;
        refuse<std::invalid_argument>("Contact dispatch lacks the selected depth or light buffer",
                                      [&] { steps::contactShadows(frame.view, frame.work, marches); });
        frame.view.shade = frame.shade;
        steps::contactShadows(frame.view, frame.work, marches);
        require(frame.labels() == Labels{"Depth", "Contact shadows"} && lends(frame.view, Loans{{depth, false}, {light, true}}),
                "The marches read the depth and write into the light buffer");
    }
    {
        Frame traced({.traced = true});
        unsigned rays = 0;
        const auto trace = [&] { ++rays; };
        refuse<std::invalid_argument>("Lighting requires this camera's stored depth", [&] { steps::shadowRays(traced.view, traced.work, trace); });
        require(!rays && traced.labels().empty(), "Rays start before there is a depth");
        traced.wholeDepth();
        steps::shadowRays(traced.view, traced.work, trace);
        require(rays == 1 && traced.labels() == Labels{"Depth", "Shadow rays"}, "Rays start once, on the whole depth");
    }
    Frame without({.points = true});
    without.wholeDepth();
    steps::contactShadows(without.view, without.work, marches);
    require(without.labels() == Labels{"Depth"}, "A view without contact shadows pays for them");
}

struct Corners : Frame {
    passes::lighting::PointPass<Recorded> points;
    passes::occlusion::FieldPass<Recorded> field;
    passes::occlusion::Choice choice;
    explicit Corners(bool now)
        : Frame({.points = now, .occlusion = true, .current = now}),
          choice{.source = passes::occlusion::Source::field, .rays = now, .early = now} {
        points.add(gpu, 3, 1, true, true);
        field.create(gpu, 3, 1, true, "", true);
        (void)field.prepare(gpu, view.slot(), {.size = {whole.width, whole.height}, .camera = {{}, {0, 0, -1}}, .accumulate = true},
                            {.enabled = true, .quality = OcclusionQuality::traced}, choice, 4096);
        require(field.running() && field.current() == now, "The field is of the other frame");
    }
    void shine() { steps::lightPoints(view, work, points, {}, {.selected = {.probes = true, .occlusion = false}, .groups = {20, 12}, .bytes = 4}); }
    void darken() {
        detail::Constants constants{};
        constants.vp = glm::mat4(1), constants.bounce.w = -32;
        steps::ambientOcclusion(view, work, field, field.pending().lens(constants, true, false, 4096, 1 << 26));
    }
};

void corners() {
    {
        Corners now(true);
        refuse<std::invalid_argument>("Lighting requires this camera's stored depth", [&] { now.shine(); });
        now.wholeDepth();
        refuse<std::logic_error>("Unexpected or repeated early lighting pass", [&] { now.darken(); });
        now.shine();
        require(lends(now.view, Loans{{depth, false}, {light, true}}), "The points stand on the depth and write into the light buffer");
        now.view.loans.clear();
        now.darken();
        require(now.labels() == Labels{"Depth", "Light points", "Ambient occlusion"}, "Rays start at the points of this view");
        require(lends(now.view, Loans{{depth, false}, {motion, false}, {light, false}, {clouds, false}}), "Occlusion only reads what the view lends");
        refuse<std::logic_error>("Unexpected or repeated early lighting pass", [&] { now.darken(); });
    }
    // Rays ask what the clouds leave of the sun. Without clouds the sky is clear, and without a sky any buffer serves.
    const std::pair<std::vector<steps::Image>, Loans> skies[]{
        {{clouds}, {{clouds, false}, {clearSky, false}}}, {{clouds, clearSky}, {{clouds, false}, {clearSky, false}, {light, false}}}};
    for (auto [absent, wanted] : skies) {
        Corners under(true);
        under.view.absent = absent;
        under.wholeDepth(), under.shine();
        under.view.loans.clear();
        under.darken();
        wanted.insert(wanted.end(), {{depth, false}, {motion, false}, {light, false}});
        require(lends(under.view, wanted), "Occlusion misses the light under a clear sky");
    }
    // For the next view it comes last, when the depth schedule has gone on to the scene.
    Corners next(false);
    (void)next.work.opaque(attached, {}, true);
    next.pass("Opaque", rhi::Place::camera, false);
    next.darken();
    require(next.labels() == Labels{"Opaque", "Ambient occlusion"}, "Occlusion for the next view follows the scene");
}

// A place that is open ends before an effect, and a depth that its pass dropped is not lent.
void places() {
    Frame frame;
    frame.view.open({.label = "Depth", .place = rhi::Place::depth});
    (void)frame.view.recorder();
    frame.view.done();
    frame.view.open({.label = "Opaque", .place = rhi::Place::camera, .depth = {.after = false}});
    frame.view.close();
    refuse<std::logic_error>("An effect reads a depth that no pass has kept", [&] { (void)frame.view.lent(depth); });
    refuse<std::logic_error>("An effect writes into a picture of the camera", [&] { (void)frame.view.lent(motion, true); });
}
} // namespace

int main() try {
    whatHides();
    prepares();
    shade();
    corners();
    places();
    std::cout << "Depth step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
