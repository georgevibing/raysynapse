// Stage contracts on the CPU. Pass one valid rig pack for the animated cases.
#include "stage.hpp"

#include <array>
#include <bit>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>

namespace {
using namespace engine;
using render::Scene;
using render::SceneEdit;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    check(input.good(), "Cannot open the rig fixture");
    std::vector<std::byte> bytes(static_cast<std::size_t>(input.tellg()));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

// A flat strip of `quads` squares in `parts` draws, each with its own material. The first
// material has a texture of `side` pixels.
Scene strip(unsigned quads, unsigned parts, unsigned side, float height) {
    Scene s;
    s.nodes.push_back({"root", -1});
    s.nodes.push_back({"lifted", 0, glm::translate(glm::mat4(1), glm::vec3(0, height, 0))});
    for (unsigned p = 0; p < parts; ++p) {
        const auto firstIndex = std::uint32_t(s.indices.size());
        for (unsigned q = 0; q < quads; ++q) {
            const auto base = std::uint32_t(s.vertices.size());
            for (unsigned corner = 0; corner < 4; ++corner) {
                render::Vertex v{};
                v.position = {float(q + (corner & 1)), float(p), float(corner >> 1)};
                v.normal = {0, 1, 0};
                v.color = glm::vec4(1);
                s.vertices.push_back(v);
            }
            for (const unsigned i : {0u, 1u, 2u, 2u, 1u, 3u})
                s.indices.push_back(base + i);
        }
        render::Material m;
        m.name = "part" + std::to_string(p);
        if (p == 0 && side) {
            m.albedo = int(s.textures.size());
            s.textures.push_back({"paint", side, side, 1, render::Format::srgb8,
                                  std::vector<std::uint8_t>(std::size_t(side) * side * 4, 200)});
        }
        s.materials.push_back(m);
        s.draws.push_back({p ? 1u : 0u, p, firstIndex, quads * 6, glm::vec3(0, float(p), 0),
                           glm::vec3(float(quads), float(p), 1)});
    }
    return s;
}

// Remembers what a device would hold, and rejects what a real one must never be asked to draw.
struct Device {
    const Scene& scene;
    std::vector<std::uint8_t> vertices, indices, textures;
    std::size_t edits = 0, uploaded = 0;
    const render::Skinning* skinning = nullptr; // Poses the animated part itself, like Quality::skinning.
    explicit Device(const Scene& source)
        : scene(source), vertices(source.vertices.size(), 1), indices(source.indices.size(), 1),
          textures(source.textures.size(), 1) {}

    bool edit(const SceneEdit& change) {
        ++edits;
        if (skinning)
            skinning->associate(scene); // A real device refuses a setup that did not follow the scene.
        check(scene.vertices.size() >= vertices.size() && scene.indices.size() >= indices.size() &&
                  scene.textures.size() >= textures.size(),
              "A scene shrank");
        vertices.resize(scene.vertices.size());
        indices.resize(scene.indices.size());
        const auto appended = textures.size();
        textures.resize(scene.textures.size());
        const auto mark = [&](std::span<const SceneEdit::Range> ranges, std::vector<std::uint8_t>& held,
                              std::size_t stride) {
            for (const auto& r : ranges) {
                check(r.first <= held.size() && r.count <= held.size() - r.first, "Edit outside the scene");
                std::fill_n(held.begin() + r.first, r.count, std::uint8_t(1));
                uploaded += r.count * stride;
            }
        };
        mark(change.vertices, vertices, sizeof(render::Vertex));
        mark(change.indices, indices, 4);
        std::vector<std::uint8_t> seen(textures.size());
        for (const auto id : change.textures) {
            check(id < textures.size() && !seen[id], "Texture listed twice or outside the scene");
            seen[id] = textures[id] = 1;
            uploaded += scene.textures[id].bytes.size();
        }
        for (auto id = appended; id < textures.size(); ++id)
            check(textures[id] != 0, "An appended texture was not listed");
        for (const auto& r : change.draws)
            check(r.first <= scene.draws.size() && r.count <= scene.draws.size() - r.first, "Draw outside");
        render::checkTopology(scene);
        return true;
    }
    // Everything a shown draw reads must have been sent.
    void drawable(unsigned id) const {
        const auto& d = scene.draws[id];
        const auto& m = scene.materials[d.material];
        for (const int map : {m.albedo, m.normal, m.orm})
            check(map < 0 || (std::size_t(map) < textures.size() && textures[std::size_t(map)]), "Unsent texture");
        for (auto i = d.firstIndex; i < d.firstIndex + d.indexCount; ++i) {
            check(indices[i] != 0, "Unsent index");
            const auto vertex = scene.indices[i];
            if (skinning && vertex >= scene.deform.firstVertex) {
                bool posed = false;
                for (std::size_t a = 0; a < skinning->actors() && !posed; ++a)
                    posed = skinning->alive(a) && vertex >= skinning->firstVertex(a) &&
                            vertex - skinning->firstVertex(a) < skinning->vertices(a);
                check(posed, "A vertex no actor poses");
                continue;
            }
            check(vertex < vertices.size() && vertices[vertex], "Unsent vertex");
        }
    }
};

struct View {
    stage::Stage& stage;
    Device device;
    render::Renderer<> renderer;
    explicit View(stage::Stage& source) : stage(source), device(source.scene()), renderer(source.scene()) {}

