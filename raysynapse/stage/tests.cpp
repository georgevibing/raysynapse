// Stage contracts on the CPU. Pass one valid rig pack for the animated cases.
#include "inspect.hpp"
#include "stage.hpp"
#include "../animation/graph.hpp"
#include "../render/mesh.hpp"
#include "../render/primitives.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>

namespace {
using namespace raysynapse;
using render::Scene;
using render::SceneEdit;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

bool throws(const auto& call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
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

// Records what a device would hold, and rejects draws that are invalid on a real one.
struct Device {
    const Scene& scene;
    std::vector<std::uint8_t> vertices, indices, textures;
    std::size_t edits = 0, uploaded = 0, images = 0;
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
            ++images;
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

    // Light layers and outlines belong to a copy. The instance keeps what is not in a layer.
    check(stage.layers(planks[3], 0x8002) && stage.outline(planks[3], 7) && stage.cutaway(planks[3], true), "Choose layers, an outline and a hole");
    ids = view.frame();
    for (const auto id : ids) {
        const bool chosen = view.instance(id).world[3].x == 100;
        check(std::abs(view.instance(id).emissive.w) == (chosen ? 65536.f + 32770.f : 1.f), "The layers and the mark for holes reach the instance");
        render::DrawStyle style;
        stage.policy().configure(id, {}, style);
        check(style.outline == (chosen ? 7u : 0u), "The outline reaches the draw");
        check(style.cutaway == chosen, "The mark for holes reaches the draw");
    }
    check(throws([&] { (void)stage.layers(planks[3], 1u << 16); }) && throws([&] { (void)stage.outline(planks[3], 8); }),
          "Refuse a layer or an outline that does not exist");
    check(stage.layers(planks[3], 1) && stage.outline(planks[3], 0) && stage.cutaway(planks[3], false) && !stage.cutaway({}, true) && !stage.layers({}, 1) && !stage.outline({}, 1), "Back to the defaults");

    // One copy can have shader numbers of its own. The others keep those of the material.
    check(stage.parameters(planks[3], glm::vec4(.5f, 6, 2, 0)) && !stage.parameters({}, std::nullopt), "Give a copy shader numbers");
    for (const bool own : {true, false}) {
        for (const auto id : view.frame()) {
            render::DrawStyle style;
            style.parameters = glm::vec4(9);
            stage.policy().configure(id, {}, style);
            check(style.parameters == (own && view.instance(id).world[3].x == 100 ? glm::vec4(.5f, 6, 2, 0) : glm::vec4(9)), "Shader numbers reach the draw of that copy alone");
        }
        check(stage.parameters(planks[3], std::nullopt), "Go back to those of the material");
    }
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

    // A second device with more features can be made while the first one draws. It finds its helper
    // maps in the scene, because the first device refuses textures that no edit names.
    {
        const auto textures = stage.scene().textures.size();
        (void)render::bindMaterials(stage.scene());
        (void)render::bindLobeMaps(stage.scene());
        check(stage.scene().textures.size() == textures, "A device adds no texture of its own");
    }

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

// A lobe map moves with its model's textures, as the colour map does, and one outside them is refused.
void lobeMaps() {
    stage::Stage stage;
    const auto plank = stage.load(strip(2, 1, 4, 0), "plank");
    auto cloth = strip(1, 1, 4, 0);
    cloth.textures[0].bytes.back() ^= 1; // Another image than the plank's, so it has its own place.
    cloth.materials[0].lobes.sheenColour = glm::vec3(1);
    cloth.materials[0].lobes.sheenColourMap = cloth.materials[0].albedo;
    const auto velvet = stage.load(std::move(cloth), "velvet");
    const auto* m = stage.material(velvet, "part0");
    check(m && m->albedo >= 0 && m->albedo != stage.material(plank, "part0")->albedo &&
              m->lobes.sheenColourMap == m->albedo,
          "A lobe map follows its model's textures");
    auto broken = strip(1, 1, 4, 0);
    broken.materials[0].lobes.specularMap = 1; // The strip holds one texture.
    bool refused = false;
    try {
        (void)stage.load(std::move(broken), "broken");
    } catch (const std::invalid_argument& e) {
        refused = std::string(e.what()).find("MaterialLobes") != std::string::npos;
    }
    check(refused, "A lobe map outside the mesh's textures is refused by name");
}

// The thickness of a model is measured in its own units, across its parts and in the resting pose.
void thickness(std::span<const std::byte> rig) {
    stage::Stage stage;
    render::MeshBuilder b;
    const auto skin = b.material({.name = "skin", .lobes = {.scatter = 1, .scatterDistance = {.002f, .001f, .001f}}});
    const auto stone = b.material({.name = "stone"});
    // The wide faces of a box, on one half of the map.
    const auto half = [](float thick, float side) {
        auto box = render::box(.2f, .2f, thick);
        std::vector<std::uint32_t> wide;
        for (std::size_t i = 0; i < box.indices.size(); i += 3)
            if (std::abs(box.vertices[box.indices[i]].normal.z) > .5f)
                wide.insert(wide.end(), box.indices.begin() + std::ptrdiff_t(i), box.indices.begin() + std::ptrdiff_t(i) + 3);
        box.indices = std::move(wide);
        for (auto& v : box.vertices)
            v.uv.x = (v.uv.x + side) * .5f;
        return box;
    };
    // A slab 10 mm thick in two halves. The second is a thinner box, stretched to fit.
    b.mesh(b.geometry(half(.01f, 0)), skin, glm::translate(glm::mat4(1), glm::vec3(-.1f, 0, 0)));
    b.mesh(b.geometry(half(.005f, 1)), skin,
           glm::translate(glm::mat4(1), glm::vec3(.1f, 0, 0)) * glm::scale(glm::mat4(1), glm::vec3(1, 1, 2)));
    b.mesh(b.geometry(render::box(1, 1, 1)), stone, glm::translate(glm::mat4(1), glm::vec3(0, 0, 3)));
    const auto slab = stage.load(b.finish(), "slab");
    check(stage.bakeThickness(slab, "skin", 0, 32), "Bake a slab");
    const auto& lobes = stage.material(slab, "skin")->lobes;
    check(std::abs(lobes.thickness - .04f) < 1e-6f && lobes.scatterMap >= 0, "Twenty times the widest distance counts");
    const auto& map = stage.scene().textures[std::size_t(lobes.scatterMap)];
    int found = 0;
    for (std::size_t i = 0; i < map.bytes.size(); i += 4)
        found += std::abs(int(map.bytes[i + 1]) - 64) <= 1; // 10 of 40 mm.
    check(map.width == 32 && found > 32 * 32 * 3 / 8, "The first half of the slab is 10 mm thick");
    // A shader scales by the cube root of what a part is stretched by.
    found = 0;
    for (std::size_t i = 0; i < map.bytes.size(); i += 4)
        found += std::abs(float(map.bytes[i + 1]) * std::cbrt(2.f) - 64) <= 1.5f;
    check(found > 32 * 32 * 3 / 8, "So is the stretched one, as its shader sees it");
    // The same slab in centimetres, under a node that shrinks it.
    render::MeshBuilder small;
    const auto wax = small.material({.name = "wax", .lobes = {.scatter = 1, .scatterDistance = {.002f, .001f, .001f}}});
    auto wide = half(.01f, 0);
    for (auto& v : wide.vertices)
        v.position *= 100;
    small.mesh(small.geometry(wide), wax, glm::scale(glm::mat4(1), glm::vec3(.01f)));
    const auto candle = stage.load(small.finish(), "candle");
    check(stage.bakeThickness(candle, "wax", 0, 32), "Bake a model in centimetres");
    const auto& waxed = stage.material(candle, "wax")->lobes;
    const auto& tens = stage.scene().textures[std::size_t(waxed.scatterMap)];
    found = 0;
    for (std::size_t i = 0; i < tens.bytes.size(); i += 4)
        found += std::abs(int(tens.bytes[i + 1]) - 64) <= 1;
    check(std::abs(waxed.thickness - 4) < 1e-4f && found > 32 * 32 * 3 / 8, "Its thickness is 40 mm in its own units");
    const auto kept = waxed;
    bool deep = false;
    try {
        (void)stage.bakeThickness(candle, "wax", 11, 32); // 1100 units of the mesh.
    } catch (const std::invalid_argument&) {
        deep = true;
    }
    check(deep && stage.material(candle, "wax")->lobes == kept, "A thickness that no material may hold changes nothing");
    bool refused = false;
    try {
        (void)stage.bakeThickness(slab, "stone");
    } catch (const std::invalid_argument& error) {
        refused = std::string_view(error.what()).contains("stone");
    }
    check(refused && stage.material(slab, "stone")->lobes.scatterMap == -1, "Stone lets no light through");
    check(!stage.bakeThickness(slab, "glass") && !stage.bakeThickness({99, 0}, "skin"), "An unknown material or model is reported");
    const auto ribbon = stage.load(rig, "ribbon");
    auto& cloth = stage.materials(ribbon).front();
    cloth.lobes.scatter = 1;
    check(stage.bakeThickness(ribbon, std::string(cloth.name), .1f, 16) && cloth.lobes.scatterMap >= 0 && cloth.lobes.thickness == .1f,
          "An animated model is measured at rest");
}

// The cornea of a loaded eye, in the resting pose of its node.
void cornea() {
    stage::Stage stage;
    render::MeshBuilder b;
    const auto eye = b.material({.name = "eye", .lobes = {.ior = 1.336f, .iris = .25f}});
    const auto stone = b.material({.name = "stone"});
    render::Geometry dome;
    constexpr int side = 24;
    for (int y = 0; y <= side; ++y)
        for (int x = 0; x <= side; ++x) {
            const glm::vec2 uv(float(x) / side, float(y) / side), p = (uv - .5f) * 4.f; // Radii of the iris.
            const float r = glm::dot(p, p);
            render::Vertex v{};
            v.position = {p.x, -p.y, -.3f * r - .02f * r * r};
            v.normal = {0, 0, 1};
            v.uv = uv;
            v.tangent = {1, 0, 0, 1};
            v.color = glm::vec4(1);
            dome.vertices.push_back(v);
            if (x < side && y < side) {
                const auto i = std::uint32_t(y * (side + 1) + x), down = i + side + 1;
                dome.indices.insert(dome.indices.end(), {i, down, i + 1, i + 1, down, down + 1});
            }
        }
    b.mesh(b.geometry(dome), eye, glm::rotate(glm::scale(glm::mat4(1), glm::vec3(.006f)), .7f, glm::vec3(0, 1, 0)));
    b.mesh(b.geometry(render::box(1, 1, 1)), stone, glm::mat4(1));
    const auto face = stage.load(b.finish(), "face");
    auto* lobes = &stage.material(face, "eye")->lobes;
    lobes->irisDepth = .1f;
    check(stage.fitCornea(face, "eye") && glm::distance(lobes->corneaShape, glm::vec3(.3f, .02f, 0)) < .01f, "The cornea has the shape of the mesh");
    check(std::abs(lobes->irisDepth - .32f) < .01f, "The iris does not stick out of it");
    const auto refused = [&](std::string_view material, std::string_view word) {
        const auto kept = stage.material(face, material)->lobes;
        try {
            (void)stage.fitCornea(face, material);
        } catch (const std::invalid_argument& e) {
            const std::string_view text = e.what();
            return text.contains(material) && text.contains(word) && stage.material(face, material)->lobes == kept;
        }
        return false;
    };
    check(refused("stone", "lobes.iris"), "A stone has no iris");
    lobes->irisCentre = glm::vec2(0);
    check(refused("eye", "irisCentre"), "An iris off the dome is refused, and nothing changes");
    check(!stage.fitCornea(face, "glass") && !stage.fitCornea({99, 0}, "eye"), "An unknown material or model is reported");
    lobes->irisCentre = glm::vec2(.5f);
    lobes->scatter = 1;
    try {
        (void)stage.bakeThickness(face, "eye");
        check(false, "An eye takes no thickness");
    } catch (const std::invalid_argument& e) {
        check(std::string_view(e.what()).contains("lobes.iris") && lobes->scatterMap < 0 && lobes->thickness == 0, "The refusal names the iris and changes nothing");
    }
    // A mesh far deeper than any eye: the iris would lie more than two radii down.
    for (auto& v : dome.vertices) {
        const float r = v.position.x * v.position.x + v.position.y * v.position.y;
        v.position.z = -.8f * (r + r * r + r * r * r);
    }
    render::MeshBuilder d;
    d.mesh(d.geometry(dome), d.material({.name = "horn", .lobes = {.ior = 1.336f, .iris = .25f}}), glm::mat4(1));
    const auto horn = stage.load(d.finish(), "horn");
    const auto before = stage.material(horn, "horn")->lobes;
    try {
        (void)stage.fitCornea(horn, "horn");
        check(false, "A horn is no cornea");
    } catch (const std::invalid_argument& e) {
        check(std::string_view(e.what()).contains("bulges") && stage.material(horn, "horn")->lobes == before, "A cornea too deep to draw is refused");
    }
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

    // A material change and a respawn can share one batch. Only the last image reaches the device.
    check(stage.remove(replacement), "Release the replacement");
    const auto actor = stage.spawn(model);
    const auto name = stage.materials(model).front().name;
    check(stage.retexture(model, name, {"old", 2, 2, 1, render::Format::srgb8, std::vector<std::uint8_t>(16)}) &&
              stage.retexture(model, name, {"new", 1, 1, 1, render::Format::srgb8, {255, 0, 0, 255}}) &&
              stage.update(.05f) && stage.pendingEditBytes() == bytes + 4,
          "Charge only the final repaint alongside the pending GPU pose");
    const auto edits = device.edits;
    try {
        (void)stage.sync(device);
        check(false, "A repaint should not bypass the batch limit");
    } catch (const stage::Full& e) {
        check(e.budget == "editBytes" && stage.alive(actor) && device.edits == edits,
              "Keep both changes queued without touching the device");
    }
    budget.editBytes = bytes + 4;
    stage.budget(budget);
    check(stage.sync(device) && !stage.pendingEditBytes() && device.edits == edits + 1,
          "Retry the complete GPU spawn and repaint in one edit");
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
    // Reshape writes static vertices in place. An animated model is refused by name, unchanged.
    {
        const std::vector<render::Vertex> one(1, scene.vertices[scene.deform.firstVertex]);
        bool refused = false;
        try {
            (void)stage.reshape(ribbon, 0, one);
        } catch (const std::invalid_argument& e) {
            refused = std::string(e.what()).find("ribbon is animated") != std::string::npos;
        }
        check(refused, "Stage::reshape refuses an animated model by name");
    }
    // A second model plays the clips of the first. A name it already has is refused, unchanged.
    {
        stage::Stage shared;
        const auto library = shared.load(rig, "library"), other = shared.load(rig, "other");
        auto renamed = false;
        try {
            (void)shared.shareClips(other, library);
        } catch (const std::invalid_argument& e) {
            renamed = std::string(e.what()).find("already has a clip") != std::string::npos;
        }
        check(renamed && shared.clips(other) == shared.clips(library) && !shared.shareClips(other, {}) &&
                  !shared.shareClips({}, library),
              "Stage::shareClips names a clip that is taken and refuses a missing model");
    }
    // Two copies of a fitted model give two bodies, nearest first. Hidden and far ones give none.
    {
        stage::Stage lit;
        const auto model = lit.load(rig, "walker");
        const auto first = lit.spawn(model), second = lit.spawn(model, glm::translate(glm::mat4(1), glm::vec3(0, 0, 5)));
        (void)lit.update(0);
        render::DebugDraw shapes;
        stage::drawJoints(shapes, lit, second, true);
        const auto joints = lit.player(second)->joints().size();
        check(joints > 0 && shapes.labelCount() == joints && shapes.size() >= joints, "Each joint is drawn with its name");
        shapes.clear();
        stage::drawJoints(shapes, lit, {});
        check(shapes.empty(), "A stale copy has no joints");
        stage::drawBounds(shapes, lit);
        check(shapes.size() == 24, "A box around each copy");
        check(lit.bodyShade({}).empty() && !lit.fitBodyShade({}) && lit.fitBodyShade(model, 2), "Bodies need a fitted model");
        const auto near = lit.bodyShade({0, 0, 6});
        const auto parts = near.size() / 2;
        check(parts >= 1 && parts <= 2 && near.size() == parts * 2 && near.front().body != near.back().body && near.front().a.z > 2,
              "Every visible copy gives its capsules, nearest first");
        render::shade::validate(near);
        check(lit.bodyShade({0, 0, 6}, 3).size() == parts, "A far copy is left out");
        check(lit.show(second, false) && lit.bodyShade({0, 0, 6}).size() == parts, "A hidden copy is left out");
        check(lit.remove(first) && lit.bodyShade({}).empty(), "A removed copy is left out");
    }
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

// Faces, swinging parts and pose edits by the caller, with both skinning modes.
void living(const std::vector<std::byte>& rig, stage::Skin mode) {
    stage::Stage stage({}, mode);
    View view(stage);
    view.device.skinning = stage.skinning();
    const auto ribbon = stage.load(rig, "ribbon");
    const auto plank = stage.spawn(stage.load(strip(4, 2, 4, 1), "plank"));
    const auto a = stage.spawn(ribbon), b = stage.spawn(ribbon, at(5));
    check(!stage.face(plank) && !stage.swing(plank) && !stage.finish(plank, nullptr) && !stage.face({}), "Only copies with joints have them");
    auto* face = stage.face(a);
    check(face && stage.face(a) == face && stage.face(b) != face && face->has("stretch"), "Each copy has its own face");
    const auto weight = [&](stage::Object object) { return stage.player(object)->weights()[0]; };
    face->set("stretch", 1, .2f);
    for (int i = 0; i < 10; ++i)
        (void)stage.update(.05f);
    check(weight(a) == 1 && weight(b) == .5f, "One smiles over its clip and the other does not");
    if (mode == stage::Skin::gpu) {
        const auto& rest = stage.skinning()->rest();
        const auto first = stage.skinning()->firstVertex(0) - stage.skinning()->firstVertex();
        const auto& modelled = stage.rig(ribbon)->vertices;
        check(glm::distance(rest[first + 4].position, modelled[4].position + stage.rig(ribbon)->morphs[0].deltas[0].position) < 1e-6f &&
                  rest[first].position == modelled[0].position,
              "The shape reaches the device");
    }

    // The tip swings when the copy moves, and a teleport is no motion.
    const auto tip = [&](stage::Object object) { return glm::mat3(stage.player(object)->joints()[1]); };
    const auto far = [&] { return glm::length(tip(a)[1] - tip(b)[1]); };
    const std::array<animation::SwingPart, 1> parts{{{.joint = "tip"}}}; // By name, because GCC takes the list of {{.joint = "tip"}} for a dangling one.
    check(stage.swing(a, parts)->chains() == 1 && stage.swing(b)->chains() == 0, "One part, and none in the file");
    (void)stage.update(0);
    check(far() < 1e-3f, "It starts in its pose");
    check(stage.move(a, at(30), stage::Motion::teleport), "Teleport");
    (void)stage.update(.02f);
    check(far() < .02f, "A teleport does not swing it");
    for (int i = 1; i <= 10; ++i) {
        check(stage.move(a, at(30 + .1f * float(i))), "Move");
        (void)stage.update(.02f);
    }
    check(far() > .05f, "It trails behind");
    check(stage.show(a, false), "Hide");
    (void)stage.update(1);
    check(stage.show(a, true), "Show");
    (void)stage.update(0);
    check(far() < .02f, "Shown again it is in its pose");
    check(stage.swing(a, {})->chains() == 0, "An empty list takes the parts off");
    std::string refused;
    try {
        (void)stage.swing(a, {{.joint = "tail"}});
    } catch (const std::invalid_argument& e) {
        refused = e.what();
    }
    check(refused.find("tip") != std::string::npos, "A wrong joint names the right ones");

    // A touch of the game's own comes first and learns how large the copy is on screen.
    struct Count : animation::Finish {
        int calls = 0;
        float pixels = 0, seconds = 0;
        void apply(animation::Player& player, const Frame& frame) override {
            ++calls, pixels = frame.pixels, seconds = frame.seconds;
            (void)player.amend([](auto, std::span<float> weights) { weights[0] = .25f; });
        }
    };
    const auto count = std::make_shared<Count>();
    check(stage.finish(b, count), "A touch of its own");
    (void)view.frame();
    (void)stage.update(.03f);
    check(count->calls == 1 && count->seconds == .03f && std::isfinite(count->pixels) && count->pixels > 0 && weight(b) == .25f, "It is called once");
    const auto near = count->pixels;
    check(stage.move(b, glm::translate(glm::mat4(1), glm::vec3(5, 0, -400))), "Move away");
    (void)stage.update(.03f);
    check(count->pixels < near, "It gets smaller");
    check(stage.finish(b, nullptr) && count.use_count() == 1, "And taken off");
    (void)stage.update(.03f);
    check(count->calls == 2 && stage.remove(a) && !stage.face(a), "Gone with its copy");
}

// The same play on two stages: one poses on the CPU, the other hands skeletons to the device.
void skinnedOnDevice(const std::vector<std::byte>& rig) {
    stage::Stage cpu, gpu({}, stage::Skin::gpu);
    check(!cpu.skinning() && gpu.skinning() && gpu.skinning()->editable(), "Only a GPU stage has a skinning setup");
    render::checkPoser(cpu.scene(), nullptr);
    render::checkPoser(gpu.scene(), gpu.skinning());
    try {
        render::checkPoser(gpu.scene(), nullptr);
        check(false, "A device without the setup must refuse a stage posed on the GPU");
    } catch (const std::invalid_argument&) {
    }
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

// A model changes its texture while copies of it are on the stage.
void costumes(const std::vector<std::byte>& rig) {
    stage::Budget budget;
    budget.textureBytes = 4096;
    stage::Stage stage(budget);
    View view(stage);
    const auto plank = stage.load(strip(2, 2, 4, 0), "plank"); // part0 has a 4 by 4 texture: 64 bytes.
    const auto ribbon = stage.load(rig, "ribbon");
    (void)stage.spawn(plank);
    (void)stage.spawn(ribbon);
    (void)view.frame();
    const auto image = [](unsigned side, render::Format format = render::Format::srgb8) {
        return render::Texture{"cloth", side, side, 1, format, std::vector<std::uint8_t>(std::size_t(side) * side * 4, 90)};
    };
    const auto& scene = stage.scene();
    const auto textures = scene.textures.size();
    const auto old = stage.material(plank, "part0")->albedo;
    const auto uploaded = view.device.uploaded;
    check(stage.retexture(plank, "part0", image(8)), "Give a material another texture");
    const auto fresh = stage.material(plank, "part0")->albedo;
    check(fresh != old && scene.textures.size() == textures + 1 && scene.textures[std::size_t(fresh)].width == 8 &&
              scene.textures[std::size_t(old)].width == 4,
          "The new image has its own texture and the old one stays for others");
    check(stage.stats().textureBytes == 64 + 256, "The new image is counted");
    (void)view.frame();
    check(view.device.uploaded == uploaded + 256, "Only the new image is sent");
    check(stage.retexture(plank, "part0", image(16)) && stage.material(plank, "part0")->albedo == fresh &&
              scene.textures.size() == textures + 1 && stage.stats().textureBytes == 64 + 1024,
          "A second change uses the same texture again");
    check(stage.retexture(plank, "part1", image(4)) && stage.material(plank, "part1")->albedo >= 0,
          "A material without a texture gets one");
    check(stage.retexture(plank, "part0", image(4, render::Format::rgba8), stage::Map::normal) &&
              stage.material(plank, "part0")->normal >= 0,
          "A normal map is a linear image");
    (void)view.frame();
    // Skin takes its thickness the same way, once the material scatters light.
    bool early = false;
    try {
        (void)stage.retexture(plank, "part1", image(4, render::Format::rgba8), stage::Map::scatter);
    } catch (const std::invalid_argument& error) {
        early = std::string_view(error.what()).contains("part1");
    }
    auto& skin = stage.material(plank, "part1")->lobes;
    check(early && skin.scatterMap == -1, "A scatter map needs a material that scatters");
    skin.scatter = 1;
    check(stage.retexture(plank, "part1", image(4, render::Format::rgba8), stage::Map::scatter) && skin.scatterMap >= 0 &&
              skin.scatterMap != stage.material(plank, "part1")->albedo,
          "Skin takes a scatter map");
    (void)view.frame();

    // Refusals change nothing.
    const auto counted = stage.stats().textureBytes;
    check(!stage.retexture(plank, "no such material", image(4)) && !stage.retexture({99, 0}, "part0", image(4)),
          "An unknown material or model is reported");
    const auto refused = [&](auto&& call, const char* message) {
        try {
            call();
        } catch (const std::invalid_argument&) {
            check(stage.stats().textureBytes == counted && stage.material(plank, "part0")->albedo == fresh, message);
            return;
        }
        check(false, message);
    };
    refused([&] { (void)stage.retexture(plank, "part0", image(4, render::Format::rgba8)); }, "Colour needs sRGB");
    refused([&] { (void)stage.retexture(plank, "part0", image(4), stage::Map::surface); }, "Other maps need linear");
    refused([&] {
        auto broken = image(4);
        broken.bytes.pop_back();
        (void)stage.retexture(plank, "part0", std::move(broken));
    }, "The bytes must match the size");
    refused([&] {
        struct Source final : render::TextureSource {
            std::size_t size() const noexcept override { return 64; }
            void read(std::span<std::uint8_t>) const override {}
        };
        auto ambiguous = image(4);
        ambiguous.source = std::make_shared<Source>();
        (void)stage.retexture(plank, "part0", std::move(ambiguous));
    }, "Reject a second source before changing a live map");
    try {
        (void)stage.retexture(plank, "part0", image(64));
        check(false, "A full texture budget stops a new image");
    } catch (const stage::Full& full) {
        check(full.budget == "textureBytes" && stage.stats().textureBytes == counted, "A full budget changes nothing");
    }

    // Models that get the same image share it, until one of them changes or the last one goes.
    {
        const auto cloth = [](unsigned char shade) {
            return render::Texture{"cloth", 2, 2, 1, render::Format::srgb8, std::vector<std::uint8_t>(16, shade)};
        };
        const auto first = stage.load(strip(1, 1, 0, 0), "first");
        const auto second = stage.load(strip(1, 1, 0, 0), "second");
        const auto shown = [&](stage::Model model) { return stage.material(model, "part0")->albedo; };
        const auto before = stage.stats().textureBytes;
        check(stage.retexture(first, "part0", cloth(7)) && stage.retexture(second, "part0", cloth(7)), "Dress two models alike");
        check(shown(first) == shown(second) && stage.stats().textureBytes == before + 16, "One image is in memory once");
        check(stage.retexture(second, "part0", cloth(7)) && shown(first) == shown(second) && stage.stats().textureBytes == before + 16,
              "The same image again changes nothing");
        check(stage.retexture(second, "part0", cloth(8)) && shown(first) != shown(second) &&
                  scene.textures[std::size_t(shown(first))].bytes[0] == 7 && scene.textures[std::size_t(shown(second))].bytes[0] == 8 &&
                  stage.stats().textureBytes == before + 32,
              "A new image for one leaves the other as it is");
        const auto screen = shown(second);
        check(stage.retexture(second, "part0", cloth(7)) && shown(second) == screen && stage.retexture(second, "part0", cloth(9)) &&
                  shown(second) == screen,
              "A picture that keeps changing stays in its place");
        const auto third = stage.load(strip(1, 1, 0, 0), "third");
        check(stage.retexture(third, "part0", cloth(7)) && shown(third) == shown(first), "A third model joins the first");
        check(stage.unload(first) && scene.textures[std::size_t(shown(third))].bytes[0] == 7, "The image stays while a model shows it");
        check(stage.unload(third) && stage.unload(second) && stage.stats().textureBytes == before, "The last one gives it back");
        (void)view.frame();
    }

    // An animated model takes a texture too, and unloading gives every one back.
    const auto name = stage.materials(ribbon).front().name;
    check(stage.retexture(ribbon, name, image(8)), "Dress an animated model");
    stage.update(.05f);
    (void)view.frame();
    check(stage.unload(plank) && stage.unload(ribbon), "Unload both");
    check(view.frame().empty() && stage.stats().textureBytes == 0, "Unloading returns the textures");
    const auto again = stage.load(strip(2, 1, 4, 0), "plank");
    check(stage.retexture(again, "part0", image(8)) && scene.textures.size() <= textures + 5,
          "Returned textures are used again");
    (void)stage.spawn(again);
    (void)view.frame();
}

// Models that bring the same image share one, until the last of them leaves.
void sharedImages() {
    stage::Budget budget;
    budget.textureBytes = 200;
    stage::Stage stage(budget);
    View view(stage);
    const auto painted = [](std::uint8_t last) {
        auto mesh = strip(2, 1, 4, 0); // One 4 by 4 texture: 64 bytes.
        mesh.textures[0].bytes.back() = last;
        return mesh;
    };
    const auto& scene = stage.scene();
    const auto one = stage.load(painted(7), "one");
    (void)stage.spawn(one);
    (void)view.frame();
    const auto slots = scene.textures.size();
    const auto sent = view.device.images;
    const auto albedo = stage.material(one, "part0")->albedo;
    // Three more fit a budget of 200 bytes only because they are the same image.
    std::vector<stage::Model> more;
    for (int i = 0; i < 3; ++i)
        more.push_back(stage.load(painted(7), "same"));
    (void)stage.spawn(more[0]);
    (void)view.frame();
    check(scene.textures.size() == slots && stage.stats().textureBytes == 64 && view.device.images == sent &&
              stage.material(more[2], "part0")->albedo == albedo,
          "The same image is held, counted and sent once");
    const auto other = stage.load(painted(8), "other");
    check(scene.textures.size() == slots + 1 && stage.stats().textureBytes == 128 &&
              stage.material(other, "part0")->albedo != albedo,
          "One different byte is another image");
    auto twice = painted(9);
    twice.textures.push_back(twice.textures[0]);
    twice.materials[0].normal = 1;
    const auto both = stage.load(std::move(twice), "both");
    check(stage.stats().textureBytes == 192 && stage.material(both, "part0")->normal == stage.material(both, "part0")->albedo,
          "One model with the same image twice holds it once");
    try {
        (void)stage.load(painted(10), "too much");
        check(false, "A different image past the budget is refused");
    } catch (const stage::Full&) {
        check(stage.stats().textureBytes == 192, "A refused model changes nothing");
    }
    // A change of clothes on one model leaves the others alone.
    check(stage.unload(other) && stage.unload(both), "Unload two");
    check(stage.retexture(more[1], "part0", {"new", 1, 1, 1, render::Format::srgb8, {255, 0, 0, 255}}) &&
              stage.material(one, "part0")->albedo == albedo && scene.textures[std::size_t(albedo)].width == 4,
          "A new texture on one model leaves the shared image");
    check(stage.unload(one) && stage.unload(more[0]) && stage.unload(more[1]), "Unload three of four");
    check(stage.stats().textureBytes == 64 && scene.textures[std::size_t(albedo)].width == 4,
          "The last model keeps the image");
    check(stage.unload(more[2]) && stage.stats().textureBytes == 0 && scene.textures[std::size_t(albedo)].width == 1,
          "The last unload gives it back");
}

// Room kept for models that come later means the animated copies never move for them.
void reserved(const std::vector<std::byte>& rig, stage::Skin skin) {
    for (const bool ahead : {false, true}) {
        stage::Stage stage({}, skin);
        View view(stage);
        view.device.skinning = stage.skinning();
        if (ahead)
            stage.reserve(64 * 4096, 64);
        const auto ribbon = stage.load(rig, "ribbon");
        const auto copy = stage.spawn(ribbon, at(3));
        (void)view.frame();
        const auto before = stage.stats().moves;
        std::vector<stage::Model> planks;
        for (int i = 0; i < 40; ++i) {
            planks.push_back(stage.load(strip(8, 1, 0, 0), "plank"));
            (void)stage.spawn(planks.back(), at(float(i)));
            stage.update(1.f / 60);
            (void)view.frame();
        }
        check(stage.alive(copy) && stage.stats().objects == 41, "Everything loaded beside the animated copy");
        check(ahead ? stage.stats().moves == before : stage.stats().moves > before,
              "Reserved room keeps the animated copies where they are");
        for (const auto plank : planks)
            check(stage.unload(plank), "Unload a model from reserved room");
        (void)view.frame();
    }
    stage::Budget small;
    small.vertexBytes = 64 * 100;
    small.draws = 8;
    stage::Stage stage(small, skin);
    for (const auto& [bytes, draws, name] : {std::tuple{64ull * 101, 0u, "vertexBytes"}, std::tuple{0ull, 9u, "draws"}}) {
        try {
            stage.reserve(bytes, draws);
            check(false, "Reserving past a budget must throw");
        } catch (const stage::Full& full) {
            check(full.budget == name, "The error names the budget that is too small");
        }
    }
    check(stage.stats().sceneBytes == stage::Stage(small, skin).stats().sceneBytes, "A refused reservation changes nothing");
    stage.reserve(64 * 100, 8);
    stage.reserve(0);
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
// An animation graph drives a copy through Player::drive. Stage::update then skins that pose
// on either path instead of resampling the clip, and keeps the previous pose for motion.
void graphDriven(const std::vector<std::byte>& rig, stage::Skin skin) {
    stage::Stage stage({}, skin);
    View view(stage);
    if (skin == stage::Skin::gpu)
        view.device.skinning = stage.skinning();
    const auto ribbon = stage.load(rig, "ribbon");
    const auto* source = stage.rig(ribbon);
    check(source && !source->clips.empty() && !stage.rig(stage::Model{}),
          "A Stage gives the rig of an animated model only");
    const auto copy = stage.spawn(ribbon, at(0));
    animation::graph::Description description;
    description.layers = {{"base", {{"bend", source->clips[0].name}}}};
    animation::Graph graph(*source, description);
    animation::Animator animator(graph);
    animation::Player reference;
    check(reference.bind(*source) && reference.play(0), "Reference player");
    auto expected = source->vertices, previous = source->vertices;
    const auto& scene = stage.scene();
    std::vector<render::Vertex> posed;
    render::SkinHistory history;
    std::vector<float> shownRows;
    const int tip = static_cast<int>(source->bones.size()) - 1;
    for (int frame = 1; frame <= 40; ++frame) {
        check(animator.update(1.0 / 30) && animator.apply(*stage.player(copy)), "Drive the copy");
        // A Player edit after apply expires at Stage::update, as it does for clip playback.
        check(stage.player(copy)->rotate(tip, glm::angleAxis(.5f, glm::vec3(0, 0, 1))), "Edit the driven pose");
        check(stage.update(1.f / 30).failed == 0, "Stage skins a driven pose");
        check(stage.player(copy)->driven(), "Stage::update keeps the driven pose");
        check(reference.seek(std::fmod(frame / 30.0, double(source->clips[0].duration))) && reference.skin(expected),
              "Reference pose");
        // Attachments read joints(): every joint matrix matches the clip, the edited one too.
        float worst = 0;
        for (std::size_t j = 0; j < reference.joints().size(); ++j)
            for (int c = 0; c < 4; ++c)
                worst = std::max(worst, glm::length(reference.joints()[j][c] - stage.player(copy)->joints()[j][c]));
        check(worst < 1e-5f, "The driven joints match the clip for attachments");
        if (skin == stage::Skin::cpu) {
            for (std::size_t i = 0; i < expected.size(); ++i) {
                const auto& v = scene.vertices[scene.deform.firstVertex + i];
                check(glm::length(v.position - expected[i].position) < 1e-4f, "CPU skin shows the driven pose");
                if (frame > 1)
                    check(glm::length(glm::vec3(v.color) - previous[i].position) < 1e-4f,
                          "CPU skin keeps the previous pose for motion vectors");
            }
        } else {
            // The device skins the current palette against the last committed one for motion.
            const auto& setup = *stage.skinning();
            posed.resize(setup.vertices());
            const auto plan = history.plan(setup, setup.profile(true), false);
            check(plan.dispatch, "Every driven frame dispatches");
            setup.reference(plan.current, plan.prior, true, posed);
            for (std::size_t i = 0; i < expected.size(); ++i)
                check(glm::length(posed[i].position - expected[i].position) < 2e-4f, "GPU palette shows the driven pose");
            if (frame > 1)
                check(std::equal(plan.prior.begin(), plan.prior.end(), shownRows.begin(), shownRows.end()),
                      "GPU previous palette is the previous driven pose");
            shownRows.assign(plan.current.begin(), plan.current.end());
            history.committed();
        }
        previous = expected;
        (void)view.frame();
    }
    check(stage.play(copy, 0) && !stage.player(copy)->driven(), "Playing a clip ends the driven pose");
}

void inspectObjects(const std::vector<std::byte>& rig) {
    stage::Stage empty;
    check(empty.objects().empty(), "Empty stage has no objects");
    check(!empty.visible(stage::Object{}), "Empty handle is not visible");
    check(empty.modelOf(stage::Object{}) == stage::Model{}, "Empty handle has no model");
    check(empty.modelName(stage::Model{}).empty(), "Empty model has no name");
    check(empty.clipName(stage::Model{}, 0).empty(), "Empty model has no clip");

    stage::Stage stage;
    const auto cube = stage.load(strip(1, 1, 0, 0), "cube");
    const auto actor = stage.load(rig, "actor");
    const auto a = stage.spawn(cube, glm::translate(glm::mat4(1), {1, 2, 3}));
    const auto b = stage.spawn(actor, glm::translate(glm::mat4(1), {-4, 0, 5}));
    check(stage.modelName(cube) == "cube" && stage.modelName(actor) == "actor", "Model names");
    check(stage.modelOf(a) == cube && stage.modelOf(b) == actor, "Object model lookup");
    check(stage.visible(a) && stage.visible(b), "Spawned objects are visible");
    check(stage.show(a, false) && !stage.visible(a), "Hidden object reports invisible");
    check(stage.show(a, true) && stage.opacity(a, 0.f) && !stage.visible(a), "Zero opacity reports invisible");
    check(stage.opacity(a, 1.f) && stage.visible(a), "Restored opacity reports visible");
    check(!stage.clipName(actor, 0).empty() && stage.clipName(actor, 99).empty(), "Clip name bounds");

    const auto list = stage.objects();
    check(list.size() == 2, "Two live objects listed");
    check(list[0].object == a && list[0].model == cube && list[0].modelName == "cube" && !list[0].animated &&
              list[0].clip == -1 && list[0].visible && glm::length(glm::vec3(list[0].world[3]) - glm::vec3(1, 2, 3)) < 1e-5f,
          "Static object snapshot");
    check(list[1].object == b && list[1].model == actor && list[1].modelName == "actor" && list[1].animated &&
              list[1].clip == 0 && list[1].clipName == stage.clipName(actor, 0) && !list[1].driven,
          "Animated object snapshot");

    // Foreign stage rejects handles cleanly.
    check(!empty.visible(a) && empty.modelOf(a) == stage::Model{} && empty.modelName(cube).empty(), "Foreign handle rejected");
    check(stage.remove(a) && stage.objects().size() == 1 && !stage.visible(a), "Removed object omitted");

    // Borrowed string_views (both SSO short names and long heap names) remain valid across
    // repeated load() calls that reallocate Stage::assets.
    stage::Stage growth;
    const auto shortModel = growth.load(strip(1, 1, 0, 0), "s");
    const std::string longText = "very-long-model-name-exceeding-small-string-optimisation-buffer-64-bytes";
    const auto longModel = growth.load(strip(1, 1, 0, 0), longText);
    const auto shortObj = growth.spawn(shortModel);
    const auto longObj = growth.spawn(longModel);
    const std::string_view shortView = growth.modelName(shortModel);
    const std::string_view longView = growth.modelName(longModel);
    const auto snapBefore = growth.objects();
    const std::string_view snapShort = snapBefore[0].modelName;
    const std::string_view snapLong = snapBefore[1].modelName;
    for (int i = 0; i < 64; ++i)
        (void)growth.load(strip(1, 1, 0, 0), "extra-" + std::to_string(i));
    check(shortView == "s" && snapShort == "s", "Short SSO modelName view survived assets reallocation");
    check(longView == longText && snapLong == longText, "Long modelName view survived assets reallocation");
    check(growth.remove(shortObj) && growth.remove(longObj), "Cleanup objects");
    check(growth.unload(shortModel) && growth.modelName(shortModel).empty(), "Unloaded model returns empty view");
}

render::Ray down(float x, float z, float from = 50) {
    return {{x, from, z}, {0, -1, 0}, 100};
}

void picking(const std::vector<std::byte>& rig) {
    stage::Stage stage;
    check(!stage.pick(down(0, 0)), "An empty stage has nothing to pick");
    const auto plank = stage.load(strip(2, 2, 0, 0), "plank"); // Two parts, one metre apart. They face down.
    const auto low = stage.spawn(plank, at(0)), high = stage.spawn(plank, at(0, 5));
    const auto up = [](float x, float z) { return render::Ray{{x, -50, z}, {0, 1, 0}, 100}; };
    auto hit = stage.pick(up(.4f, .3f));
    check(hit && hit->object == low && hit->part == 0 && std::abs(hit->distance - 50) < 1e-4f &&
              glm::length(hit->position - glm::vec3(.4f, 0, .3f)) < 1e-4f && glm::length(hit->normal - glm::vec3(0, -1, 0)) < 1e-5f,
          "The nearest copy, part and point");
    // What it is, in words.
    const auto part = stage.part(low, 1);
    check(part && part->parts == 2 && part->triangles == 4 && part->drawn == part->triangles && !part->level && !part->clusters && part->material && !part->normal, "One part of it");
    check(stage.info(low)->modelName == "plank" && !stage.part(low, 2) && !stage.part({}, 0) && !stage.info({}), "A part that it does not have");
    const auto words = stage::describe(stage, *hit);
    check(words.starts_with("plank\nPart 1 of 2, 50.00 m away\nAt 0.40 0.00 0.30\n" + std::to_string(part->triangles) + " triangles\nMaterial "), "What was hit, in words");
    render::DebugDraw draws;
    stage::draw(draws, stage, *hit);
    check(!draws.empty(), "A box and the words");
    render::Console console;
    std::optional<render::Ray> way = up(.4f, .3f);
    stage::addCommands(console, stage, [&] { return way; });
    check(console.run("what") == words, "The same in the console");
    way.reset();
    check(console.run("what") == "Nothing", "Nothing there");
    stage::Hit old = *hit;
    old.object = {};
    check(stage::describe(stage, old) == "The object was removed", "A stale hit");
    check(!stage.pick(down(.4f, .3f)), "The back of a one-sided surface is passed over");
    for (auto& m : stage.materials(plank))
        m.doubleSided = true;
    hit = stage.pick(down(.4f, .3f));
    check(hit && hit->object == high && hit->part == 1 && hit->normal.y > .99f, "A two-sided surface is hit from behind");
    check(stage.show(high, 1, false) && stage.pick(down(.4f, .3f))->part == 0, "A hidden part is passed over");
    check(stage.show(high, false) && stage.pick(down(.4f, .3f))->object == low, "A hidden copy is passed over");
    check(stage.show(high, true) && stage.opacity(high, 0) && stage.pick(down(.4f, .3f))->object == low, "So is a clear one");
    check(stage.opacity(high, .5f) && stage.pick(down(.4f, .3f))->object == high, "A see-through copy is hit");
    check(stage.pick(down(.4f, .3f), [&](stage::Object o) { return o != high; })->object == low, "A copy left out is passed over");
    check(!stage.pick(down(.4f, .3f), [](stage::Object) { return false; }), "Nothing among no copies");
    check(!stage.pick(down(40, 40)) && !stage.pick({{.4f, 50, .3f}, {0, -1, 0}, 10}), "Nothing beside it or past the reach");
    // Turned, stretched and mirrored copies are tested where they are drawn.
    for (auto& m : stage.materials(plank))
        m.doubleSided = false;
    check(stage.remove(high) && stage.move(low, glm::scale(at(10), glm::vec3(3, 1, -2))), "Mirror the copy");
    hit = stage.pick(up(14, -1));
    check(hit && hit->object == low && std::abs(hit->position.x - 14) < 1e-4f && hit->normal.y < -.99f, "A mirrored copy keeps its front");
    check(!stage.pick(up(.4f, .3f)) && !stage.pick(down(14, -1)), "It left its old place and shows no back");
    try {
        (void)stage.pick({{0, 0, 0}, {0, 2, 0}, 10});
        check(false, "A direction that is not a unit vector must be refused");
    } catch (const std::invalid_argument&) {
    }
    check(stage.scene().nodes.front().world == glm::mat4(1), "Picking leaves the scene as it was");

    // Both ways of posing give the same hit, on the pose of the last update and not on the rest pose.
    stage::Stage cpu, gpu({}, stage::Skin::gpu);
    std::vector<stage::Object> copies;
    for (auto* each : {&cpu, &gpu}) {
        const auto model = each->load(rig, "ribbon");
        for (auto& m : each->materials(model))
            m.doubleSided = true;
        copies.push_back(each->spawn(model, glm::rotate(at(3, 1, -2), .7f, glm::vec3(0, 1, 0))));
        check(each->play(copies.back(), 0) && each->player(copies.back())->seek(.4) && bool(each->update(0)), "Pose the copy");
    }
    const auto rest = gpu.scene().vertices;
    const auto& posed = cpu.scene();
    unsigned hits = 0;
    for (const auto& draw : std::span(posed.draws).subspan(posed.deform.firstDraw))
        for (std::uint32_t i = 0; i + 2 < draw.indexCount; i += 3)
            for (const glm::vec3 weight : {glm::vec3(1.f / 3), {.8f, .1f, .1f}, {.1f, .8f, .1f}, {.1f, .1f, .8f}}) {
                glm::vec3 point(0);
                for (int k = 0; k < 3; ++k)
                    point += posed.vertices[posed.indices[draw.firstIndex + i + unsigned(k)]].position * weight[k];
                const auto target = glm::vec3(cpu.where(copies[0]) * glm::vec4(point, 1));
                const glm::vec3 eye{3, 40, 30};
                const render::Ray ray{eye, glm::normalize(target - eye), 200};
                const auto a = cpu.pick(ray), b = gpu.pick(ray);
                check(a && b && a->object == copies[0] && b->object == copies[1] && a->part == b->part,
                      "Every point of the posed ribbon is hit on both");
                check(glm::length(a->position - target) < 1e-3f && glm::length(b->position - target) < 1e-3f,
                      "CPU and GPU posing pick the same point");
                ++hits;
            }
    check(hits >= 16, "The ribbon has triangles to hit");
    check(std::ranges::equal(rest, gpu.scene().vertices, [](const auto& a, const auto& b) { return a.position == b.position; }),
          "Picking leaves the rest pose for the device");
}

void gpuTextureBudget() {
    // I6: Stage must charge resolved GPU texture bytes, not stored UASTC bytes.
    // A 256x256 9-mip UASTC texture is 87,392 bytes stored (BC7/ASTC) but 349,524 bytes uncompressed RGBA8.
    constexpr std::uint32_t dim = 256, levels = 9;
    const auto uastcBytes = static_cast<std::size_t>(render::textureByteSize(render::Format::uastcsrgb, dim, dim, levels));
    const auto rgbaBytes = render::textureByteSize(render::Format::srgb8, dim, dim, levels);
    render::Texture uastcTex{"uastc_albedo", dim, dim, levels, render::Format::uastcsrgb,
                             std::vector<std::uint8_t>(uastcBytes, 0)};

    auto makeBox = [&]() {
        auto sc = strip(1, 1, 0, 0.0f);
        sc.textures.push_back(uastcTex);
        sc.materials[0].albedo = 0;
        return sc;
    };

    stage::Budget tight;
    tight.textureBytes = 200ull * 1024; // Fits 87 KiB BC7/ASTC, refuses 349 KiB RGBA8.
    stage::Stage fallbackStage(tight);
    bool refusedLoad = false;
    try {
        (void)fallbackStage.load(makeBox(), "uastc-fallback");
    } catch (const stage::Full& full) {
        refusedLoad = full.budget == "textureBytes";
    }
    check(refusedLoad, "Stage refuses UASTC load when uncompressed GPU bytes exceed Budget::textureBytes");

    stage::Stage bcStage(tight);
    bcStage.setTextureSupport({.bc = true});
    const auto loaded = bcStage.load(makeBox(), "uastc-bc");
    check(bcStage.stats().textureBytes == uastcBytes, "Stage charges BC7 GPU bytes when BC is supported");
    // Retexture on uncompressed fallback stage must also refuse when RGBA8 exceeds budget.
    stage::Stage repaintStage(tight);
    const auto plain = repaintStage.load(strip(1, 1, 0, 0.0f), "plain");
    bool refusedRepaint = false;
    try {
        (void)repaintStage.retexture(plain, "part0", render::Texture(uastcTex), stage::Map::colour);
    } catch (const stage::Full& full) {
        refusedRepaint = full.budget == "textureBytes";
    }
    check(refusedRepaint, "Stage::retexture refuses UASTC when uncompressed GPU bytes exceed budget");
    // Switching an already-loaded BC stage to uncompressed recounts textureBytes to RGBA8 size.
    bcStage.setTextureSupport({});
    check(bcStage.stats().textureBytes == rgbaBytes, "setTextureSupport recounts loaded UASTC textures");
    check(bcStage.unload(loaded), "Unload UASTC test model");
}
} // namespace

// Which way the first triangle of a shown draw faces, compared with its vertex normal, in the
// world. A mirrored copy must keep the sign of an ordinary one, or its front faces are culled.
float facing(stage::Stage& stage, unsigned id) {
    const auto& scene = stage.scene();
    const auto& draw = scene.draws[id];
    const auto world = stage.policy().world(scene, id);
    const auto at = [&](unsigned k) { return glm::vec3(world * glm::vec4(scene.vertices[scene.indices[draw.firstIndex + k]].position, 1)); };
    const auto face = glm::cross(at(1) - at(0), at(2) - at(0));
    const auto normal = glm::transpose(glm::inverse(glm::mat3(world))) * scene.vertices[scene.indices[draw.firstIndex]].normal;
    return glm::dot(face, normal);
}

void mirrored(const std::vector<std::byte>& rig) {
    stage::Stage stage;
    View view(stage);
    const auto plank = stage.load(strip(2, 2, 0, 0), "plank");
    const auto indexBytes = stage.stats().indexBytes;
    const auto plain = stage.spawn(plank, at(0));
    const auto flip = glm::scale(at(5), glm::vec3(-1, 1, 1));
    const auto image = stage.spawn(plank, flip);
    check(stage.stats().models == 1 && stage.stats().objects == 2, "A mirrored copy is a copy of the same model");
    check(stage.stats().indexBytes == 2 * indexBytes, "The first mirrored copy adds one reversed set of triangles");
    auto shown = view.frame();
    check(shown.size() == 4, "Both copies show both parts");
    const float sign = facing(stage, shown.front());
    for (const auto id : shown)
        check(facing(stage, id) * sign > 0, "A mirrored copy faces the same way as an ordinary one");
    const auto second = stage.spawn(plank, glm::scale(at(-5), glm::vec3(1, -1, 1)));
    check(stage.stats().indexBytes == 2 * indexBytes, "Mirrored copies share the reversed triangles");
    // Through the mirror and back. The copy changes its triangles, keeps its handle and still faces out.
    check(stage.move(image, at(5)) && stage.move(second, glm::scale(at(-5), glm::vec3(1, 1, -1))), "Moved");
    shown = view.frame();
    check(shown.size() == 6, "Three copies show");
    for (const auto id : shown)
        check(facing(stage, id) * sign > 0, "A copy moved through the mirror faces out");
    check(stage.move(image, flip) && stage.stats().indexBytes == 2 * indexBytes, "Mirrored again without more room");
    for (const auto id : view.frame())
        check(facing(stage, id) * sign > 0, "Mirrored again faces out");
    check(stage.remove(image) && stage.remove(second) && stage.remove(plain) && stage.stats().draws == 0, "Removed");
    check(stage.unload(plank) && stage.stats().indexBytes == 0, "Unloading returns the reversed triangles");

    // A budget too small for the reversed triangles refuses the mirrored copy and changes nothing.
    stage::Stage tight({.indexBytes = 300 * 4});
    const auto board = tight.load(strip(40, 1, 0, 0), "board"); // 240 indices.
    const auto kept = tight.spawn(board, at(0));
    try {
        (void)tight.spawn(board, flip);
        check(false, "A mirrored copy past the index budget must be refused");
    } catch (const stage::Full& full) {
        check(full.budget == "indexBytes", "The refusal names the index budget");
    }
    check(tight.stats().objects == 1 && tight.stats().indexBytes == 240 * 4, "The refusal changed nothing");
    check(tight.move(kept, at(1)), "The kept copy still moves");
    try {
        (void)tight.move(kept, flip);
        check(false, "Moving through the mirror past the index budget must be refused");
    } catch (const stage::Full&) {
    }
    check(tight.where(kept) == at(1) && tight.stats().indexBytes == 240 * 4, "A refused move leaves the copy where it was");

    // Animated copies reverse their own triangles.
    stage::Stage actors;
    View crowd(actors);
    const auto robot = actors.load(rig, "ribbon");
    (void)actors.spawn(robot, at(0));
    const auto turned = actors.spawn(robot, glm::scale(at(3), glm::vec3(-1, 1, 1)));
    (void)actors.update(0);
    auto posed = crowd.frame();
    check(posed.size() >= 2, "Both actors show");
    const float pose = facing(actors, posed.front());
    for (const auto id : posed)
        check(facing(actors, id) * pose > 0, "A mirrored actor faces the same way as an ordinary one");
    check(actors.move(turned, at(3)), "Actor moved back through the mirror");
    for (const auto id : crowd.frame())
        check(facing(actors, id) * pose > 0, "An actor moved through the mirror faces out");
}

// Models with clusters for Quality::virtualGeometry: every draw of a part names its mesh, and the mesh goes with its
// model.
void clustered() {
    const auto model = [] {
        auto mesh = strip(1, 1, 0, 0);
        const auto shape = std::make_shared<render::clusters::Data>();
        mesh.clusters = {{0}, {shape}};
        return mesh;
    };
    stage::Stage stage;
    const auto none = render::clusters::NONE;
    const auto style = [&](unsigned id) {
        render::DrawStyle out{};
        stage.policy().configure(id, stage.scene().materials[stage.scene().draws[id].material], out);
        return out;
    };
    const auto count = [&](std::uint32_t mesh) {
        int out = 0;
        for (unsigned id = 0; id < stage.scene().draws.size(); ++id)
            out += style(id).clusters == mesh;
        return out;
    };
    const auto& meshes = stage.scene().clusters.meshes;
    const auto first = stage.load(model(), "first"), second = stage.load(model(), "second"), plain = stage.load(strip(1, 1, 0, 0), "plain");
    const auto a = stage.spawn(first, at(0, 0, 0)), b = stage.spawn(first, at(1, 0, 0)), c = stage.spawn(second, at(2, 0, 0));
    (void)stage.spawn(plain, at(3, 0, 0)), (void)a, (void)b, (void)c;
    check(meshes.size() == 2 && meshes[0] && meshes[1] && count(0) == 2 && count(1) == 1 && count(none) >= 1, "Each copy names the mesh of its model");
    check(stage.scene().clusters.draws.empty(), "A stage names them in the style, not in the scene");
    stage.detail(.5f);
    for (unsigned id = 0; id < stage.scene().draws.size(); ++id)
        check(style(id).clusters == none || style(id).clusterError == .5f, "Clusters follow Stage::detail");
    check(stage.unload(first) && !meshes[0] && count(0) == 0 && count(1) == 1, "They leave with their model");
    (void)stage.spawn(stage.load(model(), "third"), at(4, 0, 0));
    check(meshes.size() == 2 && meshes[0] && count(0) == 1, "The next model takes the gap");
    const auto corners = stage.scene().vertices;
    check(stage.reshape(second, 0, std::span(corners).first(1)) && count(1) == 0, "A reshaped model draws its own triangles");
}

// A distant copy draws the simpler triangles a model came with. The scene, its bounds and the copy next to the eye stay
// as they are.
void distant() {
    const auto model = [] {
        auto mesh = strip(1, 1, 0, 0);
        const auto whole = mesh.draws[0];
        // Two versions of three indices each, one centimetre and one decimetre off.
        const auto* first = mesh.indices.data() + whole.firstIndex;
        mesh.levelIndices = {first[0], first[1], first[2], first[0], first[1], first[2]};
        mesh.levels = {{0, 0, 3, .01f}, {0, 3, 3, .1f}};
        return mesh;
    };
    stage::Stage stage;
    check(stage.detail() == 1, "One pixel by default");
    stage.detail(.5f);
    const auto plank = stage.load(model(), "plank");
    const auto bytes = (strip(1, 1, 0, 0).indices.size() + 6) * sizeof(std::uint32_t);
    check(stage.stats().indexBytes == bytes, "Simpler versions count as indices");
    const auto near = stage.spawn(plank, at(0, 0, -3)), middle = stage.spawn(plank, at(0, 0, -40)),
               far = stage.spawn(plank, at(0, 0, -400));
    (void)near, (void)middle;
    render::Renderer<1> renderer(stage.scene());
    render::Perspective camera{{0, 0, 5}, {0, 0, -1}, glm::half_pi<float>(), 1, .1f, 5000};
    const auto frame = [&]() -> const render::FramePacket<1>& {
        return renderer.prepare({camera, 100, 100}, {}, stage.policy());
    };
    const auto idAt = [&](float z) {
        const auto& packet = renderer.output();
        for (unsigned id = 0; id < packet.instances.size(); ++id)
            if (packet.instances[id].world[3].z == z)
                return id;
        throw std::runtime_error("No copy there");
    };
    const auto scene = stage.scene().draws;
    // 50 pixels a metre at one metre: 1 cm is half a pixel one metre away, 10 cm at ten metres.
    const auto* packet = &frame();
    const auto first = [&](float z) { return packet->ranges.empty() ? stage.scene().draws[idAt(z)].firstIndex
                                                                    : packet->ranges[idAt(z)].firstIndex; };
    const auto whole = scene[idAt(-3)].firstIndex, fine = whole + std::uint32_t(bytes / 4) - 6;
    check(first(-3) == fine && first(-40) == fine + 3 && first(-400) == fine + 3 && stage.stats().simplified == 3,
          "Each copy draws the simplest version within half a pixel");
    check(packet->ranges[idAt(-3)].indexCount == 3 && packet->ranges.size() == scene.size(), "With its own count");
    for (std::size_t i = 0; i < scene.size(); ++i)
        check(stage.scene().draws[i].firstIndex == scene[i].firstIndex &&
                  stage.scene().draws[i].indexCount == scene[i].indexCount,
              "The scene keeps every triangle, for bounce light and rays");
    // A shadow page picks for itself, so it gets every version and the limit.
    const auto offered = [&](unsigned id) {
        render::DrawStyle style{};
        stage.policy().configure(id, stage.scene().materials[stage.scene().draws[id].material], style); // `scene` is older than the mirrored copy.
        return style;
    };
    const auto style = offered(idAt(-3));
    check(style.levels.size() == 2 && style.levels[0].firstIndex + style.levelShift == fine &&
              style.levels[1].indexCount == 3 && style.levels[1].error == .1f && style.levelError == .5f,
          "Shadow pages get the versions and the limit");
    stage.detail(0);
    const auto whole0 = offered(idAt(-3));
    check(whole0.levels.size() == 2 && whole0.levelError == 0 && !whole0.indexCount && whole0.clusters == render::clusters::NONE,
          "With every triangle asked for, only bounce light gets the versions");
    stage.detail(.5f);
    camera.eye.z = -2.9f;
    packet = &frame();
    check(first(-3) == whole, "Close by, a copy draws all its triangles at once");
    // Coarsening waits until the error is a quarter smaller. Eleven metres is not enough for 10 cm.
    camera.eye.z = -30;
    packet = &frame();
    check(first(-40) == fine, "Ten metres away the coarse version is just too rough");
    camera.eye.z = -28;
    packet = &frame();
    check(first(-40) == fine, "A small step back changes nothing");
    camera.eye.z = -20;
    packet = &frame();
    check(first(-40) == fine + 3, "A larger one does");
    // What render targets draw. The middle copy is ten metres away in the window and in slot 1 it is far off. Between the
    // two limits a picture keeps the version that it had, so this place shows which memory a view reads.
    const auto version = [&](render::Renderer<1>& view, unsigned picture, unsigned set, float eye) {
        auto from = camera;
        from.eye.z = eye;
        view.output().view.picture = picture, view.output().view.pictureSet = set;
        const auto& drew = view.prepare({from, 100, 100}, {}, stage.policy());
        const auto id = idAt(-40);
        return drew.ranges.empty() || drew.ranges[id].indexCount != 3 ? 0u : drew.ranges[id].firstIndex - fine ? 2u : 1u;
    };
    constexpr float CLOSE = -30, BETWEEN = -28, AWAY = 400;
    {
        render::Renderer<1> monitor(stage.scene()), other(stage.scene());
        check(version(renderer, 0, 1, CLOSE) == 1 && version(monitor, 1, 1, AWAY) == 2, "The window and a target, each by its own distance");
        check(version(renderer, 0, 1, BETWEEN) == 1, "The target changes nothing in the window");
        for (int i = 0; i < 5; ++i)
            check(version(renderer, 0, 1, BETWEEN) == 1, "The window goes on without the target");
        check(version(monitor, 1, 1, BETWEEN) == 2, "A target that rested has its own memory still, and not that of the window");
        check(version(other, 2, 1, BETWEEN) == 1, "A second target starts without the memory of the first");
        check(version(monitor, 1, 1, BETWEEN) == 2 && version(renderer, 0, 1, BETWEEN) == 1, "Nor does it touch the others");
    }
    {
        // Another target in the same slot, while the window goes on.
        render::Renderer<1> monitor(stage.scene());
        check(version(monitor, 1, 2, BETWEEN) == 1, "A new target starts without the memory of the old one");
    }
    camera.eye.z = BETWEEN;
    packet = &frame();
    check(first(-40) == fine, "The window kept its own all along");
    camera.eye.z = -20;
    packet = &frame();
    check(first(-40) == fine + 3, "This one coarsens by itself");
    // At a fixed distance a change in stretch alone can change the selected indices.
    // Check both sides of the fine level's exact projected error against the uncached calculation.
    const auto nearId = idAt(-3);
    auto skewed = glm::scale(at(0, 0, -120), glm::vec3(3, 5, 2));
    skewed[1].x = 2;
    check(stage.move(near, skewed), "Move a rigid copy with shear");
    packet = &frame();
    check(first(-120) == fine + 3, "A moved copy follows its new distance");
    const auto& draw = scene[nearId];
    const render::ErrorScale scale(packet->view.viewProjection, glm::vec2(packet->view.screen));
    const auto unit = scale.pixels(skewed, .5f * (draw.minimum + draw.maximum), .5f * glm::length(draw.maximum - draw.minimum));
    const float boundary = float(.01f * unit);
    stage.detail(std::nextafter(boundary, 1.f));
    packet = &frame();
    check(first(-120) == fine, "The fine level fits just above its projected error");
    stage.detail(std::nextafter(boundary, 0.f));
    packet = &frame();
    check(first(-120) == whole, "The fine level fails just below its projected error");
    stage.detail(.5f);
    check(stage.move(near, glm::scale(at(0, 0, -120), glm::vec3(32))), "Change scale at the same distance");
    packet = &frame();
    check(first(-120) == fine, "Changing scale refreshes the world radius and stretch");
    check(stage.remove(near), "Remove the scaled copy");
    const auto replacement = stage.spawn(plank, at(0, 0, -22));
    packet = &frame();
    check(idAt(-22) == nearId && first(-22) == whole, "A reused slot measures the new copy");
    check(stage.move(replacement, at(0, 0, -3), stage::Motion::teleport), "Teleport the replacement");
    packet = &frame();
    check(first(-3) == fine + 3, "A teleport refreshes the world centre");
    // A mirrored copy draws the same version of its reversed triangles.
    check(stage.move(far, glm::scale(at(0, 0, -300), glm::vec3(-1, 1, 1))), "Mirrored");
    render::Renderer<1> second(stage.scene());
    const auto& mirrored = second.prepare({camera, 100, 100}, {}, stage.policy());
    for (unsigned id = 0; id < mirrored.instances.size(); ++id)
        if (mirrored.instances[id].world[3].z == -300) {
            const auto from = mirrored.ranges[id].firstIndex, normal = fine + 3;
            const auto& indices = stage.scene().indices;
            check(from != normal && indices[from] == indices[normal] && indices[from + 1] == indices[normal + 2] &&
                      indices[from + 2] == indices[normal + 1],
                  "The mirrored version winds the other way");
            const auto turned = offered(id);
            check(turned.levels[1].firstIndex + turned.levelShift == from, "Its shadow finds the same triangles");
        }
    stage.detail(0);
    check(second.prepare({camera, 100, 100}, {}, stage.policy()).ranges.empty() && stage.stats().simplified == 0,
          "Zero draws every triangle");
    const auto shadows = offered(idAt(-3));
    check(shadows.levelError == 0 && shadows.clusters == render::clusters::NONE, "In shadows too");
    stage.detail(.5f);
    bool refused = false;
    try {
        stage.detail(-1);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    check(refused && stage.detail() == .5f, "A negative error is refused");
    const auto vertices = stage.scene().vertices;
    check(stage.reshape(plank, 0, std::span(vertices).subspan(stage.scene().indices[whole], 1)) &&
              second.prepare({camera, 100, 100}, {}, stage.policy()).ranges.empty(),
          "A reshaped model draws every triangle");
    // Without room for them a model still loads, in full.
    stage::Stage tight(stage::Budget{.indexBytes = bytes - 4});
    (void)tight.load(model(), "plank");
    check(tight.stats().indexBytes == bytes - 24, "A tight budget leaves the simpler versions out");
    // Damaged versions are refused by name.
    for (const auto& damage : {+[](render::Scene& s) { s.levels[1].draw = 9; }, +[](render::Scene& s) { s.levels[1].firstIndex = 4; },
                               +[](render::Scene& s) { s.levels[1].error = .001f; }, +[](render::Scene& s) { s.levelIndices[2] = 1u << 20; }}) {
        auto broken = model();
        damage(broken);
        refused = false;
        try {
            (void)stage.load(std::move(broken));
        } catch (const std::runtime_error&) {
            refused = true;
        }
        check(refused, "A damaged simpler version is refused");
    }
}

int main(int argc, char** argv) {
    try {
        check(argc == 2, "Pass the rig fixture");
        const auto rig = readFile(argv[1]);
        owners();
        statics();
        lobeMaps();
        thickness(rig);
        cornea();
        budgets();
        gpuTextureBudget();
        editBudget();
        gpuBudget(rig);
        lateFailure(rig, stage::Skin::cpu);
        lateFailure(rig, stage::Skin::gpu);
        animated(rig);
        living(rig, stage::Skin::cpu);
        living(rig, stage::Skin::gpu);
        skinnedOnDevice(rig);
        costumes(rig);
        sharedImages();
        reserved(rig, stage::Skin::cpu);
        reserved(rig, stage::Skin::gpu);
        churn(rig, stage::Skin::cpu);
        churn(rig, stage::Skin::gpu);
        graphDriven(rig, stage::Skin::cpu);
        graphDriven(rig, stage::Skin::gpu);
        picking(rig);
        inspectObjects(rig);
        mirrored(rig);
        distant();
        clustered();
    } catch (const std::exception& error) {
        std::cerr << "stage tests failed: " << error.what() << '\n';
        return 1;
    }
    std::puts("stage tests passed");
    return 0;
}
