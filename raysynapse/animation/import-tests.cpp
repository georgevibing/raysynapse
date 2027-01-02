#include "skin-cache.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

namespace {
using namespace raysynapse::animation;
using raysynapse::render::Scene;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
bool close(glm::vec3 a, glm::vec3 b) {
    return glm::length(a - b) < 1e-4f;
}
// The latest revision is recorded and its entry covers exactly this actor.
template <class Skeleton> bool latest(const Scene& scene, const SkinnedMesh<Skeleton>& actor) {
    using History = Scene::Deformation;
    const auto& deform = scene.deform;
    return deform.revision != 0 && deform.recorded == deform.revision &&
           deform.history[History::index(deform.revision)] ==
               History::Change{actor.firstVertex, static_cast<std::uint32_t>(actor.rig.vertices.size())};
}
bool rejected(Scene& scene, const std::filesystem::path& path, ReadOptions options = {}) {
    try {
        (void)appendActor(scene, path, options);
        return false;
    } catch (const std::runtime_error&) {
        return true;
    }
}

void heldPose(const std::filesystem::path& path) {
    Scene scene;
    auto actor = appendActor(scene, path);
    auto other = appendActor(scene, path);
    Player player;
    SkinCache cache(scene, actor, player);
    auto& count = scene.deform.revision;
    check(!cache.publish() && count == 0, "unbound player");
    check(player.bind(actor.rig) && cache.publish() && cache.publish() && count == 1, "exact repeat");
    const auto ring = scene.deform.history;
    check(latest(scene, actor) && cache.publish() && count == 1 && scene.deform.recorded == 1 &&
              scene.deform.history == ring,
          "publication records the actor range and repeats leave it");
    check(player.morph("stretch", .25f) && cache.publish() && count == 2, "morph change");
    check(player.morph("stretch", std::nextafter(.25f, 1.f)) && cache.publish() && count == 3,
          "one-ULP morph change");
    check(player.rotate(0, glm::angleAxis(.1f, glm::vec3(1, 0, 0))) && cache.publish() && count == 4,
          "joint change");
    check(cache.publish() && count == 4, "hold rotation");
    cache.reset();
    check(cache.publish() && count == 5, "explicit invalidation");
    check(actor.skin(scene, player, true) && cache.publish() && count == 7, "clear foreign packed output");
    auto& node = scene.draws[actor.firstDraw].node;
    node = other.node;
    check(!cache.publish() && count == 7, "broken draw on repeat");
    node = actor.node;
    check(cache.publish() && count == 8, "retry after rejection");
    check(player.bind(other.rig) && !cache.publish() && count == 8, "wrong actor on repeat");
    check(player.bind(actor.rig) && cache.publish() && count == 9, "rebind");
    Player neighbour;
    SkinCache second(scene, other, neighbour);
    check(neighbour.bind(other.rig) && second.publish() && cache.publish() && second.publish() && count==12,
          "another writer conservatively invalidates the shared revision");
    check(latest(scene, other) && other.firstVertex == actor.firstVertex + actor.rig.vertices.size() &&
              scene.deform.history[Scene::Deformation::index(11)] ==
                  Scene::Deformation::Change{actor.firstVertex,
                                             static_cast<std::uint32_t>(actor.rig.vertices.size())},
          "adjacent actors record their own consecutive ranges");
    check(second.publish() && count==12, "single-writer hold resumes");
}

// A pose driven by an animation graph is held: an exact repeat skips the skin, and an edit
// made after an advance lasts one publish, as with clip playback.
void drivenHold(const std::filesystem::path& path) {
    Scene scene;
    auto actor = appendActor(scene, path);
    Player player;
    SkinCache cache(scene, actor, player);
    auto& count = scene.deform.revision;
    check(player.bind(actor.rig) && player.play(0) && player.advance(.25), "pose a clip");
    const std::vector<Transform> pose(player.locals().begin(), player.locals().end());
    check(player.drive(pose) && cache.publish() && count == 1, "drive");
    for (int i = 0; i < 5; ++i)
        check(player.advance(1.0 / 60) && cache.publish() && count == 1, "a held driven pose skips the skin");
    check(player.rotate(0, glm::angleAxis(.1f, glm::vec3(1, 0, 0))) && cache.publish() && count == 2, "edit");
    check(player.advance(1.0 / 60) && cache.publish() && count == 3, "the edit expires at the next advance");
    check(player.advance(1.0 / 60) && cache.publish() && count == 3, "and the driven pose holds again");
}

void exercise(const std::filesystem::path& path) {
    Scene scene;
    scene.nodes.push_back({"fixed"});
    scene.vertices.resize(3);
    scene.vertices[0].position = {42, 0, 0};
    scene.materials.emplace_back();
    scene.indices = {0, 1, 2};
    scene.draws.push_back({0, 0, 0, 3, {0, 0, 0}, {42, 0, 0}});
    auto a = appendActor(scene, path);
    auto b = appendActor(scene, path);
    check(a.firstVertex == 3 && b.firstVertex == 9 && a.firstDraw == 1 && b.firstDraw == 2 &&
              scene.deform.firstDraw == 1 && scene.deform.firstVertex == 3,
          "multiple deformation ranges");
    check(scene.draws[2].material == 2 && scene.draws[2].node == b.node && scene.draws[2].firstIndex == 15 &&
              scene.indices[15] >= 9,
          "rebased mesh ranges");
    check(a.rig.bone("tip") >= 0 && a.rig.bindings.size() == 2 && a.rig.morphs.size() == 1 &&
              a.rig.morphs[0].name == "stretch" && a.rig.morphs[0].deltas.size() == 2,
          "rig data");
    Player first, second;
    check(first.bind(a.rig) && first.play(a.rig.clip("bend"), false) && first.seek(1) && second.bind(b.rig) &&
              second.play(b.rig.clip("bend")),
          "independent poses");
    check(!a.skin(scene, second) && scene.deform.revision == 0, "wrong player");
    check(a.skin(scene, first) && b.skin(scene, second) && scene.deform.revision == 2, "publish poses");
    check(close(scene.vertices[0].position, {42, 0, 0}) &&
              close(scene.draws[1].minimum, {-.27f, -.65f, .3f}) &&
              close(scene.draws[1].maximum, {1.11f, .77f, .3f}) &&
              close(scene.draws[2].maximum, {.27f, .65f, .3f}),
          "per-actor bounds");
    for (size_t i = 0; i < a.rig.vertices.size(); i++) {
        const auto& rest = a.rig.vertices[i];
        const auto& live = scene.vertices[a.firstVertex + i];
        const auto shift = rest.position.y > 0 ? glm::vec3(.84f, .12f, 0) : glm::vec3(0);
        check(close(live.position, rest.position + shift) && live.color == rest.color &&
                  close(live.normal, {0, 0, 1}) &&
                  close(scene.vertices[b.firstVertex + i].position, rest.position),
              "per-vertex skinning");
    }
    check(first.seek(.5) && a.skin(scene, first) && close(scene.draws[1].maximum, {.69f, .71f, .3f}),
          "midpoint sample");
    check(first.advance(1.5) && first.finished() && a.skin(scene, first) &&
              close(scene.draws[1].maximum, {.27f, .65f, .3f}),
          "return to rest");
    check(rejected(scene, path, {.signature = "BAD00001"}) && rejected(scene, path, {.coordinateLimit = .5f}),
          "signature and mesh limits");
    const auto partial = std::filesystem::path(path).concat(".partial");
    std::filesystem::copy_file(path, partial, std::filesystem::copy_options::overwrite_existing);
    std::filesystem::resize_file(partial, std::filesystem::file_size(path) - 1);
    check(rejected(scene, partial), "truncated pack");
    std::filesystem::remove(partial);
    check(scene.deform.revision == 4 && scene.vertices.size() == 15 && scene.indices.size() == 27 &&
              scene.nodes.size() == 3 && scene.materials.size() == 3 && scene.draws.size() == 3 &&
              b.skin(scene, second),
          "failed append preserves scene");
    auto moved = std::move(scene);
    check(first.seek(1) && a.skin(moved, first) && close(moved.draws[1].maximum, {1.11f, .77f, .3f}),
          "ranges survive scene moves");
    moved.draws[1].node = 0;
    check(!a.skin(moved, first) && moved.deform.revision == 6, "reject a broken range");
}
} // namespace