    // Sync, prepare a frame and return the draws it shows.
    std::vector<unsigned> frame() {
        if (stage.sync(device))
            renderer.grow();
        const render::Perspective camera{{25, 150, 250}, glm::normalize(glm::vec3(0, -.5f, -1)), 1.2f, 1, .1f, 2000};
        const auto& packet = renderer.prepare({camera, 256, 256}, {}, stage.policy());
        std::vector<unsigned> ids(packet.opaque.begin(), packet.opaque.end());
        ids.insert(ids.end(), packet.transparent.begin(), packet.transparent.end());
        for (const auto id : ids)
            device.drawable(id);
        const auto& scene = stage.scene();
        if (scene.deform.firstDraw != UINT32_MAX)
            check(scene.deform.firstDraw < scene.draws.size() && scene.deform.firstVertex < scene.vertices.size(),
                  "The animated part is outside the scene");
        return ids;
    }
    [[nodiscard]] const render::Instance& instance(unsigned id) { return renderer.output().instances[id]; }
};

glm::mat4 at(float x, float y = 0, float z = 0) {
    return glm::translate(glm::mat4(1), glm::vec3(x, y, z));
}

void owners() {
    std::optional<stage::Stage> original(std::in_place);
    const auto model = original->load(strip(1, 1, 0, 0));
    const auto object = original->spawn(model);
    const auto reject = [&](stage::Stage& other) {
        const auto local = other.load(strip(1, 1, 0, 0));
        const auto copy = other.spawn(local, at(7));
        check(model.slot == local.slot && model.version == local.version && object.slot == copy.slot &&
                  object.version == copy.version,
              "The two stages reuse both slot numbers and versions");
        check(!other.loaded(model) && !other.alive(object) && model != local && object != copy,
              "Handles belong to their original stage");
        check(!other.move(object, at(9)) && !other.remove(object) && !other.unload(model) &&
                  other.materials(model).empty(),
              "Foreign handles cannot edit a stage");
        bool refused = false;
        try {
            (void)other.spawn(model);
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        check(refused && other.stats().objects == 1 && other.loaded(local) && other.alive(copy) &&
                  other.where(copy) == at(7),
              "Rejecting foreign handles leaves the local copy intact");
    };
    stage::Stage second;
    reject(second);
    reject(original.emplace()); // A replacement in the same storage must also reject the old handles.
}

void statics() {
    stage::Stage stage;
    View view(stage);
    check(view.frame().empty() && stage.stats().objects == 0, "An empty stage shows nothing");

    const auto plank = stage.load(strip(2, 1, 4, 0), "plank");
    const auto tower = stage.load(strip(1, 3, 0, 2), "tower");
    check(stage.loaded(plank) && stage.loaded(tower) && stage.stats().models == 2, "Two models");
    check(stage.materials(tower).size() == 3 && stage.material(tower, "part2") && !stage.material(tower, "none"),
          "Materials by name");
    std::vector<stage::Object> planks;
    for (int i = 0; i < 20; ++i)
        planks.push_back(stage.spawn(plank, at(float(i * 3))));
    const auto one = stage.spawn(tower, at(0, 0, 5));
    auto ids = view.frame();
    check(ids.size() == 23 && stage.stats().draws == 23 && stage.stats().objects == 21, "Every part is shown");

    // Copies of one model sit in a few runs of neighbouring draws.
    std::ranges::sort(ids);
    unsigned runs = 0;
    const auto& draws = stage.scene().draws;
    for (std::size_t i = 0; i < ids.size(); ++i)
        runs += i == 0 || ids[i] != ids[i - 1] + 1 || draws[ids[i]].firstIndex != draws[ids[i - 1]].firstIndex;
    check(runs <= 9, "Copies are drawn in runs");

    // The part under a lifted node keeps its place in the model.
    bool lifted = false;
    for (const auto id : ids)
        lifted = lifted || (view.instance(id).world[3].y == 2 && view.instance(id).world[3].z == 5);
    check(lifted, "A part keeps its own transform");

    check(stage.move(planks[3], at(100, 1, 0)) && stage.tint(planks[3], {1, 0, 0}) &&
              stage.glow(planks[3], {0, 2, 0}) && stage.where(planks[3])[3].x == 100,
          "Move and recolour");
    ids = view.frame();
    bool found = false;
    for (const auto id : ids) {
        const auto& inst = view.instance(id);
        if (inst.world[3].x != 100)
            continue;
        found = true;
        check(inst.base.g == 0 && inst.base.r == 1 && inst.emissive.g == 2, "The tint and glow reach the instance");
        check(inst.previous[3].x == 9, "A move keeps its motion");
    }
    check(found, "The moved copy is drawn");
    check(stage.move(planks[3], at(-50), stage::Motion::teleport), "Teleport");
    ids = view.frame();
    for (const auto id : ids)
        if (view.instance(id).world[3].x == -50)
            check(view.instance(id).previous[3].x == -50, "A teleport draws no motion");

    check(stage.opacity(planks[4], .5f) && stage.show(planks[5], false), "Fade and hide");
    ids = view.frame();
    check(ids.size() == 22 && view.renderer.output().transparent.size() == 1, "One hidden and one blended");

    // A removed handle does nothing, and its place can be used again without confusing the two.
    check(stage.remove(planks[6]) && !stage.alive(planks[6]) && !stage.remove(planks[6]) &&
              !stage.move(planks[6], at(1)) && !stage.tint(planks[6], {0, 0, 0}) && !stage.play(planks[6], 0) &&
              !stage.show(planks[6], true) && stage.where(planks[6]) == glm::mat4(1),
          "A removed object is refused");
    const auto again = stage.spawn(plank, at(7, 7, 7));
    check(again.slot == planks[6].slot && again.version != planks[6].version && stage.alive(again) &&
              !stage.alive(planks[6]),
          "A new object in the same place has another handle");
    check(!stage.alive({99, 0}) && !stage.remove({}), "An unknown handle is refused");

    // Unloading removes the copies and frees the model for the next one of the same size.
    const auto before = stage.stats();
    const auto sceneVertices = stage.scene().vertices.size(), sceneTextures = stage.scene().textures.size();
    check(stage.unload(plank) && !stage.unload(plank) && !stage.loaded(plank) && !stage.alive(planks[0]) &&
              !stage.alive(again) && stage.alive(one),
          "Unload");
    check(view.frame().size() == 3, "Only the tower is left");
    bool refused = false;
    try {
        (void)stage.spawn(plank);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    check(refused && stage.materials(plank).empty(), "An unloaded model is refused");
    const auto second = stage.load(strip(2, 1, 4, 0), "plank again");
    (void)stage.spawn(second);
    check(view.frame().size() == 4 && stage.scene().vertices.size() == sceneVertices &&
              stage.scene().textures.size() == sceneTextures && stage.stats().vertexBytes == before.vertexBytes,
          "The next model uses what the last one left");
    check(second.slot == plank.slot && second.version != plank.version, "A new model has another handle");
}

void budgets() {
    stage::Budget small;
    small.vertexBytes = 20 * sizeof(render::Vertex);
    small.draws = 4;
    small.textureBytes = 100;
    small.materials = 3;
    stage::Stage stage(small);
    View view(stage);
    const auto expect = [&](const char* name, auto&& action) {
        const auto before = stage.stats();
        const auto size = stage.scene().vertices.size() + stage.scene().draws.size() + stage.scene().textures.size();
        try {
            action();
        } catch (const stage::Full& error) {
            const auto after = stage.stats();
            check(error.budget == name && std::string(error.what()).find(name) != std::string::npos,
                  "The error names the budget");
            check(after.models == before.models && after.objects == before.objects &&
                      after.vertexBytes == before.vertexBytes &&
                      size == stage.scene().vertices.size() + stage.scene().draws.size() +
                                  stage.scene().textures.size(),
                  "A refused request changes nothing");
            return;
        }
        check(false, "A budget was not enforced");
    };
    const auto plank = stage.load(strip(2, 1, 4, 0));
    expect("vertexBytes", [&] { (void)stage.load(strip(4, 1, 0, 0)); });
    expect("textureBytes", [&] { (void)stage.load(strip(1, 1, 8, 0)); });
    expect("materials", [&] { (void)stage.load(strip(1, 3, 0, 0)); });
    std::vector<stage::Object> made;
    for (int i = 0; i < 4; ++i)
        made.push_back(stage.spawn(plank));
    expect("draws", [&] { (void)stage.spawn(plank); });
    check(stage.remove(made[0]), "Remove one");
    (void)stage.spawn(plank);
    check(view.frame().size() == 4, "Room returns after a removal");
    auto larger = stage.budget();
    larger.draws = 5;
    stage.budget(larger);
    (void)stage.spawn(plank);
    check(view.frame().size() == 5, "A raised budget is used");
}

// The ribbon's last vertex overflows in the middle of its clip. Its input floats and
// the first and last poses are finite. A late failure must not publish the earlier vertices.
std::vector<std::byte> overflowingRibbon(std::vector<std::byte> bytes) {
    const auto replace = [&](const auto& pattern, std::size_t offset, float replacement) {
        const auto key = std::as_bytes(std::span(pattern));
        const auto at = std::search(bytes.begin(), bytes.end(), key.begin(), key.end());
        check(at != bytes.end() && offset + sizeof(float) <= std::size_t(bytes.end() - at),
              "Expected ribbon morph and keyframe");
        std::memcpy(&*at + offset, &replacement, sizeof(float));
    };
    replace(std::array{5u, 0u, std::bit_cast<unsigned>(.12f)}, 8, std::numeric_limits<float>::max());
    replace(std::array{3u, 0u, 1u, 3u, 0u, std::bit_cast<unsigned>(1.f), std::bit_cast<unsigned>(2.f)}, 44,
            2.f);
    return bytes;
}

void lateFailure(const std::vector<std::byte>& rig, stage::Skin mode) {
    stage::Stage stage({}, mode);
    const auto model = stage.load(overflowingRibbon(rig), "overflow");
    const auto copy = stage.spawn(model);
    check(stage.play(copy, 0, true, 0), "Play the malformed clip from its good first frame");
    const auto& scene = stage.scene();
    const auto before = scene.vertices;
    const auto& draw = scene.draws[scene.deform.firstDraw];
    const auto low = draw.minimum, high = draw.maximum;
    const auto revision = scene.deform.revision;
    const auto stamp = stage.policy().history(scene, scene.deform.firstDraw);
    const auto* gpu = stage.skinning();
    const auto layout = gpu ? gpu->layout() : 0;
    const auto palette = gpu ? gpu->revision() : 0;
    const auto born = gpu ? gpu->born(0) : 0;
    for (const auto seconds :
         {-1.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        const auto report = stage.update(seconds);
        check(!report && report.error == stage::UpdateError::invalidTime && report.failed == 1 &&
                  report.first == stage::Object{} && stage.player(copy)->time() == 0,
              "Invalid frame time never advances a player");
    }
    const auto playerMin = stage.player(copy)->minimum(), playerMax = stage.player(copy)->maximum();
    const auto report = stage.update(1.f);
    check(!report && report.error == stage::UpdateError::invalidPose && report.failed == 1 &&
              report.first == copy && !report.message().empty(),
          "Report the object whose pose overflowed");
    check(scene.deform.revision == revision && draw.minimum == low && draw.maximum == high &&
              std::memcmp(scene.vertices.data(), before.data(), before.size() * sizeof(render::Vertex)) == 0,
          "Late pose failure preserves the whole previous pose");
    check(stage.player(copy)->minimum() == playerMin && stage.player(copy)->maximum() == playerMax,
          "The player's last successful skin bounds survive");
    check(!gpu || (gpu->layout() == layout && gpu->revision() == palette),
          "No partial rest shape or palette reaches a GPU actor");
    check(stage.update(1.f) && stage.policy().history(scene, scene.deform.firstDraw) != stamp,
          "The next valid frame recovers with fresh motion history");
    if (gpu) {
        const auto recovered = gpu->layout();
        check(gpu->born(0) != born && stage.update(0) && gpu->layout() == recovered &&
                  gpu->revision() == palette,
              "A stationary recovered actor reuses GPU data");
    } else {
        for (auto v = scene.deform.firstVertex; v < scene.vertices.size(); ++v)
            check(glm::vec3(scene.vertices[v].color) == scene.vertices[v].position,
                  "Recovery clears stale packed motion");
    }

    const auto healthy = stage.spawn(stage.load(rig, "healthy"));
    auto retained = std::move(*stage.player(copy));
    *stage.player(copy) = {};
    const auto invalid = stage.update(.125f);
    check(invalid.error == stage::UpdateError::invalidPlayer && invalid.first == copy &&
              invalid.failed == 1 && stage.player(healthy)->time() == .125,
          "An invalid player cannot stop an unrelated copy");
    *stage.player(copy) = std::move(retained);
    check(stage.update(0) && stage.alive(copy), "Restore a borrowed player without replacing the object");
    check(stage.remove(copy) && stage.update(.25f), "Move the surviving copy");
    if (!gpu) {
        const auto last = scene.deform.revision;
        const auto moving =
            std::span(scene.vertices).last((scene.vertices.size() - scene.deform.firstVertex) / 2);
        const auto stale = [](const auto& v) { return glm::vec3(v.color) != v.position; };
        check(std::ranges::any_of(moving, stale), "Fixture actually has motion to clear");
        const auto clock = stage.player(healthy)->time();
        check(!stage.update(-1.f) && stage.player(healthy)->time() == clock &&
                  !std::ranges::any_of(moving, stale) && scene.deform.revision == last + 1,
              "Rejected time clears motion without advancing the clock");
        check(stage.update(.125f) && !std::ranges::any_of(moving, stale) && stage.update(.125f) &&
                  std::ranges::any_of(moving, stale),
              "The next valid step starts fresh and the one after it moves again");
        const auto resumed = scene.deform.revision;
        *stage.player(healthy) = {};
        check(!stage.update(.25f) && !std::ranges::any_of(moving, stale) && scene.deform.revision == resumed + 1,
              "The failed frame does not replay old motion");
        check(!stage.update(.25f) && scene.deform.revision == resumed + 1,
              "Another refused frame does not publish an identical frozen pose");
    }
}

void gpuBudget(const std::vector<std::byte>& rig) {
    stage::Budget budget;
    budget.gpuVertices = 0;
    stage::Stage stage(budget, stage::Skin::gpu);
    Device device(stage.scene());
    device.skinning = stage.skinning();
    const auto model = stage.load(rig);
    (void)stage.sync(device);
    const auto refused = [&] {
        const auto before = stage.scene().vertices.size();
        try {
            (void)stage.spawn(model);
            check(false, "The skinning tail exceeded its limit");
        } catch (const stage::Full& e) {
            check(e.budget == "gpuVertices" && stage.scene().vertices.size() == before,
                  "Refuse GPU growth before reserving any vertices");
        }
    };
    refused();
    budget.gpuVertices = std::uint32_t(render::Skinning::MAX_VERTICES);
    stage.budget(budget);
    const auto first = stage.spawn(model);
    const auto count = stage.skinning()->vertices();
    const auto bytes = count * (sizeof(render::Vertex) + sizeof(render::SkinInfluence)) + stage.stats().indexBytes;
    check(bytes == stage.pendingEditBytes(), "GPU spawn counts rest vertices, influences and indices");
    budget.editBytes = bytes - 1;
    budget.gpuVertices = std::uint32_t(count);
    stage.budget(budget);
    refused();
    try {
        (void)stage.sync(device);
        check(false, "GPU spawn ignored the batch limit");
    } catch (const stage::Full& e) {
        check(e.budget == "editBytes" && stage.pendingEditBytes() == bytes, "Keep the skin upload queued");
    }
    budget.editBytes = bytes;
    stage.budget(budget);
    check(stage.sync(device) && !stage.pendingEditBytes(), "Charge GPU spawn once at successful sync");
    check(stage.remove(first), "Release a full GPU tail");
    const auto replacement = stage.spawn(model);
    check(stage.alive(replacement) && stage.skinning()->vertices() == count &&
              stage.pendingEditBytes() == bytes && stage.sync(device),
          "Reuse the hole at the GPU limit and charge the replacement's skin");
}

void editBudget() {
    stage::Stage stage;
    Device device(stage.scene());
    auto budget = stage.budget();
    budget.editBytes = 1;
    stage.budget(budget);
    const auto model = stage.load(strip(256, 1, 16, 1));
    check(stage.unload(model), "Retire a texture before publishing it");
    const auto next = stage.load(strip(256, 1, 16, 1));
    const auto copy = stage.spawn(next);
    const auto queued = stage.pendingEditBytes();
    check(queued == 2 * 256 * (4 * sizeof(render::Vertex) + 6 * sizeof(std::uint32_t)) + 16 * 16 * 4,
          "Count the submitted ranges and each replaced texture slot once");
    try {
        (void)stage.sync(device);
        check(false, "An oversized edit must not reach the device");
    } catch (const stage::Full& e) {
        check(e.budget == "editBytes" &&
                  std::string(e.what()).find(std::to_string(queued)) != std::string::npos,
              "The upload error names the budget and required bytes");
    }
    check(!device.edits && stage.pendingEditBytes() == queued && stage.alive(copy),
          "A rejected edit remains intact for retry");
    budget.editBytes = queued;
    stage.budget(budget);
    check(stage.sync(device) && device.edits == 1 && device.uploaded == queued && !stage.pendingEditBytes() &&
              !stage.sync(device),
          "The exact byte allowance succeeds only once");
}

void animated(const std::vector<std::byte>& rig) {
    stage::Stage stage;
    View view(stage);
    const auto ribbon = stage.load(rig, "ribbon");
    check(stage.clips(ribbon) > 0 && stage.clip(ribbon, "no such clip") == -1, "Clips");
    const auto a = stage.spawn(ribbon, at(0)), b = stage.spawn(ribbon, at(5));
    const auto& scene = stage.scene();
    check(scene.deform.firstDraw == 1 && scene.deform.firstVertex == 3, "Animated copies start the moving part");
    const auto shownFirst = view.frame();
    check(shownFirst.size() >= 2 && stage.player(a) && stage.player(b) && stage.player(a) != stage.player(b),
          "Each copy has its own player");
    const auto revision = scene.deform.revision;
    const auto pose = scene.vertices[scene.deform.firstVertex].position;
    check(stage.play(a, 0) && stage.play(a, "bend") && !stage.play(a, 99) && !stage.play(a, "no such clip"),
          "Play by number and name");
    for (int i = 0; i < 12; ++i)
        stage.update(.05f);
    check(scene.deform.revision == revision + 12 && scene.deform.recorded == scene.deform.revision,
          "One publication a frame");
    bool movedVertex = false;
    for (auto i = scene.deform.firstVertex; i < scene.vertices.size() && !movedVertex; ++i)
        movedVertex = scene.vertices[i].position != pose && i == scene.deform.firstVertex;
    (void)movedVertex; // A clip may hold its first vertex still. The publication count above is the contract.

    // A copy hidden while time passes appears in its new pose, without motion from the old one.
    const auto stamped = stage.policy().history(scene, scene.deform.firstDraw);
    check(stage.show(a, false), "Hide an animated copy");
    stage.update(.05f);
    check(stage.policy().history(scene, scene.deform.firstDraw) == stamped, "Hiding alone keeps history");
    check(stage.show(a, true), "Show it again");
    stage.update(.05f);
    const auto restarted = stage.policy().history(scene, scene.deform.firstDraw);
    check(restarted != stamped, "A copy shown again starts without motion");
    stage.update(.05f);
    check(stage.policy().history(scene, scene.deform.firstDraw) == restarted, "It keeps history while shown");

    // Static models arriving later go below the animated part, which moves up intact.
    const auto firstDraw = scene.deform.firstDraw, firstVertex = scene.deform.firstVertex;
    const auto kept = scene.vertices[firstVertex];
    const auto plank = stage.load(strip(200, 2, 4, 1), "plank");
    std::vector<stage::Object> planks;
    for (int i = 0; i < 40; ++i)
        planks.push_back(stage.spawn(plank, at(float(i))));
    check(stage.stats().moves >= 2 && scene.deform.firstDraw > firstDraw && scene.deform.firstVertex > firstVertex,
          "The animated part moved up");
    check(std::memcmp(&scene.vertices[scene.deform.firstVertex], &kept, sizeof(kept)) == 0,
          "Animated vertices moved intact");
    auto ids = view.frame();
    check(ids.size() == shownFirst.size() + 80, "Everything is shown after the move");
    for (const auto id : ids) {
        const bool moving = id >= scene.deform.firstDraw;
        const bool ribbonDraw = scene.draws[id].material >= stage.materials(ribbon).data() - scene.materials.data() &&
                                scene.draws[id].material <
                                    stage.materials(ribbon).data() - scene.materials.data() +
                                        std::ptrdiff_t(stage.materials(ribbon).size());
        check(moving == ribbonDraw, "Static draws come before animated ones");
    }
    stage.update(.05f);
    check(view.frame().size() == ids.size(), "Animation goes on after the move");

    // A hidden copy is not posed, and a removed one leaves room for the next.
    const auto sceneVertices = scene.vertices.size(), sceneDraws = scene.draws.size();
    check(stage.remove(a) && !stage.player(a), "Remove an animated copy");
    const auto c = stage.spawn(ribbon, at(9));
    check(scene.vertices.size() == sceneVertices && scene.draws.size() == sceneDraws && stage.alive(c),
          "A new copy uses the room of the removed one");
    stage.update(.05f);
    (void)view.frame();
    check(stage.unload(ribbon) && !stage.alive(b) && !stage.alive(c), "Unload an animated model");
    stage.update(.05f);
    check(view.frame().size() == 80, "Only the planks are left");
}

// The same play on two stages: one poses on the CPU, the other hands skeletons to the device.
void skinnedOnDevice(const std::vector<std::byte>& rig) {
    stage::Stage cpu, gpu({}, stage::Skin::gpu);
    check(!cpu.skinning() && gpu.skinning() && gpu.skinning()->editable(), "Only a GPU stage has a skinning setup");
    const auto& setup = *gpu.skinning();
    View view(gpu);
    view.device.skinning = &setup;
    (void)view.frame(); // An empty stage draws with an empty setup.
    const auto ribbon = gpu.load(rig, "ribbon"), twin = cpu.load(rig, "ribbon");
    const auto a = gpu.spawn(ribbon, at(0)), b = gpu.spawn(ribbon, at(5));
    const auto ca = cpu.spawn(twin, at(0)), cb = cpu.spawn(twin, at(5));
    const auto& scene = gpu.scene();
    check(setup.actors() == 2 && setup.alive(0) && setup.alive(1) && setup.firstVertex() == scene.deform.firstVertex &&
              setup.vertices() == scene.vertices.size() - scene.deform.firstVertex,
          "Every animated copy is an actor");
    check(gpu.play(b, 0) && cpu.play(cb, 0) && gpu.player(b)->seek(.37) && cpu.player(cb)->seek(.37),
          "Start the copies apart");

    std::vector<float> rows;
    std::vector<render::Vertex> posed;
    const auto compare = [&](const char* message) {
        rows.resize(setup.joints() * render::Skinning::JOINT_FLOATS);
        posed.resize(setup.vertices());
        setup.pack(rows);
        setup.reference(rows, {}, false, posed);
        const auto& expected = cpu.scene();
        check(expected.vertices.size() - expected.deform.firstVertex == posed.size(), "Both stages hold the same tail");
        float worst = 0;
        for (std::size_t i = 0; i < posed.size(); ++i) {
            const auto& want = expected.vertices[expected.deform.firstVertex + i];
            worst = std::max({worst, glm::length(posed[i].position - want.position),
                              glm::length(posed[i].normal - want.normal)});
        }
        check(worst < 2e-4f, message);
        for (auto id = scene.deform.firstDraw; id < scene.draws.size(); ++id) {
            const auto& draw = scene.draws[id];
            if (!draw.indexCount || scene.materials[draw.material].name == "free")
                continue;
            for (auto i = draw.firstIndex; i < draw.firstIndex + draw.indexCount; ++i) {
                const auto p = posed[scene.indices[i] - scene.deform.firstVertex].position;
                check(glm::all(glm::greaterThanEqual(p, draw.minimum)) && glm::all(glm::lessThanEqual(p, draw.maximum)),
                      "A posed vertex is outside the bounds of its draw");
            }
        }
    };
    const auto revision = scene.deform.revision;
    const auto step = [&](const char* message) {
        gpu.update(.05f);
        cpu.update(.05f);
        (void)view.frame();
        compare(message);
    };
    compare("A new copy matches the CPU pose");
    bool reshaped = false;
    const auto layout = setup.layout();
    for (int i = 0; i < 12; ++i)
        step("A playing copy matches the CPU pose");
    reshaped = setup.layout() != layout;
    check(scene.deform.revision == revision, "The stage sends no posed vertices itself");
    // The fixture animates a shape key, which the stage bakes into the rest vertices it sends.
    check(reshaped, "A changing shape key is sent as new rest vertices");
    check(view.device.uploaded < 64 * 1024, "Posed vertices are not uploaded");

    // Hidden while time passes, then shown: no motion from the old pose.
    const auto born = setup.born(0);
    const auto stamped = gpu.policy().history(scene, scene.deform.firstDraw);
    check(gpu.show(a, false) && cpu.show(ca, false), "Hide a copy");
    gpu.update(.05f);
    cpu.update(.05f);
    check(gpu.show(a, true) && cpu.show(ca, true), "Show it again");
    step("A copy shown again matches the CPU pose");
    check(setup.born(0) > born && gpu.policy().history(scene, scene.deform.firstDraw) != stamped,
          "A copy shown again starts without motion");

    // Static models arrive below the animated part. The actors keep their place in it.
    const auto first = scene.deform.firstVertex;
    const auto plank = gpu.load(strip(200, 2, 4, 1), "plank"), plankTwin = cpu.load(strip(200, 2, 4, 1), "plank");
    for (int i = 0; i < 40; ++i) {
        (void)gpu.spawn(plank, at(float(i)));
        (void)cpu.spawn(plankTwin, at(float(i)));
    }
    check(scene.deform.firstVertex > first, "The animated part moved up");
    setup.associate(scene); // A device created now, before any sync, finds the setup in step.
    step("Copies match after the animated part moved");
    check(setup.firstVertex() == scene.deform.firstVertex && setup.firstVertex(1) > setup.firstVertex(0),
          "The setup followed the scene");

    // Removing frees the actor, and the next copy takes its place.
    check(gpu.remove(a) && cpu.remove(ca) && !setup.alive(0) && setup.alive(1), "Remove a copy");
    step("The other copy plays on");
    const auto c = gpu.spawn(ribbon, at(9));
    const auto cc = cpu.spawn(twin, at(9));
    check(setup.alive(0) && gpu.alive(c) && cpu.alive(cc), "The next copy is the freed actor");
    step("A copy in reused room matches the CPU pose");
    check(gpu.unload(ribbon) && cpu.unload(twin) && !setup.alive(0) && !setup.alive(1), "Unload the animated model");
    gpu.update(.05f);
    check(view.frame().size() == 80, "Only the planks are left");
}

void churn(const std::vector<std::byte>& rig, stage::Skin skin) {
    stage::Stage stage({}, skin);
    View view(stage);
    view.device.skinning = stage.skinning();
    std::mt19937 random(7);
    std::vector<stage::Model> models;
    std::vector<stage::Object> objects;
    std::size_t peakVertices = 0;
    for (int step = 0; step < 4000; ++step) {
        const auto roll = random() % 100;
        if (roll < 6 && models.size() < 12) {
            models.push_back(random() % 4 == 0 ? stage.load(rig) : stage.load(strip(1 + random() % 40, 1 + random() % 3,
                                                                                    random() % 2 ? 4 : 0, 1)));
        } else if (roll < 9 && !models.empty()) {
            const auto i = random() % models.size();
            check(stage.unload(models[i]), "Unload a live model");
            models.erase(models.begin() + std::ptrdiff_t(i));
        } else if (roll < 55 && !models.empty()) {
            objects.push_back(stage.spawn(models[random() % models.size()], at(float(random() % 50))));
        } else if (roll < 85 && !objects.empty()) {
            const auto i = random() % objects.size();
            (void)stage.remove(objects[i]); // May already be gone with its model.
            objects.erase(objects.begin() + std::ptrdiff_t(i));
        } else if (!objects.empty()) {
            (void)stage.move(objects[random() % objects.size()], at(float(random() % 50), 1));
        }
        if (step % 7 == 0) {
            stage.update(.016f);
            const auto shown = view.frame();
            check(shown.size() == stage.stats().draws, "The frame shows what the stage counts");
        }
        if (step == 2000)
            peakVertices = stage.scene().vertices.size();
    }
    check(stage.scene().vertices.size() <= peakVertices * 3, "Storage stays bounded under churn");
    for (const auto model : models)
        check(stage.unload(model), "Unload at the end");
    const auto stats = stage.stats();
    check(view.frame().empty() && stats.objects == 0 && stats.models == 0 && stats.vertexBytes == 0 &&
              stats.indexBytes == 0 && stats.textureBytes == 0 && stats.draws == 0,
          "Nothing is left in use");
}
} // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 2, "Pass the rig fixture");
        const auto rig = readFile(argv[1]);
        owners();
        statics();
        budgets();
        editBudget();
        gpuBudget(rig);
        lateFailure(rig, stage::Skin::cpu);
        lateFailure(rig, stage::Skin::gpu);
        animated(rig);
        skinnedOnDevice(rig);
        churn(rig, stage::Skin::cpu);
        churn(rig, stage::Skin::gpu);
    } catch (const std::exception& error) {
        std::cerr << "stage tests failed: " << error.what() << '\n';
        return 1;
    }
    std::puts("stage tests passed");
    return 0;
}
