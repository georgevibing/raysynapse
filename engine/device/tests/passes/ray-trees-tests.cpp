// SPDX-License-Identifier: MIT
#include "../../passes/ray-trees.hpp"
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

namespace {
using namespace engine;
using gpu::passes::rays::Caster;
using gpu::passes::rays::Holder;

struct Lease {
    std::shared_ptr<int> held;
    unsigned room = 0;
};
using Trees = gpu::passes::rays::Trees<Lease>;

// A world of flat draws and an adapter which writes down what it would record. A mesh is named by its letter.
struct World {
    render::Scene scene;
    std::vector<render::Instance> instances;
    std::vector<render::shadows::State> casters;
    std::vector<render::MeshLevel> simpler;
    std::vector<std::uint8_t> levels;
    std::vector<unsigned> maps; // Draws which the shadow maps hold.
    Trees trees;
    std::shared_ptr<int> memory = std::make_shared<int>();
    std::string line;
    unsigned missing = 0;

    explicit World(bool again = true) : trees(again) { scene.materials.resize(1); }
    void add(unsigned triangles, unsigned at = Trees::NONE) {
        render::Draw draw{};
        draw.firstIndex = at, draw.indexCount = 3 * triangles;
        if (at == Trees::NONE) {
            draw.firstIndex = unsigned(scene.indices.size());
            const auto vertex = unsigned(scene.vertices.size());
            scene.vertices.resize(vertex + 30);
            for (unsigned i = 0; i < draw.indexCount; ++i)
                scene.indices.push_back(vertex + i % 30);
        }
        scene.draws.push_back(draw);
        render::Instance instance{};
        instance.world = glm::mat4(1);
        instances.push_back(instance);
        casters.push_back({.visible = true, .castsShadow = true});
    }
    void note(std::string_view what, const Trees::Mesh& mesh) {
        line += (line.empty() ? "" : " ") + std::string(what) + std::to_string(mesh.size / 3);
    }
    std::string drops() {
        std::string all;
        for ([[maybe_unused]] const auto& lease : trees.dropped())
            all += all.empty() ? "drop" : " drop";
        return all;
    }
    // `sent`: its list is on its way. One that never ran shows in the next frame, or when the adapter says so.
    std::string frame(bool posed = false, bool memoryLeft = true, bool sent = true) {
        line.clear();
        if (posed)
            trees.moved();
        trees.begin(scene);
        const auto kind = [&](unsigned id, const render::Material&, const render::Instance&) {
            return Caster{.holder = std::ranges::contains(maps, id) ? Holder::maps : Holder::rays};
        };
        const auto measure = [](Trees::Mesh& mesh) { return mesh.size <= mesh.memory.room; };
        const auto found = trees.find(scene, instances, casters, levels, kind, measure,
                                      [](unsigned, const Trees::Mesh&, Caster, const render::Instance&) {});
        missing = unsigned(found.missing);
        if (!memoryLeft)
            trees.refuse();
        std::vector<unsigned> still, animated;
        const bool all = trees.share(scene, still, animated);
        for (const auto* some : {&still, &animated})
            for (const auto i : *some) {
                auto& mesh = trees.build(i);
                mesh.memory = {memory, mesh.count};
                note(mesh.body ? "body" : "build", mesh);
            }
        if (trees.late())
            trees.pose([&](const Trees::Mesh& mesh, bool follows) { note(follows ? "refit" : "again", mesh); });
        if (const auto gone = drops(); !gone.empty())
            line += (line.empty() ? "" : " ") + gone;
        if (sent)
            trees.sent();
        return line + (all && memoryLeft ? "" : line.empty() ? "wait" : " wait");
    }
    void edit(const render::SceneEdit& change) { trees.edited(change, scene.vertices.size(), scene.indices.size(), scene); }
};

void same(const std::string& got, std::string_view expected, const char* what) {
    if (got != expected)
        throw std::runtime_error(std::string(what) + ": \"" + got + "\" instead of \"" + std::string(expected) + '"');
}

// a: 100 triangles which two draws share, c: 40. The bodies d: 60 with a simpler version of 10, and e: 50.
World cast(bool again) {
    World w(again);
    w.add(100), w.add(100, 0), w.add(40);
    w.scene.deform.firstDraw = 3, w.scene.deform.firstVertex = 60;
    w.add(60), w.add(50);
    const auto low = unsigned(w.scene.indices.size());
    for (unsigned i = 0; i < 30; ++i)
        w.scene.indices.push_back(60 + i);
    w.simpler = {{low, 30}};
    w.casters[3].levels = w.simpler;
    w.levels = {0, 0};
    same(w.frame(true), "build100 build40 body60 body50", "Every mesh once");
    same(w.frame(), "", "A still view keeps its trees");
    return w;
}

void poses(bool again) {
    auto w = cast(again);
    w.casters[3].levels = w.simpler;
    for (int i = 0; i < 4; ++i) {
        const bool first = i % 2;
        same(w.frame(true), !again ? "refit60 refit50" : first ? "again60 refit50" : "refit60 again50", "A pose");
    }
    same(w.frame(), "", "The pose stops");
    w.casters[3].visible = false;
    same(w.frame(), "", "A body goes out of view");
    same(w.frame(true), again ? "again50" : "refit50", "A body out of view waits");
    w.casters[3].visible = true;
    same(w.frame(), again ? "again60" : "refit60", "It follows when it is back");
    w.levels[0] = 1;
    same(w.frame(), "again10", "A simpler version in the same place");
    same(w.frame(), "", "The simpler version stays");
    w.levels[0] = 0;
    same(w.frame(), "again60", "The whole body");
    w.trees.at(w.trees.objects()[3]).memory.room = 90;
    w.levels[0] = 1;
    same(w.frame(), "again10", "A smaller version always has room");
    w.levels[0] = 0;
    same(w.frame(), "body60 drop", "A version without room gets new memory");
}

// A frame that is given up after it wrote its trees into a list.
void lostFrames(bool again) {
    auto w = cast(again);
    w.casters[3].levels = w.simpler;
    w.trees.lost();
    same(w.frame(), "", "A list that ran is not lost");

    const std::string first = again ? "again60 refit50" : "refit60 refit50", second = again ? "refit60 again50" : first;
    same(w.frame(true, true, false), second, "A pose whose list never runs");
    w.trees.lost();
    same(w.frame(), first, "The trees stay, and follow the pose that they missed");
    same(w.frame(), "", "Once");

    w.levels[0] = 1;
    same(w.frame(false, true, false), "again10", "Another version whose list never runs");
    w.trees.lost();
    same(w.frame(), "again10", "The tree still has the version from before, so it is built and does not follow");
    same(w.frame(), "", "And stays");

    w.levels[0] = 0;
    same(w.frame(), "again60", "The whole body");

    const render::SceneEdit::Range corners{30, 30}, triangles{0, 300};
    w.edit({.vertices = {&corners, 1}});
    same(w.frame(true, true, false), again ? "build40 again60 refit50 drop" : "build40 refit60 refit50 drop", "A new tree among old ones");
    w.trees.lost();
    same(w.frame(), again ? "build40 refit60 again50 drop" : "build40 refit60 refit50 drop", "Only the new one comes again");

    // An edit between the lost list and the time when the adapter learns of it.
    w.edit({.indices = {&triangles, 1}});
    same(w.frame(false, true, false), "build100 drop", "A new tree");
    w.edit({.indices = {&triangles, 1}});
    w.trees.lost();
    same(w.frame(), "build100 drop", "No tree goes twice");
}

void edits() {
    auto w = cast(true);
    w.casters[3].levels = w.simpler;
    w.edit({});
    same(w.frame(), "", "An edit of a picture");
    const render::SceneEdit::Range corners{30, 30}, triangles{0, 300}, body{60, 30};
    w.edit({.vertices = {&corners, 1}});
    same(w.frame(), "build40 drop", "Corners of one mesh");
    w.edit({.indices = {&triangles, 1}});
    same(w.frame(), "build100 drop", "Triangles of a shared mesh");
    w.edit({.vertices = {&body, 1}});
    same(w.frame(), "again60", "Corners of a body");
    w.edit({.indices = {&triangles, 1}});
    same(w.frame(false, false), "drop wait", "Too little memory");
    same(w.frame(), "build100", "Only what is missing");
    w.maps = {2};
    same(w.frame(), "", "The maps hold one mesh");
    w.maps.clear();
    for (auto& caster : w.casters)
        caster.visible = false;
    same(w.frame(), "", "Nobody casts");
    if (!w.trees.objects().empty() || w.trees.triangles() != 250)
        throw std::runtime_error("Hidden objects or lost trees");
    w.scene.draws.erase(w.scene.draws.begin() + 2);
    w.instances.pop_back(), w.casters.pop_back();
    w.scene.deform.firstDraw = 2;
    w.edit({});
    same(w.drops(), "drop drop drop", "Trees that no draw has any more go without another view"); // The bodies have other numbers now.
    same(w.frame(), "", "And only once");
    if (w.memory.use_count() != 2)
        throw std::runtime_error("A tree without a draw keeps its memory");
}

// Draws that take another mesh while no view asks for rays.
void unused() {
    auto w = cast(true);
    const auto shared = w.scene.draws[0], single = w.scene.draws[2];
    const render::SceneEdit::Range each[]{{0, 1}, {1, 1}, {2, 1}, {3, 1}};
    const auto edit = [&](unsigned id) {
        w.edit({.draws = {&each[id], 1}});
        return w.drops();
    };
    same(edit(0), "", "A draw that shows what it did");
    w.scene.draws[0] = single;
    same(edit(0), "", "Another draw still has the shared mesh");
    w.scene.draws[2] = shared;
    same(edit(2), "", "The first draw has taken the mesh of this one");
    w.scene.draws[1] = single;
    same(edit(1), "", "And this one the shared mesh");
    w.scene.draws[2] = single;
    same(edit(2), "drop", "The last draw of the shared mesh");
    w.scene.draws[3].indexCount = 0;
    same(edit(3), "drop", "A body that is taken away");
    // Two draws change places in one edit, and another one is added.
    auto swapped = cast(true);
    std::swap(swapped.scene.draws[1], swapped.scene.draws[2]);
    const render::SceneEdit::Range first{0, 3};
    swapped.edit({.draws = {&first, 1}});
    same(swapped.drops(), "", "Every mesh still has a draw");
    same(swapped.frame(), "", "None is built again");
    swapped.scene.deform.firstDraw = Trees::NONE; // So that one more draw can follow. No view comes after this.
    swapped.scene.draws.push_back(single);
    swapped.edit({}), swapped.scene.draws[1] = swapped.scene.draws[0] = shared, swapped.edit({.draws = {&first, 1}});
    same(swapped.drops(), "", "The added draw has the mesh now");
    swapped.scene.draws[5] = shared;
    const render::SceneEdit::Range last{5, 1};
    swapped.edit({.draws = {&last, 1}});
    same(swapped.drops(), "drop", "That one shows another mesh too");
    same(w.frame(), "", "The others stay");
    if (w.memory.use_count() != 3)
        throw std::runtime_error("Wrong count of trees");
}

void share() {
    World w;
    for (const unsigned triangles : {300'000u, 100'000u, 300'000u, 700'000u, 50'000u})
        w.add(triangles);
    same(w.frame(), "build300000 build100000 build50000 wait", "The first share");
    if (w.missing != 1'450'000)
        throw std::runtime_error("Wrong count of missing triangles");
    same(w.frame(), "build300000 wait", "The next one");
    same(w.frame(), "build700000", "One mesh over the bound alone");
    same(w.frame(), "", "All of them");
    w.scene.draws[0].firstIndex = unsigned(w.scene.indices.size());
    w.edit({});
    try {
        (void)w.frame();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Triangles outside of the scene");
}
} // namespace

int main() try {
    poses(true), poses(false);
    lostFrames(true), lostFrames(false);
    edits();
    unused();
    share();
    std::cout << "Ray trees: ok\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
