// SPDX-License-Identifier: MIT
#include "../../pipeline.hpp"
#include "../../passes/frame-steps.hpp"
#include "../../passes/view-plan.hpp"
#include "../../transport.hpp"
#include "recorded-view.hpp"
#include <algorithm>
#include <iostream>
#include <ranges>

namespace {
using namespace raysynapse::gpu;
using test::Recorded;
using test::RecordedView;
using Image = passes::scene::Image;
using rhi::Look;
using rhi::Place;
namespace steps = passes::scene;
namespace fo = passes::frame;
namespace mx = passes::mixed;
using Labels = std::vector<std::string>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// Effects that an adapter links or makes in its own way.
struct Sky {
    bool clouds = false;
    [[nodiscard]] bool marched() const { return clouds; }
    [[nodiscard]] detail::FlashHead strike() const { return {}; }
    void record(Recorded&, Recorded::Recorder& recorder) { recorder.begin("Open sky"), recorder.end(); }
    void farAir(Recorded&, Recorded::Recorder& recorder, const Recorded::Lent&, const detail::AirTable&) { recorder.begin("Far air"), recorder.end(); }
};
struct Trace {
    struct View {
        passes::reflection::History past;
        struct { unsigned levels = 5; } before;
    };
    struct Loans {
        Recorded::Lent surface, position, before;
        bool mirrored = false;
    };
    mutable std::vector<Loans> got;
    void record(Recorded&, Recorded::Recorder& recorder, View&, const Loans& loans, const detail::ReflectionConstants& numbers, unsigned turn) const {
        require(turn == 1 && numbers.march.w == 5, "The trace of another view");
        recorder.begin("Reflections"), recorder.end();
        got.push_back(loans);
    }
};
using Picks = passes::selection::ClusterPass<Recorded>;

// One view of a scene: object 0 is solid, 1 is glass that shows a copy of it, and 2 blends.
struct Frame {
    Recorded gpu;
    raysynapse::render::Scene scene;
    std::vector<raysynapse::render::Instance> instances{3};
    detail::ViewPacket packet;
    Effects effects;
    passes::view::Prepared<detail::Constants> now{};
    passes::ViewEffects<Recorded> parts;
    passes::SceneEffects<Recorded> kept;
    Sky sky;
    Trace trace;
    Trace::View traced;
    std::vector<unsigned> solid{0};
    std::vector<std::uint8_t> seeing = std::vector<std::uint8_t>(1);
    bool upscale = false, overlay = false, apart = false;
    bool leaves = false;                // masks() leaves a place open.
    bool fails = false;                 // drawSky() throws, with the pass of the camera open.
    std::vector<Recorded::Source> tree; // What hardware rays hit. before() lends it for the probes alone.
    std::vector<fo::Step> skipped;
    std::optional<fo::Step> end; // after() ends the view there.
    // What came of it.
    std::vector<fo::Step> begun, done;
    std::vector<RecordedView::Pass> passes;
    std::uint64_t solved = 0;
    bool behind = true; // The programs of the last draw read what is behind them.