// The notes on a face and on loose parts, and files that say something impossible.
void livingNotes(const std::filesystem::path& path) {
    Scene scene;
    const auto actor = appendActor(scene, path);
    const auto& [face, swing] = std::tie(actor.rig.face, actor.rig.swing);
    check(face.expressions.size() == 1 && face.expressions[0].name == "happy" && face.expressions[0].shapes[0].shape == "stretch" &&
              face.expressions[0].shapes[0].weight == .5f && face.expressions[0].blink == 0 && face.expressions[0].speech == .25f,
          "expression");
    check(face.joints.size() == 1 && face.joints[0].first == "head" && face.joints[0].second == 1 && face.ranged && face.gaze[1].most == 1.5f &&
              face.gaze[3].turn == .125f,
          "joints and gaze");
    const SwingJoint joint{.bone = 1, .stiffness = 2, .drag = .5f, .gravity = .25f, .radius = .125f, .limit = 1.5f, .down = {0, 0, -1}};
    const SwingBody body{0, glm::vec3(0), {0, .5f, 0}, .25f};
    const SwingChain chain{"tip", {joint}, {0}, {0, .5f, 0}, false, true};
    check(swing.bodies.size() == 1 && swing.bodies[0] == body && swing.chains.size() == 1 && swing.chains[0] == chain, "swinging part");
    std::string error;
    const auto broken = [&](auto&& edit) {
        auto rig = actor.rig;
        edit(rig);
        return !rig.validate(error) && !error.empty();
    };
    check(actor.rig.validate(error) && broken([](Rig& r) { r.face.expressions[0].shapes[0].shape = "smile"; }) &&
              broken([](Rig& r) { r.face.joints[0].second = 9; }) && broken([](Rig& r) { r.swing.chains[0].bodies[0] = 1; }) &&
              broken([](Rig& r) { r.swing.chains[0].joints[0].drag = 2; }) && broken([](Rig& r) { r.swing.bodies[0].radius = -1; }),
          "impossible notes");
    // A chunk of another length than its notes.
    std::ifstream input(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(input)), {});
    const auto at = bytes.find("LIFE");
    check(at != std::string::npos, "the chunk is there");
    bytes[at + 12] = char(bytes[at + 12] - 4);
    bool refused = false;
    try {
        (void)appendActor(scene, std::as_bytes(std::span(bytes)));
    } catch (const std::runtime_error&) {
        refused = true;
    }
    check(refused, "a chunk of the wrong length");
}

int main(int argc, char** argv) try {
    check(argc == 2 || argc == 3, "expected a rig pack");
    if (argc == 3)
        livingNotes(argv[2]);
    exercise(argv[1]);
    heldPose(argv[1]);
    drivenHold(argv[1]);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
