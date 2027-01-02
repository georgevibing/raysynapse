#include "append.hpp"
#include "bend.hpp"
#include "billboard.hpp"
#include "encode.hpp"
#include "renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace raysynapse::render;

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
    auto& material = scene.materials[scene.draws[1].material];
    for (const auto wetting : {Wetting::sealed, Wetting::porous, Wetting::foliage, Wetting::automatic}) {
        material.wetting = wetting;
        check(!unchanged() && unchanged(), "How a material takes water invalidates a hold");
        check(detail::packedWetting(renderer.output().instances[1].emissive.w) == wetting, "The instance says how its material takes water");
    }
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
    // Only the scheduled return from an unchanged output may retain the two native samples.
    struct Recovery : FramePacket<0> {
        glm::uvec2 resumeOutput{};
    };
    const auto transition = [&](glm::uvec2 resume, bool cut, bool lens) {
        Renderer<0, Recovery> sampling(scene);
        auto camera = view();
        sampling.prepare(camera);
        sampling.prepare(camera);
        sampling.output().resumeOutput = resume;
        camera.width = 536;
        camera.height = 402;
        camera.cut = cut;
        if (lens)
            camera.camera.nearClip *= 2;
        return sampling.prepare(camera).view;
    };
    const auto recovered = transition({800, 600}, false, false);
    check(!recovered.reset && recovered.sample == 3 && recovered.screen.x == 536 && recovered.screen.y == 402,
          "The first reduced draw lost the output history");
    check(transition({}, false, false).reset && transition({801, 600}, false, false).reset &&
              transition({800, 600}, true, false).reset && transition({800, 600}, false, true).reset,
          "Continuing an output masked a real resize, cut or lens change");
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

