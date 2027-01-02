#include "skin-range.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {
using namespace raysynapse::animation;
using raysynapse::render::Scene;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

bool recorded(const Scene& scene, std::uint64_t revision, std::uint32_t first, std::uint32_t count) {
    using History = Scene::Deformation;
    return scene.deform.recorded >= revision && scene.deform.recorded - revision < History::HISTORY &&
           scene.deform.history[History::index(revision)] == History::Change{first, count};
}
static_assert(sizeof(Scene::Deformation::Change) == 8 && sizeof(Scene::Deformation) <= 16 + 136,
              "Compact range history");

// Two copies of one caller-supplied rig publish independent vertex ranges.
void exercise(const std::filesystem::path& path) {
    Scene scene;
    scene.nodes.push_back({"fixed"});
    scene.vertices.resize(3);
    scene.materials.emplace_back();
    scene.indices = {0, 1, 2};
    scene.draws.push_back({0, 0, 0, 3, {0, 0, 0}, {1, 0, 0}});
    const auto a = appendActor(scene, path);
    const auto b = appendActor(scene, path);
    const auto count = static_cast<std::uint32_t>(a.rig.vertices.size());
    check(count != 0 && b.firstVertex == a.firstVertex + count && scene.deform.firstVertex == a.firstVertex,
          "two actor ranges");

    Player idle, first, second;
    check(!skinRange(scene, a, idle) && scene.deform.revision == 0 && scene.deform.recorded == 0 &&
              scene.deform.history == Scene::Deformation{}.history,
          "an unbound player publishes nothing");
    check(first.bind(a.rig) && first.play(a.rig.clip("bend"), false) && first.seek(1) && second.bind(b.rig) &&
              second.play(b.rig.clip("bend")),
          "independent poses");
    check(!skinRange(scene, a, second) && !skinRange(scene, b, first) && scene.deform.revision == 0,
          "a player bound to the other copy is rejected");

    check(skinRange(scene, a, first) && scene.deform.revision == 1 &&
              recorded(scene, 1, a.firstVertex, count),
          "first actor range");
    check(skinRange(scene, b, second) && scene.deform.revision == 2 &&
              recorded(scene, 2, b.firstVertex, count) && recorded(scene, 1, a.firstVertex, count),
          "second actor range keeps the first");

    // Legacy publication stays valid and leaves the revision unrecorded (whole-tail upload).
    check(a.skin(scene, first) && scene.deform.revision == 3 && scene.deform.recorded == 2,
          "legacy publication is unrecorded");
    // A host writing vertices directly records its own range after incrementing.
    // The gap at revision 3 clears the older entries.
    ++scene.deform.revision;
    check(scene.deform.record(b.firstVertex, 2) && recorded(scene, 4, b.firstVertex, 2) &&
              !recorded(scene, 2, b.firstVertex, count) && !recorded(scene, 1, a.firstVertex, count),
          "direct host records clear stale history");
    check(!scene.deform.record(0, 1) &&
              scene.deform.history[Scene::Deformation::index(4)] == Scene::Deformation::POISONED &&
              !scene.deform.record(b.firstVertex, 2),
          "an invalid direct record poisons its revision");

    // An identical-topology copy keeps its own history.
    auto copy = scene;
    check(skinRange(copy, b, second) && copy.deform.revision == 5 &&
              recorded(copy, 5, b.firstVertex, count) && scene.deform.revision == 4 &&
              scene.deform.recorded == 4 &&
              scene.deform.history[Scene::Deformation::index(5)] == Scene::Deformation::Change{},
          "copied scenes publish independently");

    // The bounded ring keeps the newest revisions only.
    for (int i = 0; i < 40; ++i)
        check(skinRange(scene, i % 2 ? b : a, i % 2 ? second : first), "repeated publication");
    const auto latest = scene.deform.revision;
    check(latest == 44, "one revision per publication");
    for (std::uint64_t r = latest - Scene::Deformation::HISTORY + 1; r <= latest; ++r)
        check(recorded(scene, r, (r % 2 ? a : b).firstVertex, count), "newest history retained");

    // A broken actor range fails without publishing or recording.
    const auto history = scene.deform.history;
    scene.draws[a.firstDraw].node = 0;
    const bool rejected = !skinRange(scene, a, first);
    check(rejected && scene.deform.revision == latest && scene.deform.recorded == latest &&
              scene.deform.history == history,
          "a broken range is rejected");
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 2, "expected a rig pack");
    exercise(argv[1]);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
