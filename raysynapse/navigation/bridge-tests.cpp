// Ground from models, terrain, levels and physics.
#ifdef TEST_PHYSICS
#include "bodies.hpp"
#endif
#include "../render/debug.hpp"
#include "level.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

using namespace raysynapse::navigation;

#define CHECK(...) \
    do { \
        if (!(__VA_ARGS__)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
            std::exit(1); \
        } \
    } while (false)

namespace {
template <class F> std::string refusal(F&& f) {
    try {
        f();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    return {};
}
raysynapse::render::Scene slab(glm::mat4 place) { // Four by four metres, seen from above.
    raysynapse::render::Scene out;
    for (const glm::vec2 p : {glm::vec2(-2, -2), {2, -2}, {-2, 2}, {2, 2}}) {
        raysynapse::render::Vertex v{};
        v.position = {p.x, 0, p.y};
        out.vertices.push_back(v);
    }
    out.indices = {0, 2, 3, 0, 3, 1};
    out.nodes.push_back({});
    out.nodes.back().world = place;
    out.draws.push_back({});
    out.draws.back().indexCount = 6;
    out.draws.back().minimum = {-2, 0, -2}, out.draws.back().maximum = {2, 0, 2};
    out.materials.push_back({});
    return out;
}
void models() {
    Map map({.threads = 0});
    map.add(meshOf(slab(glm::translate(glm::mat4(1), {3, 1, 0}))));
    map.add(meshOf(slab(glm::mat4(1)), glm::scale(glm::translate(glm::mat4(1), {7, 1, 0}), {-1, 1, .5f}))); // A mirror image.
    map.finish();
    CHECK(map.nearest({3, 1, 0}) && map.reaches({2, 1, 0}, {8, 1, 0}) && !map.nearest({8, 1, 1.5f}, {.side = .2f}));
    // The same model on a stage.
    raysynapse::stage::Stage stage;
    const auto shown = stage.load(slab(glm::mat4(1)));
    Map other({.threads = 0});
    other.add(meshOf(stage, shown), {.at = {0, 3, 0}});
    other.finish();
    CHECK(other.nearest({1, 3, 1}) && !other.nearest({9, 3, 1}));
    CHECK(refusal([&] { (void)meshOf(stage, raysynapse::stage::Model{}); }).contains("does not exist"));
    CHECK(refusal([] { (void)meshOf(raysynapse::render::Scene{}); }).contains("no triangles"));
}
void terrain() {
    constexpr std::uint32_t side = 33;
    std::vector<float> metres(side * side);
    std::vector<std::uint16_t> codes(side * side);
    for (std::uint32_t z = 0; z < side; ++z)
        for (std::uint32_t x = 0; x < side; ++x) // A valley on the left, and a cliff on the right.
            codes[z * side + x] = std::uint16_t(x > 20 ? 1000 : x * 10), metres[z * side + x] = float(codes[z * side + x]) * .01f;
    raysynapse::render::Heights ground{.columns = side, .rows = side, .origin = {-10, 5, 100}, .metres = metres};
    Map map({.threads = 0}), coded({.threads = 0});
    map.add(meshOf(ground));
    ground.metres = {}, ground.codes = codes, ground.metresPerCode = .01f;
    coded.add(meshOf(ground));
    map.finish(), coded.finish();
    const auto spot = map.nearest({-5, 5.5f, 110});
    CHECK(spot && std::abs(spot->at.y - 5.5f) < .1f && std::abs(coded.nearest({-5, 5.5f, 110})->at.y - spot->at.y) < 1e-3f);
    CHECK(map.reaches({-8, 5.2f, 102}, {8, 6.8f, 130}) && !map.reaches({-8, 5.2f, 102}, {18, 15, 110}));
    ground.rows = 200;
    CHECK(refusal([&] { (void)meshOf(ground); }).contains("a height for each sample"));
}
raysynapse::stage::LevelProperty says(const char* key, const char* text) { return {.key = key, .type = raysynapse::stage::LevelProperty::Type::text, .flag = false, .number = 0, .text = text, .numbers = {}}; }
raysynapse::stage::LevelProperty says(const char* key, double number) { return {.key = key, .type = raysynapse::stage::LevelProperty::Type::number, .flag = false, .number = number, .text = {}, .numbers = {}}; }
raysynapse::stage::LevelProperty says(const char* key) { return {.key = key, .type = raysynapse::stage::LevelProperty::Type::flag, .flag = true, .number = 0, .text = {}, .numbers = {}}; }
void levels() { // Only empties: what a model gives is tested above and in the studio pack of the stage.
    raysynapse::stage::LevelFile level;
    const auto add = [&](const char* name, glm::vec3 at, glm::vec3 half, std::vector<raysynapse::stage::LevelProperty> properties) {
        raysynapse::stage::LevelNode node;
        node.name = name, node.world = node.local = glm::scale(glm::translate(glm::mat4(1), at), half), node.properties = std::move(properties);
        level.nodes.push_back(std::move(node));
    };
    add("Gate", {0, 1, 0}, {.2f, 1, 6}, {says("door", 4.)});
    add("Swamp", {-6, 0, 0}, {2, 1, 2}, {says("ground", "mud")});
    add("Column", {6, 1, 0}, {.5f, 1, .5f}, {says("ground", "wall")});
    add("Edge", {8, 0, 4}, {1, 1, 1}, {says("link", "Roof"), says("seconds", 2.), says("kind", 3.), says("oneway")});
    add("Roof", {8, 5, 14}, {1, 1, 1}, {});
    const std::vector<glm::vec3> points{{-10, 0, -5}, {10, 0, -5}, {-10, 0, 5}, {10, 0, 5}, {-10, 5, 12}, {10, 5, 12}, {-10, 5, 16}, {10, 5, 16}};
    const std::vector<std::uint32_t> indices{0, 2, 3, 0, 3, 1, 4, 6, 7, 4, 7, 5};
    Map map({.threads = 0});
    map.add({.points = points, .indices = indices});
    LevelGround ground(level, map, {.kinds = {"ground", "mud"}});
    map.finish();
    CHECK(ground.door("Gate") && ground.link("Edge") && ground.zone("Swamp") && !ground.door("Edge") && map.problems().empty());
    CHECK(map.nearest({-6, 0, 0})->kind == 1 && !map.nearest({6, 0, 0}, {.side = .2f}));
    CHECK(!map.reaches({-3, 0, 0}, {3, 0, 0}) && map.reaches({-3, 0, 0}, {3, 0, 0}, {.keys = 4}));
    map.open(ground.door("Gate"), true);
    CHECK(map.reaches({-3, 0, 0}, {3, 0, 0}) && map.reaches({3, 0, 0}, {3, 5, 14}) && !map.reaches({3, 5, 14}, {3, 0, 0}) && !map.reaches({3, 0, 0}, {3, 5, 14}, {.links = 7}));
    ground.remove(map), map.finish();
    CHECK(map.nearest({6, 0, 0}, {.side = .2f})); // The column, which the level has as an obstacle.
    CHECK(map.nearest({-6, 0, 0})->kind == 0 && !map.reaches({3, 0, 0}, {3, 5, 14}) && map.reaches({-3, 0, 0}, {3, 0, 0}) && map.problems().empty());
    { // The same level as a ship, 100 metres away and turned around.
        const auto ship = map.platform({.at = {100, 0, 0}, .turn = {0, 0, 1, 0}});
        map.add({.points = points, .indices = indices}, {}, 1, ship);
        LevelGround deck(level, map, {.kinds = {"ground", "mud"}, .on = ship});
        map.finish();
        CHECK(map.nearest({106, 0, 0})->kind == 1 && map.nearest({106, 0, 0})->on == ship && !map.nearest({94, 0, 0}, {.side = .2f}) && !map.reaches({103, 0, 0}, {97, 0, 0}));
        map.open(deck.door("Gate"), true);
        CHECK(map.reaches({103, 0, 0}, {97, 0, 0}) && map.reaches({97, 0, 0}, {97, 5, -14}) && map.problems().empty());
        raysynapse::render::DebugLines lines;
        map.draw(lines, {.eye = {100, 5, 0}});
        CHECK(!lines.empty());
        map.remove(ship);
    }
    const auto wrong = [&](std::vector<raysynapse::stage::LevelProperty> properties) {
        level.nodes.back().properties = std::move(properties);
        Map other({.threads = 0});
        return refusal([&] { LevelGround(level, other, {.kinds = {"ground", "mud"}}); });
    };
    CHECK(wrong({says("ground", "lava")}).contains("The node Roof has the ground \"lava\""));
    CHECK(wrong({says("link", "Cellar")}).contains("no node with this name"));
    CHECK(wrong({says("link", "Gate"), says("seconds", "two")}).contains("has to be a number"));
    level.nodes.back().world[1] = glm::vec4(0);
    CHECK(wrong({says("door")}).contains("zero scale"));
}
#ifdef TEST_PHYSICS
void bodies() {
    namespace physics = raysynapse::physics;
    physics::World world;
    (void)world.add(physics::box({40, 1, 40}), {.at = {0, -.5f, 0}, .motion = physics::Motion::still});
    const std::vector<glm::vec3> points{{-20, 0, -20}, {20, 0, -20}, {-20, 0, 20}, {20, 0, 20}};
    const std::vector<std::uint32_t> indices{0, 2, 3, 0, 3, 1};
    Map map({.threads = 0});
    map.add({.points = points, .indices = indices}), map.finish();
    Bodies blocks(world, map);
    const auto crate = world.add(physics::box({2, 2, 2}), {.at = {0, 4, 0}, .motion = physics::Motion::moving, .mass = 50});
    blocks.add(crate, box({2, 2, 2}));
    const auto run = [&](int steps) {
        for (int i = 0; i < steps; ++i)
            world.step(), blocks.update(), map.update();
    };
    const auto free = [&](glm::vec3 at) { return bool(map.nearest(at, {.side = .5f})); };
    run(20);
    CHECK(free({0, 0, 0})); // It still falls.
    run(180);
    CHECK(!free({0, 0, 0}));
    world.velocity(crate, {8, 0, 0}), run(200);
    const auto at = world.where(crate).at;
    CHECK(at.x > 1 && !free({at.x, 0, 0}) && free({at.x - 3, 0, 0}));
    world.remove(crate), run(30);
    CHECK(free({at.x, 0, 0}) && map.problems().empty());
    // A body that rests beyond the tiles of its map is left out, until it comes back.
    Map fine({.body = {.radius = .05f, .height = .3f, .step = .08f}, .cell = .01f, .tile = 16, .threads = 0});
    const std::vector<glm::vec3> plate{{-1, 0, -1}, {1, 0, -1}, {-1, 0, 1}, {1, 0, 1}};
    fine.add({.points = plate, .indices = indices}), fine.finish();
    const auto post = world.add(physics::box({.5f, .5f, .5f}), {.at = {400000, 0, 0}, .motion = physics::Motion::still});
    Bodies far(world, fine);
    far.add(post, box({.5f, .5f, .5f}));
    const auto settle = [&] {
        for (int i = 0; i < 40; ++i)
            world.step(), far.update();
        fine.finish();
        return bool(fine.nearest({0, 0, 0}, {.side = .1f}));
    };
    CHECK(settle() && fine.problems().size() == 1 && fine.problems()[0].contains("A body at rest is no obstacle") && fine.problems()[0].contains("The maximum is 335541 m"));
    CHECK(world.place(post, {}));
    CHECK(!settle() && fine.problems().size() == 1);
}
#endif
} // namespace

int main() {
    models();
    terrain();
    levels();
#ifdef TEST_PHYSICS
    bodies();
#endif
    std::puts("navigation bridge tests passed");
}