void checkSharedMaterials() {
    auto scene = studio();
    scene.nodes.push_back({"cardA", -1, at(.5f, 3)});
    scene.nodes.push_back({"cardB", -1, at(-.5f, 3)});
    scene.updateWorld();
    scene.materials.resize(3);
    // Shared anisotropic + scattering material.
    auto& wax = scene.materials[0];
    wax.roughness = .3f;
    wax.normal = 0;
    wax.normalScale = .8f;
    wax.cutoff = .5f;
    wax.coat = .4f;
    wax.lobes.anisotropy = .6f;
    wax.lobes.anisotropyRotation = .7f;
    wax.lobes.scatter = .5f;
    wax.lobes.scatterDistance = {.01f, .005f, .002f};
    // Shared hair material; hair clears coat in detail.z.
    auto& hair = scene.materials[1];
    hair.blend = false;
    hair.coat = .9f;
    hair.lobes.hair = .004f;
    hair.lobes.hairRotation = .5f;
    // Unused scattering material must never enter packet.scatter.
    auto& unused = scene.materials[2];
    unused.lobes.scatter = .8f;
    unused.lobes.scatterDistance = {.05f, .04f, .03f};
    scene.draws.clear();
    scene.draws.push_back({1, 0, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    scene.draws.push_back({2, 0, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    scene.draws.push_back({3, 0, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    scene.draws.push_back({4, 1, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    scene.draws.push_back({5, 1, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});

    struct Policy : ScenePolicy {
        bool overrideDraw1 = true;
        bool failDraw1 = false;
        BakedLight draw0Baked{};
        void configure(unsigned id, const Material&, DrawStyle& style) const {
            if (id == 0)
                style.baked = draw0Baked;
            if (id == 1 && overrideDraw1) {
                style.detail.x = 2.5f;
                style.cutoffScale = .5f;
            }
            if (id == 1 && failDraw1)
                style.layers = 1u << 16;
        }
    } policy;

    const auto packedMatches = [](const glm::mat4& invT, const lobes::Packed& expected) {
        glm::mat4 ref(1);
        lobes::store(expected, ref);
        return std::memcmp(&invT[3], &ref[3], sizeof(glm::vec4)) == 0 &&
               std::memcmp(&invT[0][3], &ref[0][3], sizeof(float)) == 0 &&
               std::memcmp(&invT[1][3], &ref[1][3], sizeof(float)) == 0 &&
               std::memcmp(&invT[2][3], &ref[2][3], sizeof(float)) == 0;
    };

    Renderer<> renderer(scene);
    auto input = view();
    const auto& first = renderer.prepare(input, {}, policy);
    const glm::vec4 waxDetail{.6f * std::cos(.7f), .6f * std::sin(.7f), .4f, 0.f};
    const glm::vec4 hairDetail{.75f * std::cos(.5f), -.75f * std::sin(.5f), 0.f, 0.f};
    check(first.scatter == std::vector<glm::vec3>{wax.lobes.scatterDistance},
          "Deduplicate shared scattering profiles and ignore unused materials");
    check(first.instances[0].detail == waxDetail && first.instances[2].detail == waxDetail &&
              first.instances[1].detail.x == 2.5f && first.instances[1].detail.y == waxDetail.y,
          "Per-draw detail overrides must not leak across shared materials");
    check(first.instances[0].surface == glm::vec4(.3f, 0.f, .8f, .5f) &&
              first.instances[1].surface == glm::vec4(.3f, 0.f, .8f, .25f) &&
              first.instances[2].surface == glm::vec4(.3f, 0.f, .8f, .5f),
          "Per-draw cutoff scaling preserves shared material surface factors");
    const auto waxPacked = lobes::pack(wax.lobes, 0);
    const auto hairPacked = lobes::pack(hair.lobes, 0);
    check(packedMatches(first.instances[0].inverseTranspose, waxPacked) &&
              packedMatches(first.instances[1].inverseTranspose, waxPacked) &&
              packedMatches(first.instances[2].inverseTranspose, waxPacked),
          "Shared lobed draws receive identical packed lobes");
    check(first.instances[3].detail == hairDetail && first.instances[4].detail == hairDetail &&
              packedMatches(first.instances[3].inverseTranspose, hairPacked) &&
              packedMatches(first.instances[4].inverseTranspose, hairPacked),
          "Shared hair draws clear coat and pack identical hair lobes");

    // Live material mutations between frames must always be observed.
    wax.lobes.anisotropyRotation = 1.1f;
    wax.lobes.scatterDistance = {.02f, .01f, .004f};
    wax.roughness = .2f;
    wax.unlit = true;
    const auto& edited = renderer.prepare(input, {}, policy);
    const glm::vec4 editedDetail{.6f * std::cos(1.1f), .6f * std::sin(1.1f), .4f, 1.f};
    check(edited.scatter == std::vector<glm::vec3>{wax.lobes.scatterDistance} &&
              edited.instances[0].detail == editedDetail && edited.instances[2].detail == editedDetail &&
              edited.instances[0].surface.x == .2f &&
              packedMatches(edited.instances[2].inverseTranspose, lobes::pack(wax.lobes, 0)),
          "Live edits to shared materials apply on the next frame");

    // Failed frame mid-loop must not poison per-frame material preparation on retry.
    policy.failDraw1 = true;
    rejects([&] { (void)renderer.prepare(input, {}, policy); }, "Invalid layer accepted");
    policy.failDraw1 = false;
    wax.roughness = .65f;
    check(renderer.prepare(input, {}, policy).instances[2].surface.x == .65f,
          "Renderer recovers cleanly with fresh material state after a failed prepare");

    // Transitioning a shared material off lobes restores stock normals and baked words.
    wax.lobes = {};
    wax.unlit = false;
    policy.draw0Baked = bakeLight({.25f, .1f, .05f}, .5f, {1, .5f, .25f, 0});
    const auto& stock = renderer.prepare(input, {}, policy);
    check(stock.scatter.empty(), "Clearing scattering empties scatter profiles");
    const auto readCol3 = [](const glm::mat4& m) { return glm::vec4(m[0][3], m[1][3], m[2][3], m[3][3]); };
    check(readCol3(stock.instances[0].inverseTranspose) == glm::vec4(detail::packBaked(policy.draw0Baked), 1) &&
              readCol3(stock.instances[2].inverseTranspose) == glm::vec4(detail::packBaked({}), 1) &&
              glm::mat3(stock.instances[2].inverseTranspose) ==
                  glm::mat3(glm::transpose(glm::inverse(scene.nodes[3].world))),
          "Transitioning off lobes restores neutral and custom baked words plus normal matrix");

    // Growing with a new material and toggling wireframe keeps gpuDriven and materialPrep in sync.
    scene.nodes.push_back({"velvet", -1, at(0, 4)});
    scene.updateWorld();
    Material velvet;
    velvet.lobes.sheenColour = {.5f, .2f, .1f};
    scene.materials.push_back(velvet);
    scene.draws.push_back({6, 3, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    renderer.grow();
    input.gpuDriven = true;
    const auto& grown = renderer.prepare(input, {}, policy);
    check(grown.gpuDriven && packedMatches(grown.instances[5].inverseTranspose, lobes::pack(velvet.lobes, 0)),
          "Growth extends per-frame material preparation and preserves gpuDriven");
    scene.materials[3].wireframe = true;
    const auto& wire = renderer.prepare(input, {}, policy);
    check(!wire.gpuDriven && wire.wireframe[3], "Wireframe disables gpuDriven in a single material pass");
}

void checkDrawExclusion() {
    struct Frame : FramePacket<1> {
        bool unchangedSurfaces = false;
        std::array<std::uint8_t, 3> masks{};
        std::array<std::uint8_t, 3> casters{};
        std::array<unsigned, 3> choices{};
        std::array<bool, 3> lastRestart{};
        unsigned classifyCalls = 0, excludeCalls = 0, invalidateCalls = 0;
        void resetCounts() {
            classifyCalls = excludeCalls = invalidateCalls = 0;
            lastRestart.fill(false);
        }
        void classify(unsigned id, bool enabled, const Material&, const DrawStyle& style, bool restart) {
            ++classifyCalls;
            lastRestart[id] = restart;
            masks[id] = enabled ? 1 : 0;
            casters[id] = enabled && style.castsShadow ? 1 : 0;
            choices[id] = enabled ? id + 1 : 0;
        }
        void exclude(unsigned id) {
            ++excludeCalls;
            masks[id] = 0;
            casters[id] = 0;
            choices[id] = 0;
        }
        void invalidateMotion(unsigned) { ++invalidateCalls; }
    };
    struct Selective : ScenePolicy {
        std::array<bool, 3> excluded{};
        std::array<std::uint64_t, 3> historyStamps{};
        std::array<glm::mat4, 3> worlds{at(0, 3), at(12, 3), at(0, 2)};
        bool failDraw0 = false;
        mutable unsigned excludeCalls = 0, worldCalls = 0, historyCalls = 0, configureCalls = 0;
        void resetCounts() const { excludeCalls = worldCalls = historyCalls = configureCalls = 0; }
        bool excludeDraw(unsigned id) const {
            ++excludeCalls;
            return excluded[id];
        }
        const glm::mat4& world(const Scene&, unsigned id) const {
            ++worldCalls;
            return worlds[id];
        }
        std::uint64_t history(const Scene&, unsigned id) const {
            ++historyCalls;
            return historyStamps[id];
        }
        void configure(unsigned id, const Material&, DrawStyle& style) const {
            ++configureCalls;
            if (id == 0 && failDraw0)
                style.layers = 1u << 16;
            if (id == 1)
                style.parameters = {9, 8, 7, 6};
        }
    };

    auto scene = studio();
    // Give draw 2's material scattering so excluding it also skips scatter collection.
    scene.materials[1].lobes.scatter = .5f;
    scene.materials[1].lobes.scatterDistance = {.02f, .01f, .005f};
    auto input = view();
    auto light = input.camera;
    light.eye.x = 12;
    const std::array<ShadowView, 1> shadows{{{light.projection() * light.view(), true}}};

    Renderer<1, Frame> renderer(scene);
    Selective policy;
    policy.historyStamps = {1, 7, 2};
    const auto prepare = [&](auto&& activePolicy) -> const Frame& {
        renderer.output().unchangedSurfaces = true;
        renderer.output().resetCounts();
        return renderer.prepare(input, shadows, activePolicy);
    };

    // Baseline: all draws included, offscreen caster enters shadow queue, stationary hold certifies.
    policy.resetCounts();
    const auto& first = prepare(policy);
    check(policy.excludeCalls == 3 && policy.worldCalls == 3 && policy.historyCalls == 3 &&
              policy.configureCalls == 3 && first.classifyCalls == 3 && first.excludeCalls == 0,
          "Included draws invoke all policy hooks and classification");
    check(first.opaque == std::vector<unsigned>{0} && first.transparent == std::vector<unsigned>{2} &&
              first.shadows[0] == std::vector<unsigned>{1} && !first.scatter.empty(),
          "Baseline includes camera queues, offscreen shadow caster and scatter profile");
    check(first.masks == std::array<std::uint8_t, 3>{1, 1, 1} &&
              first.casters == std::array<std::uint8_t, 3>{1, 1, 0} &&
              first.choices == std::array<unsigned, 3>{1, 2, 3} && !first.unchangedSurfaces,
          "Baseline populates per-draw packet state");
    check(prepare(policy).unchangedSurfaces, "Steady unexcluded frame certifies stationary surfaces");

    // Put draw 1 on a host shader so inverseTranspose[3] holds custom parameters before exclusion.
    scene.materials[0].shader = 0;
    const auto scale1 = glm::scale(at(12, 3), glm::vec3(2, 1, .5f));
    policy.worlds[1] = scale1;
    (void)prepare(policy);
    check(renderer.output().instances[1].inverseTranspose[3] == glm::vec4(9, 8, 7, 6),
          "Host shader overwrites inverseTranspose parameters before exclusion");

    // Exclude draws 1 and 2 (1-object view): skip work, clear stale packet state, disable stationary reuse.
    policy.excluded = {false, true, true};
    scene.materials[0].shader = -1; // Switch off host shader while draw 1 is excluded.
    policy.worlds[2] = at(.5f, 2);  // Move draw 2 while excluded.
    renderer.restart(2);            // Restart on an excluded draw must carry over to re-entry.
    policy.resetCounts();
    const auto& isolated = prepare(policy);
    check(policy.excludeCalls == 3 && policy.worldCalls == 1 && policy.historyCalls == 1 &&
              policy.configureCalls == 1 && isolated.classifyCalls == 1 && isolated.excludeCalls == 2 &&
              isolated.invalidateCalls == 0,
          "Excluded draws skip world, history, configure, classification and reborn invalidation");
    check(isolated.opaque == std::vector<unsigned>{0} && isolated.transparent.empty() &&
              isolated.shadows[0].empty() && isolated.scatter.empty(),
          "Excluded draws never enter any queue or scatter list");
    check(isolated.masks == std::array<std::uint8_t, 3>{1, 0, 0} &&
              isolated.casters == std::array<std::uint8_t, 3>{1, 0, 0} &&
              isolated.choices == std::array<unsigned, 3>{1, 0, 0} && !isolated.unchangedSurfaces,
          "Exclusion clears stale packet masks, casters and choices and disables stationary reuse");
    check(!prepare(policy).unchangedSurfaces, "Stationary reuse stays disabled while draws remain excluded");

    // Preserve gpuDriven and restarts for submitted draws while others are excluded.
    input.gpuDriven = true;
    policy.worlds[0] = at(.25f, 3);
    renderer.restart(0);
    policy.resetCounts();
    const auto& indirect = prepare(policy);
    check(indirect.gpuDriven && indirect.opaque == std::vector<unsigned>{0} && indirect.transparent.empty() &&
              indirect.shadows[0].empty() && policy.worldCalls == 1 && indirect.invalidateCalls == 1 &&
              indirect.instances[0].previous == policy.worlds[0],
          "Exclusion preserves gpuDriven and restarts for submitted draws");
    input.gpuDriven = false;

    // Ordinary validation still runs for submitted draws.
    policy.failDraw0 = true;
    rejects([&] { (void)renderer.prepare(input, shadows, policy); }, "Submitted draw skipped validation");
    policy.failDraw0 = false;
    (void)prepare(policy); // Recover from failed frame (resets view).
    (void)prepare(policy); // Advance past reset so re-entry tests non-reset view behavior.

    // Re-enter draws 1 and 2: draw 1 keeps identical world matrix bytes after host-shader change,
    // draw 2 moved while excluded. Both must rebuild transform/inverse and reset motion.
    policy.excluded = {false, false, false};
    policy.worlds[2] = at(1.25f, 2);
    policy.resetCounts();
    const auto& resumed = prepare(policy);
    check(!resumed.view.reset && policy.worldCalls == 3 && resumed.classifyCalls == 3 && resumed.excludeCalls == 0 &&
              !resumed.unchangedSurfaces,
          "Re-entry resumes full preparation and invalidates stationary reuse");
    check(resumed.lastRestart == std::array<bool, 3>{false, true, true} &&
              resumed.instances[1].world == scale1 && resumed.instances[1].previous == scale1 &&
              resumed.instances[2].world == at(1.25f, 2) && resumed.instances[2].previous == at(1.25f, 2),
          "Re-entering draws reset motion history while continuously included draw keeps history");
    check(glm::mat3(resumed.instances[1].inverseTranspose) == glm::mat3(glm::transpose(glm::inverse(scale1))) &&
              resumed.instances[1].inverseTranspose[3] == glm::vec4(0, 0, 0, 1),
          "Re-entry rebuilds normal matrix even when world transform bytes are unchanged");
    check(resumed.shadows[0] == std::vector<unsigned>{1} && resumed.transparent == std::vector<unsigned>{2},
          "Re-entered draws rejoin shadow and camera queues");

    // Frame after re-entry: normal motion resumes and stationary hold can certify again.
    policy.worlds[2] = at(2.f, 2);
    const auto& moving = prepare(policy);
    check(!moving.lastRestart[2] && moving.instances[2].world == at(2.f, 2) &&
              moving.instances[2].previous == at(1.25f, 2),
          "Motion resumes normally on the frame after re-entry");
    check(prepare(policy).unchangedSurfaces, "Stationary reuse recovers once all draws are steady");

    // Policy switch to a policy WITHOUT excludeDraw (disabled path) still resets previously excluded draw.
    policy.excluded = {false, true, false};
    (void)prepare(policy);
    scene.nodes[2].world = at(12.25f, 3);
    const auto& plainResumed = prepare(ScenePolicy{});
    check(!plainResumed.view.reset && plainResumed.lastRestart[1] && !plainResumed.lastRestart[0] &&
              !plainResumed.lastRestart[2] && !plainResumed.unchangedSurfaces &&
              plainResumed.instances[1].world == at(12.25f, 3) &&
              plainResumed.instances[1].previous == at(12.25f, 3) &&
              plainResumed.shadows[0] == std::vector<unsigned>{1},
          "Switching to a policy without excludeDraw resets re-entering motion and keeps offscreen casters");
    scene.nodes[2].world = at(12.5f, 3);
    const auto& plainNext = prepare(ScenePolicy{});
    check(!plainNext.lastRestart[1] && plainNext.instances[1].previous == at(12.25f, 3) &&
              plainNext.instances[1].world == at(12.5f, 3) && plainNext.shadows[0] == std::vector<unsigned>{1},
          "Disabled path preserves ordinary motion and offscreen casters");

    // Two independent views on one scene: main view keeps all draws and stationary reuse while
    // an offscreen 1-object view excludes all other draws without affecting the main view.
    auto shared = studio();
    Renderer<1, Frame> mainView(shared), insetView(shared);
    Selective insetPolicy;
    insetPolicy.excluded = {false, true, true};
    (void)mainView.prepare(input, shadows, ScenePolicy{});
    (void)insetView.prepare(input, shadows, insetPolicy);
    shared.nodes[2].world = at(12.1f, 3);
    mainView.output().unchangedSurfaces = true;
    insetView.output().unchangedSurfaces = true;
    insetView.output().resetCounts();
    insetPolicy.resetCounts();
    const auto& mainFrame = mainView.prepare(input, shadows, ScenePolicy{});
    const auto& insetFrame = insetView.prepare(input, shadows, insetPolicy);
    check(mainFrame.opaque == std::vector<unsigned>{0} && mainFrame.transparent == std::vector<unsigned>{2} &&
              mainFrame.shadows[0] == std::vector<unsigned>{1} &&
              mainFrame.instances[1].previous == at(12, 3) && mainFrame.instances[1].world == at(12.1f, 3),
          "Main view retains all draws, shadows and motion while another view excludes them");
    check(insetPolicy.worldCalls == 1 && insetPolicy.configureCalls == 1 && insetFrame.classifyCalls == 1 &&
              insetFrame.excludeCalls == 2 && insetFrame.opaque == std::vector<unsigned>{0} &&
              insetFrame.transparent.empty() && insetFrame.shadows[0].empty() && !insetFrame.unchangedSurfaces,
          "Offscreen 1-object view skips excluded draws independently of the main view");
    mainView.output().unchangedSurfaces = true;
    check(mainView.prepare(input, shadows, ScenePolicy{}).unchangedSurfaces,
          "Main view stationary reuse stays unaffected by another view's exclusions");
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
    checkSharedMaterials();
    checkDrawExclusion();
    checkInputs();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