    Frame() {
        scene.materials.resize(3);
        scene.materials[1].lobes.transmission = 1;
        for (unsigned i = 0; i < 3; ++i) {
            scene.draws.push_back({.material = i, .firstIndex = 0, .indexCount = 30});
            scene.draws[i].minimum = glm::vec3(-.5f), scene.draws[i].maximum = glm::vec3(.5f);
            instances[i].world = glm::mat4(1);
            instances[i].world[3] = {0, 0, -10.f - float(i), 1};
        }
        packet.instances = instances;
        packet.temporal.width = packet.temporal.height = 64;
        packet.camera = {.eye = {}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 1, .nearClip = .1f, .farClip = 100};
        now.pictured = now.opened = true;
        now.frame.vp = glm::mat4(1);
    }
    template <fo::Api api> bool record() {
        const steps::Shaders shaders{scene, true, 1};
        const passes::material::Binding live{{1, 2, 3, {4, 5}, upscale ? 6u : 0u}, {11, 12, 13}};
        const mx::Camera camera({.slot = 0, .samples = 1, .raster = {64, 64}, .output = {64, 64}, .upscale = upscale}, live.images, nullptr, 0);
        mx::Sequence queue;
        mx::Recording work(queue, camera, {});
        now.surfaces.copies = mx::copies(scene, solid, packet.transparent, seeing, shaders.lobes, true, true, false);
        const passes::material::Surfaces surfaces(work, live.mesh, scene, 3, shaders.lobes, seeing);
        const auto holes = [](unsigned) { return false; };
        steps::Solids solids{surfaces, [&] { return live; }, holes, false, false, false};
        clusters::Current collected;
        passes::visibility::Rounds rounds(collected, nullptr, packet.hidden, scene.draws.size(), {});
        RecordedView view(shaders, {.draws = scene.draws}, gpu, camera.view);
        view.images = live.images;
        detail::ThinDraws thin;
        passes::transparency::Lists late;
        late.begin();
        detail::ReceiverDraws receivers;
        FrameStats::Totals counts;
        const detail::VolumeFrame smoke;
        passes::volume::Pending gas;
        passes::fog::Pending mist;
        const passes::lighting::Bounce bounce(tree.empty() ? 0 : 65, tree.empty() ? 0 : 1, false);
        std::span<const Recorded::Source> hits;
        auto& log = gpu.world->labels;
        const auto say = [&](const char* what) { return [&log, what] { log.emplace_back(what); }; };
        const auto before = [&](fo::Step step) {
            begun.push_back(step);
            hits = step == fo::bounce ? tree : std::span<const Recorded::Source>();
            return !std::ranges::contains(skipped, step);
        };
        const auto after = [&](fo::Step step) { return done.push_back(step), step != end; };
        const auto still = []() -> Recorded::Lent { throw std::logic_error("A view without a pose lends its vertices"); };
        fo::Body body{
            .content = fo::Content{
                .now = now, .packet = packet, .camera = camera, .work = work, .shaders = shaders, .lobed = shaders, .solids = solids, .opaque = solid,
                .thin = thin, .overlay = overlay, .blended = packet.transparent, .seeing = seeing, .early = {}, .capture = {.apart = true},
                .blending = {}, .late = late, .receivers = receivers, .rounds = rounds, .counts = &counts},
            .effects = fo::Effects{
                .settings = effects, .parts = parts, .kept = kept, .has = {.bounce = !tree.empty(), .pages = true, .sun = true},
                .sky = &sky, .rain = static_cast<passes::weather::Falling<Recorded>*>(nullptr), .picks = static_cast<Picks*>(nullptr),
                .trace = &trace, .traced = &traced, .turn = 1, .smoke = smoke, .gas = gas, .mist = mist, .bounce = bounce,
                .pose = fo::Pose{false, false, still, still}, .picture = {}},
            .hooks = fo::Hooks{
                .before = before, .after = after,
                .drawSky = [&](bool mirrored) {
                    if (fails)
                        throw std::runtime_error("The sky fails");
                    log.emplace_back(mirrored ? "The mirrored sky" : "The sky");
                },
                .strips = [](bool) {}, .pages = say("Pages"), .above = [](const auto&, const Recorded::Source&, auto&&) {},
                .mirror = [](Trace::Loans& loans) { loans.mirrored = true; }, .clouds = say("Clouds"),
                .reads = [&](const steps::Behind& behind) { this->behind = behind.light; },
                .copied = [] { return passes::transparency::Binding{0, 2, 20, 21}; },
                .copy = [&](bool) { view.close(), log.emplace_back("Copy"); },
                .snapshot = say("Snapshot"),
                .masks = [&] {
                    log.emplace_back("Masks");
                    if (leaves)
                        view.open({.label = "Late", .place = Place::camera, .colour = {.before = true}, .depth = {true, false}});
                }},
            .own = fo::Own{
                .hits = [&] { return hits; },
                .behind = [&](bool keeps) {
                    log.emplace_back("Behind");
                    if (apart) {
                        view.close();
                        view.open({.label = "Opaque", .place = Place::camera, .colour = {.before = true}, .depth = {true, keeps}});
                    }
                },
                .covered = [&](bool) { log.emplace_back("Covered"); },
                .apart = apart}};
        const bool whole = fo::record<api>(view, body);
        view.done(); // Whatever a step has left open, also after an early end.
        passes = view.passes;
        solved = body.solved;
        return whole;
    }
    [[nodiscard]] const Labels& labels() const { return gpu.world->labels; }
    void is(const Labels& wanted, const char* message) const {
        if (labels() == wanted)
            return;
        std::string text = message;
        for (const auto& label : labels())
            text += "\n  " + label;
        throw std::runtime_error(text);
    }
};

void plain() {
    Frame frame;
    frame.packet.transparent = {2};
    require(frame.record<fo::d3d12>(), "A view ends early");
    frame.is({"Open sky", "Pages", "Reflective shadow map", "Opaque", "The sky", "Behind", "Snapshot", "Transparent", "Covered", "Masks"}, "The steps of a plain view");
    require(frame.passes.back().on, "Nothing splits the solid from the blended surfaces, and yet they have two passes");
    // Every step that this view has comes once, in the order of the frame.
    require(frame.begun == frame.done && std::ranges::equal(frame.begun, fo::order<fo::d3d12> | std::views::filter([](fo::Step step) {
        return fo::Has{.sky = true, .pages = true, .sun = true}(step);
    })), "The steps of another view");
}

// Something reads the solid picture or lies over all of it, so its pass closes before the snapshot.
void splits() {
    Frame glass;
    glass.solid = {0, 1}, glass.packet.transparent = {2};
    require(glass.record<fo::webgpu>(), "Glass ends the view");
    glass.is({"Open sky", "Pages", "Reflective shadow map", "Opaque", "The sky", "Behind", "Snapshot", "Copy", "Transmission", "Transparent", "Covered", "Masks"},
             "The steps of a view with glass");
    require(std::ranges::count(glass.passes, true, &RecordedView::Pass::on) == 1, "The blended surfaces open a pass of their own behind the glass");
    require(!glass.behind, "After the last surface something is still behind");

    Frame clouds;
    clouds.sky.clouds = clouds.upscale = true;
    clouds.packet.transparent = {2};
    require(clouds.record<fo::d3d12>(), "Clouds end the view");
    clouds.is({"Open sky", "Pages", "Reflective shadow map", "Opaque", "The sky", "Behind", "Snapshot", "Clouds", "Transparent", "Covered", "Masks"},
              "The steps of a view with clouds and an upscaler");
    require(clouds.passes.back().opening.place == Place::masks && !clouds.passes.back().on, "What stands in front leaves no mask");

    Frame high; // Clouds lie over the finished solid scene, also where nothing else needs it.
    high.sky.clouds = true, high.packet.transparent = {2};
    require(high.record<fo::webgpu>(), "Clouds alone end the view");
    high.is({"Open sky", "Pages", "Reflective shadow map", "Opaque", "The sky", "Behind", "Snapshot", "Clouds", "Transparent", "Covered", "Masks"},
            "The steps of a view with clouds alone");
    require(!high.passes.back().on, "The solid scene and what covers the clouds share a pass");

    Frame late;
    late.upscale = late.leaves = true;
    late.packet.transparent = {2};
    require(late.record<fo::webgpu>() && late.labels().back() == "Late", "The last step ends the view");

    Frame apart;
    apart.apart = true;
    require(apart.record<fo::vulkan>(), "A second pass ends the view");
    const auto& passes = apart.passes;
    const auto first = std::ranges::find(passes, Place::camera, [](const auto& pass) { return pass.opening.place; });
    require(first != passes.end() && first->opening.colour.after && first->opening.depth.after, "The pass behind the sky lost the solid surfaces");
}

// The surfaces that reflect and their trace. Vulkan captures first, and its depth follows.
void reflections() {
    for (const bool mirror : {false, true}) {
        Frame frame;
        frame.now.reflection.active = true;
        frame.packet.receivers = {0};
        if (mirror)
            frame.packet.mirror.index = 0, frame.packet.mirrorDraws = {0};
        require(frame.record<fo::d3d12>(), "Reflections end the view");
        require(frame.trace.got.size() == 1 && frame.trace.got[0].mirrored == mirror, "The trace has the wrong mirror");
        const auto& loans = frame.trace.got[0];
        const auto from = [](Image image) { return RecordedView::source(image).id; };
        require(loans.surface.source.id == from(Image::colour) && loans.position.source.id == from(Image::motion) &&
                loans.before.source.id == from(Image::history), "The trace starts from other images");
        const auto has = [&](const char* label) { return std::ranges::contains(frame.labels(), label); };
        require(has("The mirrored sky") == mirror, "The mirrored view has no sky, or another view has one");
        require(has("Reflections"), "Nothing traces");
    }
    const auto place = [](const std::vector<fo::Step>& steps, fo::Step step) { return std::ranges::find(steps, step) - steps.begin(); };
    Frame first;
    first.now.reflection.active = true, first.packet.receivers = {0};
    require(first.record<fo::vulkan>() && place(first.begun, fo::reflections) < place(first.begun, fo::visibility), "The capture clears the first depth");
    // Where clusters look again, that depth finds what the capture then needs.
    Frame again;
    again.now.reflection.active = true, again.packet.receivers = {0};
    require(again.record<fo::vulkanAgain>() && place(again.begun, fo::visibility) < place(again.begun, fo::surfaces) &&
            place(again.begun, fo::surfaces) < place(again.begun, fo::reflections) && again.trace.got.size() == 1, "The capture misses what clusters find again");
}

// An adapter with hardware ray tracing builds its acceleration structures in this frame, so before() provides them
// immediately before use.
void rays() {
    Frame frame;
    auto& light = frame.parts.bounce;
    light.create(frame.gpu, "", false), light.add(frame.gpu, true), light.addTraced(frame.gpu, true);
    auto trees = frame.gpu.buffer({.bytes = 64, .label = "Trees", .written = true});
    frame.gpu.write(trees, 0, std::array<std::byte, 64>{});
    frame.tree.assign(3, frame.gpu.source(trees));
    require(frame.record<fo::d3d12>() && std::ranges::contains(frame.labels(), "Bounce light"), "The probes take no light");
    require(frame.solved == detail::probeSnapshotBytes(65), "The body does not say what the solve has used");
    const auto& world = *frame.gpu.world;
    require(world.items.at(frame.tree[0].id).used == world.frame, "The rays of the probes hit nothing");
}

// An adapter can end a view, and can say that a step has no work after all.
void ends() {
    Frame early;
    early.end = fo::opaque;
    early.packet.transparent = {2}; // Without the end, the pass would stay open for it.
    require(!early.record<fo::webgpu>(), "The view goes on");
    early.is({"Open sky", "Pages", "Reflective shadow map", "Opaque", "The sky", "Behind"}, "Something draws after the end");
    require(early.begun.back() == fo::opaque && early.done.back() == fo::opaque, "Another step was the last one");

    Frame less;
    less.skipped = {fo::sun, fo::clouds};
    less.sky.clouds = true;
    require(less.record<fo::d3d12>(), "A step without work ends the view");
    require(!std::ranges::contains(less.labels(), "Reflective shadow map") && !std::ranges::contains(less.labels(), "Clouds"), "A step without work runs");
    require(std::ranges::contains(less.done, fo::sun), "after() misses a step without work");

    // A step that throws leaves nothing for the next view, and nothing open.
    Frame thrown;
    thrown.fails = true;
    bool caught = false;
    try {
        (void)thrown.record<fo::d3d12>();
    } catch (const std::runtime_error&) {
        caught = true;
    }
    require(caught && thrown.begun.back() == fo::opaque && thrown.done.back() != fo::opaque, "The fault of a step is lost");
    thrown.fails = false, thrown.gpu.world->labels.clear();
    require(thrown.record<fo::d3d12>(), "After a fault no view is whole");
    thrown.is({"Open sky", "Pages", "Reflective shadow map", "Opaque", "The sky", "Behind", "Snapshot", "Covered", "Masks"}, "The view after a fault");

    Frame none;
    none.now.pictured = none.now.opened = false;
    none.sky.clouds = true;
    require(none.record<fo::d3d12>(), "A view without a sky ends early");
    none.is({"Pages", "Reflective shadow map", "Opaque", "Behind", "Snapshot", "Covered", "Masks"}, "A sky without a view");
}

} // namespace

int main() try {
    plain();
    splits();
    reflections();
    rays();
    ends();
    std::cout << "The body of a frame passes\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
