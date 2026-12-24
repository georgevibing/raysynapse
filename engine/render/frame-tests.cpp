#include "append.hpp"
#include "bend.hpp"
#include "billboard.hpp"
#include "encode.hpp"
#include "renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace engine::render;

void check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

void rejects(auto operation, const char* message) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

glm::mat4 at(float x, float depth) {
    return glm::translate(glm::mat4(1), glm::vec3(x, 0, -depth));
}

// A print studio with two sheets sharing a mesh and a translucent overlay.
Scene studio() {
    Scene scene;
    scene.vertices.resize(3);
    scene.vertices[0].position = {-.5f, -.5f, 0};
    scene.vertices[1].position = {.5f, -.5f, 0};
    scene.vertices[2].position = {0, .5f, 0};
    scene.indices = {0, 1, 2};
    scene.nodes = {{"press"}, {"paper", 0, at(0, 3)}, {"spare", -1, at(12, 3)}, {"film", -1, at(0, 2)}};
    scene.updateWorld();
    scene.materials.resize(2);
    scene.materials[1].blend = true;
    for (unsigned i = 0; i < 3; ++i)
        scene.draws.push_back({i + 1, i == 2 ? 1u : 0u, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    return scene;
}

ViewInput view() {
    return {.camera = Perspective{{0, 0, 0}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 20},
            .width = 800,
            .height = 600,
            .time = 1,
            .sampling = Sampling::temporal,
            .gpuDriven = false};
}

void checkStaticDraws() {
    struct Frame : FramePacket<0> {
        bool unchangedSurfaces = false;
    };
    struct Style : ScenePolicy {
        bool visible = true, casts = true, page = true, reflects = true;
        float gain = 0;
        std::uint32_t layers = 1, outline = 0;
        void configure(unsigned id, const Material&, DrawStyle& style) const {
            if (id == 1) {
                style.visible = visible;
                style.castsShadow = casts;
                style.castsShadowMap = page;
                style.reflects = reflects;
                style.emissive.x = gain;
                style.layers = layers;
                style.outline = outline;
            }
        }
    } style;
    auto scene = studio();
    Renderer<0, Frame> renderer(scene);
    const auto unchanged = [&] {
        renderer.output().unchangedSurfaces = true;
        return renderer.prepare(view(), {}, style).unchangedSurfaces;
    };
    check(!unchanged() && unchanged(), "A first frame cannot certify a stationary scene");
    style.visible = false;
    check(!unchanged() && unchanged(), "Visibility invalidates a hold");
    style.visible = true;
    check(!unchanged() && unchanged(), "A returning draw invalidates a hold");
    style.gain = 1;
    check(!unchanged() && unchanged(), "Emission invalidates a hold");
    style.casts = false;
    check(!unchanged() && unchanged(), "Shadow changes invalidate a hold");
    style.page = false;
    check(!unchanged() && unchanged(), "Shadow map changes invalidate a hold");
    check(renderer.output().instances[1].emissive == glm::vec4(1, 0, 0, 1), "A draw reflects unless its style says no");
    style.reflects = false;
    check(!unchanged() && unchanged(), "Reflections of a draw invalidate a hold");
    check(renderer.output().instances[1].emissive == glm::vec4(1, 0, 0, -1) && renderer.output().instances[0].emissive.w == 1,
          "A draw that opts out keeps its own light and leaves the others alone");
    style.layers = 6;
    check(!unchanged() && unchanged(), "Light layers invalidate a hold");
    check(renderer.output().instances[1].emissive.w == -6, "Light layers sit beside the choice to reflect");
    style.reflects = true;
    style.layers = 0xffff;
    check(!unchanged() && renderer.output().instances[1].emissive.w == 65535, "All sixteen layers fit");
    style.layers = 0;
    check(!unchanged() && renderer.output().instances[1].emissive.w > 0 &&
              unsigned(renderer.output().instances[1].emissive.w) == 0,
          "A draw in no layer still says that it reflects");
    const auto refused = [&] {
        try {
            (void)unchanged();
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    style.layers = 1u << 16;
    check(refused(), "There are sixteen light layers");
    style.layers = 1;
    style.outline = OUTLINES + 1;
    check(refused(), "There are seven outlines");
    style.outline = OUTLINES;
    check(!refused() && unchanged(), "An outline leaves the surface as it was");
    scene.nodes[2].world = at(13, 3);
    check(!unchanged() && unchanged(), "Offscreen movement invalidates a hold");
    scene.nodes[2].visible = false;
    check(!unchanged() && unchanged(), "Node changes invalidate a hold");
    renderer.reset();
    check(!unchanged(), "A restarted camera cannot keep a stationary history");
}

// A policy names other triangles for one draw. The scene stays as it is.
void checkRanges() {
    struct Frame : FramePacket<1> {
        bool unchangedSurfaces = false;
    };
    struct Style : ScenePolicy {
        std::uint32_t first = 0, count = 0;
        void configure(unsigned id, const Material&, DrawStyle& style) const {
            if (id == 1) {
                style.firstIndex = first;
                style.indexCount = count;
            }
        }
    } style;
    auto scene = studio();
    const auto before = scene.draws;
    for (const auto i : {0u, 1u, 2u})
        scene.indices.push_back(scene.indices[i]);
    const auto simpler = std::uint32_t(scene.indices.size() - 3);
    Renderer<1, Frame> renderer(scene);
    auto input = view();
    const auto unchanged = [&] {
        renderer.output().unchangedSurfaces = true;
        return renderer.prepare(input, {}, style).unchangedSurfaces;
    };
    check(!unchanged() && unchanged() && renderer.output().ranges.empty(), "Without a choice there are no ranges");
    style.count = 3;
    check(!unchanged() && unchanged() && renderer.output().ranges[1].indexCount == 3,
          "A choice that starts at the first index invalidates a hold");
    style.first = simpler;
    check(!unchanged() && unchanged(), "Another choice invalidates a hold");
    const auto& packet = renderer.output();
    check(packet.ranges.size() == before.size() && packet.ranges[1].firstIndex == simpler &&
              packet.ranges[0].firstIndex == before[0].firstIndex && packet.ranges[0].indexCount == before[0].indexCount &&
              packet.ranges[1].material == before[1].material,
          "The other draws keep their triangles");
    for (std::size_t i = 0; i < before.size(); ++i)
        check(scene.draws[i].firstIndex == before[i].firstIndex && scene.draws[i].indexCount == before[i].indexCount,
              "The scene was changed");
    input.gpuDriven = true;
    check(!unchanged() && renderer.output().ranges.empty(), "Commands made on the GPU draw every triangle");
    input.gpuDriven = false;
    for (const auto& [first, count] : {std::pair{simpler, 2u}, std::pair{simpler, 6u}, std::pair{UINT32_MAX, 3u}}) {
        style.first = first;
        style.count = count;
        rejects([&] { (void)renderer.prepare(input, {}, style); }, "Triangles outside the scene accepted");
    }
    style.count = 0;
    check(!unchanged() && renderer.output().ranges.empty(), "A refused choice leaves the renderer usable");
}

void checkAssembly() {
    auto host = studio();
    host.nodes[0].visible = false;
    host.nodes[0].local = at(1, 1); // Intentionally leave both world caches stale.
    host.textures.push_back({"paper", 1, 1, 1, Format::srgb8, {255, 255, 255, 255}});
    host.materials[0].albedo = 0;
    host.vertices.reserve(20);
    const auto* storage = host.vertices.data();

    auto cards = studio();
    cards.nodes[0].local = at(-1, 0);
    cards.nodes[3].visible = false;
    cards.textures = {{"pigment", 1, 1, 1, Format::srgb8, {0, 0, 255, 255}},
                      {"relief", 1, 1, 1, Format::rgba8, {128, 128, 255, 255}}};
    cards.materials[0].albedo = 0;
    cards.materials[0].normal = 1;
    cards.materials[1].orm = 1;
    cards.materials[0].lobes.sheenColour = {1, 1, 1};
    cards.materials[0].lobes.sheenColourMap = 0;
    cards.materials[0].lobes.anisotropyMap = 1;
    const auto* pixels = cards.textures[0].bytes.data();
    const auto part = appendStatic(host, std::move(cards), 0);
    check(part.firstNode == 4 && part.nodeCount == 4 && part.firstDraw == 3 && part.drawCount == 3 &&
              part.firstVertex == 3 && part.vertexCount == 3 && part.firstIndex == 3 &&
              part.indexCount == 3 && part.firstMaterial == 2 && part.materialCount == 2 &&
              part.firstTexture == 1 && part.textureCount == 2,
          "Assembly returns all six scene ranges");
    check(cards.nodes.empty() && cards.textures.empty() && storage == host.vertices.data() &&
              host.textures[1].bytes.data() == pixels && host.materials[0].albedo == 0 &&
              host.materials[2].albedo == 1 && host.materials[2].normal == 2 && host.materials[2].orm == -1 &&
              host.materials[3].orm == 2,
          "Move image payloads, rebase texture slots, retain missing maps and reserved storage");
    check(host.materials[2].lobes.sheenColourMap == 1 && host.materials[2].lobes.anisotropyMap == 2 &&
              host.materials[2].lobes.transmissionMap == -1 && host.materials[3].lobes.sheenColourMap == -1,
          "Rebase MaterialLobes maps with the other texture slots");
    check(host.nodes[4].parent == 0 && host.nodes[5].parent == 4 && host.nodes[6].parent == 0 &&
              host.nodes[7].parent == 0 && host.nodes[1].world == at(1, 4) &&
              host.nodes[5].world == at(0, 4) && host.nodes[5].local == at(0, 3) &&
              host.nodes[7].world == at(1, 3),
          "Mount each root and compose the entire graph from locals");
    check(host.draws[0].node == 1 && host.draws[3].node == 5 && host.draws[5].material == 3 &&
              host.draws[4].firstIndex == 3 && host.draws[5].firstIndex == 3 &&
              host.indices == std::vector<std::uint32_t>{0, 1, 2, 3, 4, 5},
          "Stable host IDs, global vertex references and shared index ranges");

    check(host.thin.empty(), "Ordinary assemblies must not allocate a width stream");
    auto strip = studio();
    strip.thin.resize(strip.vertices.size());
    for (auto& width : strip.thin)
        width.across = glm::vec4(0, 1, 0, .05f);
    Scene group;
    appendStatic(group, std::move(strip));
    check(group.thin.size() == 3 && group.thin.front().across.w == .05f && strip.thin.empty(),
          "Preserve an imported stream when mounting its first mesh");
    appendStatic(group, studio());
    auto ordinary = studio();
    appendStatic(ordinary, std::move(group));
    check(ordinary.thin.size() == ordinary.vertices.size() && ordinary.thin[2].across == glm::vec4(0) &&
              ordinary.thin[3].across.w == .05f && ordinary.thin[5].across.w == .05f &&
              ordinary.thin[6].across == glm::vec4(0),
          "Zero-fill missing widths on both sides of a static assembly");

    const auto more = appendStatic(host, studio());
    check(more.firstNode == 8 && host.nodes[8].parent == -1 && host.nodes[9].parent == 8 &&
              more.firstDraw == 6 && host.draws[6].firstIndex == 6 && host.indices.back() == 8,
          "Repeat attachment without parenting");
    Renderer<> renderer(host);
    check(renderer.prepare(view()).opaque == std::vector<unsigned>{6},
          "Hidden parent suppresses mounted parts");
    host.nodes[0].visible = true;
    const auto& frame = renderer.prepare(view());
    check(std::find(frame.opaque.begin(), frame.opaque.end(), 3u) != frame.opaque.end() &&
              std::find(frame.transparent.begin(), frame.transparent.end(), 5u) == frame.transparent.end(),
          "Inherited visibility does not overwrite local hide flags");
}

void checkAssemblyErrors() {
    auto scene = studio();
    rejects([&] { appendStatic(scene, std::move(scene)); }, "Self attachment accepted");
    rejects([&] { appendStatic(scene, studio(), -2); }, "Invalid parent sentinel");
    rejects([&] { appendStatic(scene, studio(), 4); }, "Parent must already exist");
    auto reject = [](auto damage) {
        for (const bool damageHost : {false, true}) {
            auto host = studio();
            auto part = studio();
            damage(damageHost ? host : part);
            rejects([&] { appendStatic(host, std::move(part), 0); }, "Invalid static assembly accepted");
            check(host.nodes.size() == 4 && host.nodes.front().name == "press" && part.nodes.size() == 4 &&
                      part.nodes.front().name == "press" && host.indices.size() == 3 &&
                      part.indices.size() == 3,
                  "Rejected assembly consumed an input");
        }
    };
    reject([](Scene& s) { s.nodes[1].parent = 1; });
    reject([](Scene& s) { s.nodes[1].parent = -2; });
    reject([](Scene& s) { s.nodes[3].local = glm::mat4(0.f); });
    reject([](Scene& s) { s.nodes[3].local[3].x = std::numeric_limits<float>::infinity(); });
    reject([](Scene& s) { s.thin.resize(1); });
    reject([](Scene& s) { s.indices.back() = 3; });
    reject([](Scene& s) { s.draws.back().node = 4; });
    reject([](Scene& s) { s.draws.back().material = 2; });
    reject([](Scene& s) { s.draws.back().firstIndex = UINT32_MAX; });
    reject([](Scene& s) { s.draws.back().indexCount = UINT32_MAX; });
    reject([](Scene& s) { s.draws.back().indexCount = 2; });
    reject([](Scene& s) { s.draws.back().indexCount = 0; });
    reject([](Scene& s) { s.draws.back().minimum.x = 2.f; });
    reject([](Scene& s) { s.materials[0].normal = 0; });
    reject([](Scene& s) { s.materials[0].orm = 7; });
    reject([](Scene& s) { s.materials[0].albedo = 1; });
    reject([](Scene& s) { s.deform.firstDraw = 0; });
    reject([](Scene& s) { s.deform.firstVertex = 0; });
    reject([](Scene& s) { s.deform.revision = 1; });
}

void checkHistory() {
    auto scene = studio();
    Renderer<> a(scene), b(scene);
    auto input = view();
    const auto& first = a.prepare(input);
    const auto initial = first.view;
    const auto* instances = first.instances.data();
    check(initial.reset && initial.sample == 1 && initial.previousVP == initial.viewProjection &&
              initial.jitter.z == 0 && initial.jitter.w == 0,
          "Start with a clean history");
    const glm::vec4 point(.1f, 0, -3, 1);
    check(initial.screen == glm::vec4(800, 600, 1.f / 800, 1.f / 600) &&
              glm::distance(initial.inverseVP * (initial.viewProjection * point), point) < 1e-4f,
          "Device dimensions and inverse view projection");
    check(first.shadows.empty() && first.opaque == std::vector<unsigned>{0} &&
              first.transparent == std::vector<unsigned>{2},
          "Zero lights and camera culling");
    input.time = 2;
    input.camera.eye.x = .02f;
    const auto& second = a.prepare(input);
    const auto& next = second.view;
    check(!next.reset && next.sample == 2 && next.previousVP == initial.viewProjection &&
              next.previousTime == 1 && next.eyeTime.w == 2 && second.instances.data() == instances,
          "Reuse frame storage and retain the last camera");
    check(next.jitter.z == next.jitter.x - initial.jitter.x &&
              next.jitter.w == next.jitter.y - initial.jitter.y && next.jitter.z != 0,
          "UV jitter delta");
    check(b.prepare(input).view.reset, "Each view starts independently");
    auto stratified = input;
    stratified.sobol = true;
    check(a.prepare(stratified).view.reset, "Changing temporal sequence resets the view");
    for (unsigned n = 1; n <= 256; n *= 2) {
        std::array<bool, 256> occupied{};
        for (unsigned i = 0; i < n; ++i) {
            const auto offset = sobolJitter(i);
            const auto cell = static_cast<unsigned>((offset.x + .5f) * n);
            check(cell < n && !occupied[cell] && sobolJitter(i + 256) == offset,
                  "Sobol prefix covers every stratum once");
            occupied[cell] = true;
        }
    }
    auto adaptive = stratified;
    adaptive.movingPeriod = 2;
    const auto start = a.prepare(adaptive).view;
    check(start.reset && start.jitter == initial.jitter, "The motion cycle starts on the ordinary camera sample");
    adaptive.camera.eye.x += .01f;
    const auto pan = a.prepare(adaptive).view;
    const auto stopped = a.prepare(adaptive).view;
    const auto jitter = [&](glm::vec2 p) { return p / glm::vec2(-float(input.width), float(input.height)); };
    check(!pan.reset && !stopped.reset && pan.sample == 2 && stopped.sample == 3 &&
              glm::distance(glm::vec2(pan.jitter), jitter(haltonJitter(2))) < 1.e-6f &&
              glm::distance(glm::vec2(stopped.jitter), jitter(sobolJitter(2))) < 1.e-6f &&
              glm::vec2(stopped.jitter.z, stopped.jitter.w) == glm::vec2(stopped.jitter) - glm::vec2(pan.jitter),
          "Pan and stop use the selected phases with the actual previous projection");
    adaptive.cut = true;
    const auto cut = a.prepare(adaptive).view;
    adaptive.cut = false;
    adaptive.camera.eye.x += .01f;
    const auto recovery = a.prepare(adaptive).view;
    adaptive.camera.eye.x += .01f;
    const auto resume = a.prepare(adaptive).view;
    check(cut.reset && cut.recovering && cut.jitter == start.jitter && !recovery.reset && recovery.recovering &&
              glm::distance(glm::vec2(recovery.jitter), jitter(sobolJitter(1))) < 1.e-6f &&
              !resume.reset && !resume.recovering && glm::vec2(resume.jitter) == glm::vec2(start.jitter),
          "A cut rebuilds coverage for one cycle and resumes without another reset");
    adaptive.cut = true;
    adaptive.jitter = false;
    check(!a.prepare(adaptive).view.recovering, "Disabling jitter disables phase recovery");
    auto quarter = input;
    quarter.jitterScale = .25f;
    const auto changed = a.prepare(quarter).view;
    check(changed.reset && changed.sample == 1 && changed.jitter == initial.jitter * .25f,
          "Changing temporal jitter starts a new sequence at the requested amplitude");
    for (float scale : {0.f, -1.f, 1.01f, std::numeric_limits<float>::quiet_NaN()}) {
        auto bad = quarter;
        bad.jitterScale = scale;
        rejects([&] { (void)a.prepare(bad); }, "Invalid temporal jitter scale");
    }
    check(a.prepare(quarter).view.sample == 2, "Invalid jitter leaves the previous view intact");
    a.reset();
    check(a.prepare(input).view.sample == 1 && b.prepare(input).view.sample == 2, "Local camera cut");
    input.width *= 2;
    input.height *= 2;
    check(a.prepare(input).view.reset, "Resize invalidates history even at constant aspect");
    input.cut = true;
    check(a.prepare(input).view.reset, "Explicit host discontinuity");
    input.cut = false;
    input.sampling = Sampling::progressive;
    for (unsigned i = 1; i <= 33; ++i)
        check(a.prepare(input).view.sample == i, "Frozen accumulation continues beyond the temporal cycle");
    input.time += .01f;
    check(a.prepare(input).view.sample == 1, "Time change invalidates progressive accumulation");
    input.sampling = Sampling::single;
    check(a.prepare(input).view.jitter == glm::vec4(0), "Unjittered single sample");
}

struct Printing : ScenePolicy {
    glm::mat4 sheet = at(.1f, 3);
    bool includeBackground = true;
    float time = 0;
    void begin(const FrameView& frame, const Frustum&) { time = frame.eyeTime.w; }
    const glm::mat4& world(const Scene& scene, unsigned id) const {
        return id == 0 ? sheet : scene.nodes[scene.draws[id].node].world;
    }
    void configure(unsigned id, const Material&, DrawStyle& style) const {
        style.castsShadow = id != 2;
        style.castsShadowMap = includeBackground || id != 1;
        if (id == 0) {
            style.detail.x = time;
            style.base.a = .75f;
            style.emissive = {.1f, .2f, .3f};
        }
    }
};

// A scene may grow under its renderer. Earlier draws keep their motion, and a draw that
// is new or shows another mesh starts without any.
void checkGrowth() {
    auto scene = studio();
    Renderer<> renderer(scene);
    auto input = view();
    (void)renderer.prepare(input);
    scene.nodes[1].local = at(.25f, 3);
    scene.nodes[3].local = at(.25f, 2);
    scene.nodes.push_back({"proof", -1, at(-.25f, 4)});
    scene.updateWorld();
    scene.materials.emplace_back();
    scene.draws.push_back({4, 2, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    renderer.grow();
    renderer.restart(2);
    const auto& packet = renderer.prepare(input);
    check(packet.instances.size() == 4 && packet.wireframe.size() == 3 && !packet.view.reset,
          "Grow the frame storage and keep the camera history");
    check(packet.instances[0].world == at(.25f, 3) && packet.instances[0].previous == at(0, 3),
          "An earlier draw keeps its motion across growth");
    check(packet.instances[2].world == at(.25f, 2) && packet.instances[2].previous == at(.25f, 2),
          "A restarted draw has no motion");
    check(packet.instances[3].world == at(-.25f, 4) && packet.instances[3].previous == at(-.25f, 4) &&
              packet.opaque == std::vector<unsigned>{0, 3},
          "An appended draw is drawn and has no motion");
    scene.nodes[4].local = at(0, 4);
    scene.updateWorld();
    check(renderer.prepare(input).instances[3].previous == at(-.25f, 4), "An appended draw moves from the next frame");

    try {
        renderer.restart(4);
        check(false, "Restarted a draw the renderer does not hold");
    } catch (const std::out_of_range&) {
    }
    scene.draws.push_back({9, 0, 0, 3, {}, {}});
    rejects([&] { renderer.grow(); }, "Accepted a draw on a missing node");
    scene.draws.back().node = 4;
    scene.draws.back().indexCount = 6;
    rejects([&] { renderer.grow(); }, "Accepted a draw past the indices");
    scene.draws.pop_back();
    scene.nodes.push_back({"late", 7});
    rejects([&] { renderer.grow(); }, "Accepted a node before its parent");
    scene.nodes.pop_back();
    scene.draws.pop_back();
    rejects([&] { renderer.grow(); }, "Accepted a scene that shrank");
    scene.draws.push_back({4, 2, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    Renderer<> trailing(scene, 2);
    scene.draws.push_back({4, 2, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    rejects([&] { trailing.grow(); }, "Accepted growth under trailing host instances");

    // A device asks every renderer first, so a refusal comes before anything changed.
    scene.draws.pop_back();
    Renderer<> held(scene);
    scene.nodes.push_back({"spare", -1});
    scene.updateWorld();
    held.checkGrowth();
    held.grow();
    scene.nodes.pop_back();
    rejects([&] { held.checkGrowth(); }, "Accepted a scene that lost a node");
    scene.nodes.push_back({"spare", -1});
    scene.updateWorld();
    // A view that is not prepared for a long time still takes restarts.
    for (int i = 0; i < 100000; ++i)
        held.restart(unsigned(i) % unsigned(scene.draws.size()));
    check(held.prepare(input).instances.size() == scene.draws.size(), "A view prepared late lost its draws");
}

void checkPasses() {
    auto scene = studio();
    Renderer<2> renderer(scene, 1);
    renderer.output().instances.back().detail = glm::vec4(7);
    auto input = view();
    auto light = input.camera;
    light.eye.x = 12;
    std::array<ShadowView, 2> lights{{{light.projection() * light.view(), true},
                                      {input.camera.projection() * input.camera.view(), false}}};
    Printing policy;
    const auto& first = renderer.prepare(input, lights, policy);
    check(first.instances.size() == scene.draws.size() + 1 && first.instances[0].world == policy.sheet &&
              first.instances[0].previous == policy.sheet && first.instances[0].detail.x == 1 &&
              first.instances[0].base.a == .75f && first.instances[0].emissive.y == .2f,
          "Host draw state and extra instance");
    check(first.shadows[0] == std::vector<unsigned>{1} && first.shadows[1].empty() &&
              first.refreshShadows[0] && !first.refreshShadows[1],
          "Offscreen caster and inactive pass");
    policy.includeBackground = false;
    const auto& bounded = renderer.prepare(input, lights, policy);
    check(bounded.shadows[0].empty() && bounded.opaque == std::vector<unsigned>{0},
          "Restrict the shadow projection without losing camera geometry");
    policy.includeBackground = true;
    scene.nodes[0].visible = false;
    policy.sheet = glm::scale(at(.2f, 3), glm::vec3(2, 1, .5f));
    lights[1] = {input.camera.projection() * input.camera.view(), true};
    const auto& hidden = renderer.prepare(input, lights, policy);
    check(hidden.opaque.empty() && hidden.refreshShadows[1] && hidden.shadows[1].empty(),
          "Hidden parent removes child and allows clearing an empty shadow layer");
    check(glm::mat3(hidden.instances[0].inverseTranspose) == glm::mat3(glm::transpose(glm::inverse(policy.sheet))),
          "Update the normal matrix for a hidden nonuniform scale");
    const auto hiddenWorld = policy.sheet;
    scene.nodes[0].visible = true;
    policy.sheet = at(.3f, 3);
    input.gpuDriven = true;
    const auto& indirect = renderer.prepare(input, lights, policy);
    check(indirect.instances[0].previous == hiddenWorld && indirect.gpuDriven &&
              indirect.opaque == std::vector<unsigned>{0, 1},
          "Hidden motion history and indirect eligibility");
    std::vector<unsigned> bound, issued;
    encodeIndexed(
        scene.draws, indirect.opaque, [&](unsigned, unsigned material) { bound.push_back(material); },
        [&](unsigned id, unsigned start, unsigned count) {
            check(start == 0 && count == 3, "Incorrect mesh range");
            issued.push_back(id);
        });
    check(bound == std::vector<unsigned>{0} && issued == indirect.opaque,
          "Bind adjacent shared materials once and retain instance IDs");
    scene.materials[0].roughness = .42f;
    scene.materials[0].wireframe = true;
    const auto& wire = renderer.prepare(input, lights, policy);
    check(!wire.gpuDriven && wire.wireframe[0] && wire.opaque == std::vector<unsigned>{0} &&
              wire.instances[0].surface.x == .42f,
          "Live material changes and wireframe fallback");
    check(glm::mat3(wire.instances[0].inverseTranspose) == glm::mat3(glm::transpose(glm::inverse(policy.sheet))) &&
              wire.instances[0].world == wire.instances[0].previous,
          "Retain the new normal matrix on an unchanged frame");
    check(wire.instances.back().detail == glm::vec4(7), "Host-owned trailing instance was overwritten");
}

void checkBillboards() {
    const glm::vec3 a{.22f, 1.1f, 0}, b{1.4f, -.3f, 1}, eye{0, 0, 5};
    const auto plane = Billboard::axial(b - a, eye - a);
    check(plane && glm::dot(plane->normal, eye - a) > 0, "Ribbon faces away");
    const auto m = plane->transform((a + b) * .5f, {.002f, glm::length(b - a) * .5f});
    check(glm::distance(glm::vec3(m * glm::vec4(0, -1, 0, 1)), a) < 1e-6f &&
              glm::distance(glm::vec3(m * glm::vec4(0, 1, 0, 1)), b) < 1e-6f,
          "Ribbon endpoints moved");
    const auto sprite = Billboard::facing({0, 2, 0});
    check(glm::dot(glm::cross(sprite.right, sprite.up), sprite.normal) > .9999f, "Polar sprite");
    check(!Billboard::axial({0, 0, 1}, {0, 0, 1}) && !Billboard::axial({}, eye), "Edge-on ribbon");
    rejects([] { (void)Billboard::facing({}); }, "Zero view accepted");
    const auto full = Billboard::footprint({3, 5}, 2);
    check(full.extent == glm::vec2(3, 5) && full.coverage == 1, "Resolved print changed");
    const auto line = Billboard::footprint({.25f, 3}, 1);
    check(line.extent == glm::vec2(1, 3) && line.coverage == .25f, "Thin streak coverage");
    const auto mote = Billboard::footprint({.125f, .25f}, 2);
    check(mote.extent == glm::vec2(2) && mote.coverage == 1.f / 128, "Subpixel area changed");
    rejects([] { (void)Billboard::footprint({0, 1}, 0); }, "Zero area accepted");
    rejects([] { (void)Billboard::footprint({1, 1}, -1); }, "Negative filter accepted");
    rejects(
        [] {
            (void)Billboard::footprint({1, 1}, std::numeric_limits<float>::infinity());
        },
        "Nonfinite filter accepted");
}

void checkBend() {
    Bend field{.pivotScale = {.1f, .2f, .3f, .7f},
               .reach = {2, -3, .4f, .12f},
               .top = {.08f, -.04f, .03f, 0},
               .bottom = {-.04f, .06f, 0, .02f},
               .collar = .018f};
    const glm::vec3 p(.04f, .21f, .31f);
    const auto fixed = field.carrier() * glm::vec4(field.point(p), 1);
    check(glm::length(glm::vec3(fixed) - p) < 1.e-6f, "Pinned collar");
    for (float y : {-.32f, .27f}) {
        Vertex a{};
        a.normal = {1, 0, 0};
        a.tangent = {0, 1, 0, -1};
        a.position = p + glm::vec3(0, y, 0);
        Vertex b = a;
        b.color.w = Bend::pack({1, 1, 1});
        field.apply({&a, 1}, {&b, 1});
        const glm::vec3 h(0, .0001f, 0);
        const auto tangent = glm::normalize(field.point(a.position + h) - field.point(a.position - h));
        check(glm::length(tangent - glm::vec3(b.tangent)) < .0002f && b.tangent.w == -1 &&
                  std::abs(glm::dot(b.normal, tangent)) < .0002f,
              "Analytic frame matches curve");
        check(glm::vec3(b.color) == a.position && b.color.w == 16777215.f, "Previous position and RGB8");
        const auto last = b.position;
        Bend{}.apply({&a, 1}, {&b, 1});
        check(b.position == a.position && glm::vec3(b.color) == last, "Return to bind frame");
    }
    field.reach.z = 1.1f;
    rejects([&] { field.validate(); }, "Invalid compliance");
}

void checkBaked() {
    // The format keeps a bounce within half a step of its largest channel, or 2^-25.
    for (const auto bounce : {glm::vec3(0), glm::vec3(.4f, .2f, .1f), glm::vec3(1), glm::vec3(.9999f, .5f, 0),
                              glm::vec3(1e-6f, 0, 3e-6f), glm::vec3(1234, 3, 60000), glm::vec3(maxBakedBounce)}) {
        const auto back = bakedBounce(bakeLight(bounce));
        const float step = std::max(std::max({bounce.x, bounce.y, bounce.z}) / 510, std::ldexp(1.f, -25));
        check(glm::all(glm::lessThanEqual(glm::abs(back - bounce), glm::vec3(step))), "Bounce round trip");
    }
    check(bakeLight({0, 0, 0}) == BakedLight{} && bakedBounce({}) == glm::vec3(0), "Neutral value");
    const auto value = bakeLight({.4f, .2f, .1f}, .5f, {0, 1, .5f, .25f});
    check(value.sky == .5f && value.lamps == std::array<std::uint8_t, 4>{0, 255, 128, 64}, "Shares");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)bakeLight({-1, 0, 0}); }, "Negative bounce");
    rejects([&] { (void)bakeLight({0, nan, 0}); }, "Bounce NaN");
    rejects([&] { (void)bakeLight({0, 0, 70000}); }, "Bounce above the format");
    rejects([&] { (void)bakeLight({0, 0, 0}, 1.1f); }, "Sky above one");
    rejects([&] { (void)bakeLight({0, 0, 0}, nan); }, "Sky NaN");
    rejects([&] { (void)bakeLight({0, 0, 0}, 1, {0, 0, 2, 0}); }, "Lamp share above one");

    // Six readings give the mean and the side the light comes from.
    std::array<glm::vec3, 6> around;
    std::array<float, 6> above{.5f, .3f, .8f, 0, .4f, .4f};
    around.fill(glm::vec3(.2f));
    around[0] = glm::vec3(.4f), around[1] = glm::vec3(0);
    const auto sides = bakeSides(around, above, {1, 0, 1, 0});
    check(glm::all(glm::lessThan(glm::abs(bakedBounce(sides.light) - .2f), glm::vec3(.001f))) && std::abs(sides.light.sky - .4f) < 1e-6f &&
              sides.light.lamps == std::array<std::uint8_t, 4>{255, 0, 255, 0},
          "Mean of six sides");
    check(glm::length(sides.lean.bounce - glm::vec3(1, 0, 0)) < 1e-5f && glm::length(sides.lean.sky - glm::vec3(.25f, 1, 0)) < 1e-5f,
          "Lean of six sides");
    above.fill(0);
    above[2] = 1;
    check(bakeSides(around, above).lean.sky == glm::vec3(0, maxBakedLean, 0), "Lean limit");
    around.fill(glm::vec3(0));
    above.fill(0);
    check(bakeSides(around, above).lean == BakedLean{} && bakeSides(around, above).light.sky == 0, "Darkness has no side");
    above[3] = 1.5f;
    rejects([&] { (void)bakeSides(around, above); }, "Side above one");

    // A draw carries its value in the bits of three ordinary floats, read back as baked.slang does.
    const auto bits = [](float f) {
        const auto v = std::bit_cast<std::uint32_t>(f);
        check(std::isnormal(f), "A word that every shader keeps");
        return (v & 0x7fffffu) | (((v >> 23) & 255u) - 1u) << 23 | (v >> 31) << 30;
    };
    for (const std::uint32_t word : {0u, 1u, 0x7fffffu, 0x800000u, 0x3fffffffu, 0x40000000u, 0x7fffffffu, 0x2aaaaaaau})
        check(bits(detail::bakedWord(word)) == word, "31 bits in a float");
    const auto unpacked = [&](const BakedLight& light, const BakedLean& lean) {
        const auto w = detail::packBaked(light, lean);
        const auto x = bits(w.x), y = bits(w.y), z = bits(w.z);
        const auto side = [](std::uint32_t v) {
            return glm::vec3(float(v & 63u) - 31, float(v >> 6 & 63u) - 31, float(v >> 12 & 63u) - 31) * (maxBakedLean / 31);
        };
        struct {
            glm::vec3 bounce;
            float sky;
            glm::vec4 lamps;
            glm::vec3 toBounce, toSky;
        } out{glm::vec3(x & 127u, x >> 7 & 127u, x >> 14 & 127u) * std::ldexp(1.f, int(x >> 21 & 31u) - 22), float(y & 127u) / 127,
              glm::vec4(y >> 7 & 63u, y >> 13 & 63u, y >> 19 & 63u, y >> 25 & 63u) / 63.f, side(z >> 18 | x >> 26 << 13), side(z & 0x3ffffu)};
        return out;
    };
    const auto plain = unpacked({}, {});
    check(plain.bounce == glm::vec3(0) && plain.sky == 1 && plain.lamps == glm::vec4(1) && plain.toBounce == glm::vec3(0) &&
              plain.toSky == glm::vec3(0),
          "A neutral draw changes nothing");
    for (const auto bounce : {glm::vec3(.4f, .2f, .1f), glm::vec3(1), glm::vec3(.999f, .5f, 0), glm::vec3(.4985f, .1f, 0), glm::vec3(1234, 3, 60000),
                              glm::vec3(maxBakedBounce)}) {
        const BakedLean lean{{-1.5f, .3f, 0}, {.02f, 1.5f, -.7f}};
        const auto back = unpacked(bakeLight(bounce, .37f, {0, 1, .5f, .25f}), lean);
        const float largest = std::max({bounce.x, bounce.y, bounce.z});
        check(glm::all(glm::lessThanEqual(glm::abs(back.bounce - bounce), glm::vec3(largest * .0095f))), "Bounce of a draw");
        check(std::abs(back.sky - .37f) < .004f && glm::all(glm::lessThan(glm::abs(back.lamps - glm::vec4(0, 1, .5f, .25f)), glm::vec4(.0085f))) &&
                  back.lamps.x == 0 && back.lamps.y == 1,
              "Shares of a draw");
        check(glm::all(glm::lessThan(glm::abs(back.toBounce - lean.bounce), glm::vec3(.0245f))) &&
                  glm::all(glm::lessThan(glm::abs(back.toSky - lean.sky), glm::vec3(.0245f))),
              "Lean of a draw");
    }
    check(unpacked({}, {{9, -9, nan}, {}}).toBounce == glm::vec3(maxBakedLean, -maxBakedLean, 0), "Lean clamped");
    const auto words = detail::packBaked(value);
    struct Policy : ScenePolicy {
        BakedLight baked;
        void configure(unsigned id, const Material&, DrawStyle& style) const {
            if (id == 0)
                style.baked = baked;
        }
    } policy;
    policy.baked = value;
    auto scene = studio();
    Renderer<> renderer(scene);
    const auto read = [&](unsigned draw) {
        const auto& m = renderer.output().instances[draw].inverseTranspose;
        return glm::vec4(m[0][3], m[1][3], m[2][3], m[3][3]);
    };
    (void)renderer.prepare(view(), {}, policy);
    check(read(0) == glm::vec4(words, 1) && read(1) == glm::vec4(detail::packBaked({}), 1), "One value per draw");
    policy.baked = {};
    (void)renderer.prepare(view(), {}, policy);
    check(read(0) == read(1), "A changed value reaches the next frame");

    // Joined scenes keep every value beside its vertex.
    auto host = studio();
    appendStatic(host, studio());
    check(host.baked.empty(), "Ordinary assemblies carry no baked light");
    auto part = studio();
    part.baked = {value}; // Shorter than its vertices.
    appendStatic(host, std::move(part));
    check(host.baked.size() == 7 && host.baked[5] == BakedLight{} && host.baked[6] == value, "Fill the host");
    appendStatic(host, studio());
    auto last = studio();
    last.baked.assign(3, value);
    appendStatic(host, std::move(last));
    check(host.baked.size() == 15 && host.baked[7] == BakedLight{} && host.baked[11] == BakedLight{} &&
              host.baked[12] == value,
          "Fill between attachments");
    const auto range = detail::bakedRange(host, 14, 3);
    check(range.size() == 3 && range[0] == value && range[1] == BakedLight{} &&
              detail::bakedRange(host, 90, 1)[0] == BakedLight{},
          "Neutral past the end");
    auto bad = studio();
    bad.baked.resize(4);
    rejects([&] { appendStatic(host, std::move(bad)); }, "More values than vertices");
}

void checkInputs() {
    auto scene = studio();
    scene.nodes[0].parent = 1;
    rejects([&] { Renderer<> bad(scene); }, "Forward parent accepted");
    scene.nodes[0].parent = -1;
    scene.draws[0].indexCount = 6;
    rejects([&] { Renderer<> bad(scene); }, "Invalid index range accepted");
    scene.draws[0].indexCount = 3;
    Renderer<> renderer(scene);
    auto input = view();
    input.camera.fovY = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)renderer.prepare(input); }, "Nonfinite lens accepted");
    check(renderer.prepare(view()).view.sample == 1, "Rejected view consumed a sample");
    scene.draws.pop_back();
    rejects([&] { (void)renderer.prepare(view()); }, "Topology changes require rebuilding the renderer");
}
} // namespace

int main() try {
    checkStaticDraws();
    checkRanges();
    checkAssembly();
    checkAssemblyErrors();
    checkHistory();
    checkGrowth();
    checkPasses();
    checkBillboards();
    checkBend();
    checkBaked();
    checkInputs();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
