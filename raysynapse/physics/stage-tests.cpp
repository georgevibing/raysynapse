// Physics with what the renderer holds: shapes from models, objects that follow bodies, and levels. Pass a scene pack.
#include "scene.hpp"
#include "stage.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse;
using namespace raysynapse::physics;
using glm::vec3, glm::mat4;

int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label.c_str());
        ++failures;
    }
}
void near(double value, double expected, double within, const std::string& label) {
    check(std::abs(value - expected) <= within, label + ": " + std::to_string(value) + ", expected " + std::to_string(expected));
}
void refuses(const std::function<void()>& call, const std::string& part, const std::string& label) {
    try {
        call();
    } catch (const std::invalid_argument& error) {
        return check(std::string(error.what()).contains(part), label + " says \"" + error.what() + "\"");
    }
    check(false, label + " is accepted");
}
constexpr float sixtieth = 1.f / 60;

// A box of this size around its middle, in one draw, below a node that moves it up by `up`.
render::Scene boxModel(vec3 size, float up = 0) {
    render::Scene s;
    s.nodes.push_back({.name = "Box", .local = glm::translate(mat4(1), vec3(0, up, 0)), .world = glm::translate(mat4(1), vec3(0, up, 0))});
    for (int axis = 0; axis < 3; ++axis)
        for (const float side : {-1.f, 1.f}) {
            const auto base = std::uint32_t(s.vertices.size());
            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
            for (int i = 0; i < 4; ++i) {
                render::Vertex vertex{};
                vec3 at(0), normal(0);
                at[axis] = side * size[axis] / 2;
                at[u] = (i & 1 ? 1.f : -1.f) * size[u] / 2;
                at[v] = (i & 2 ? 1.f : -1.f) * size[v] / 2;
                normal[axis] = side;
                vertex.position = decltype(vertex.position)(at);
                vertex.normal = decltype(vertex.normal)(normal);
                vertex.tangent = {0, 0, 0, 1};
                vertex.tangent[u] = 1;
                vertex.color = glm::vec4(1);
                s.vertices.push_back(vertex);
            }
            for (const auto i : side > 0 ? std::array{0u, 1u, 3u, 0u, 3u, 2u} : std::array{0u, 3u, 1u, 0u, 2u, 3u})
                s.indices.push_back(base + i);
        }
    s.materials.emplace_back();
    s.draws.push_back({0, 0, 0, std::uint32_t(s.indices.size()), -size / 2.f, size / 2.f});
    return s;
}

void models() {
    const auto model = boxModel({2, 1, 3}, .5f);
    near(hull(model).volume(), 6, .1, "A hull of a box");
    near(box(model).minimum().y, 0, 1e-4, "The part of a model is at its place");
    const auto surface = mesh(model);
    check(surface.triangles() == 12 && !surface.solid(), "A mesh has the triangles of the model");
    near(surface.maximum().z, 1.5, 1e-3, "And its size");
    World world;
    world.add(surface, {.motion = Motion::still});
    const auto ball = world.add(physics::ball(.2f), {.at = {0, 4, 0}});
    const auto hit = world.ray({0, 5, 1}, {0, -10, 0});
    check(hit && std::abs(hit->at.y - 1) < 1e-3f, "Its triangles face outwards");
    for (int i = 0; i < 180; ++i)
        world.update(sixtieth);
    near(world.exact(ball).at.y, 1.2, .02, "A ball lies on the mesh of a model");
    const Id stone(3);
    const auto painted = world.add(mesh(model, std::span(&stone, 1)), {.at = {10, 0, 0}, .motion = Motion::still});
    const auto on = world.ray({10, 5, 1}, {0, -10, 0});
    check(on && on->body == painted && on->material == stone, "Its materials count");
    refuses([&] { (void)mesh(render::Scene{}); }, "no triangles", "An empty model");

    // Ground, in metres and in codes, also with sides that are no power of two.
    std::vector<float> metres;
    std::vector<std::uint16_t> codes;
    for (int z = 0; z < 21; ++z)
        for (int x = 0; x < 37; ++x)
            metres.push_back(float(x) * .5f), codes.push_back(std::uint16_t(x * 50));
    const render::Heights ground{.columns = 37, .rows = 21, .spacing = 2, .metres = metres}, coded{.columns = 37, .rows = 21, .spacing = 2, .codes = codes, .metresPerCode = .01f};
    for (const auto& one : {ground, coded}) {
        World hill;
        hill.add(heights(one), {.motion = Motion::still});
        for (const float x : {1.f, 35.f, 71.f}) {
            const auto down = hill.ray({x, 50, 39}, {0, -100, 0});
            check(bool(down), "The ground reaches to its edge");
            if (down)
                near(down->at.y, x * .25, .01, "The height of the ground");
        }
        check(!hill.ray({73, 50, 20}, {0, -100, 0}) && !hill.ray({20, 50, 41}, {0, -100, 0}), "And ends there");
    }
}

void props() {
    stage::Stage stage;
    const auto crate = stage.load(boxModel({1, 1, 1}), "crate");
    World world;
    world.add(physics::box({100, 1, 100}), {.at = {0, -.5f, 0}, .motion = Motion::still});
    Props props(world, stage);
    const auto place = glm::translate(mat4(1), vec3(1, 4, 0)) * glm::scale(mat4(1), vec3(2, 1, 1));
    const auto object = stage.spawn(crate, place);
    const auto body = props.add(object, physics::box({1, 1, 1}), {.mass = 10});
    near(world.exact(body).at.y, 4, 1e-5, "A body begins where its object is");
    const auto lamp = stage.spawn(crate, glm::translate(mat4(1), vec3(1, 5, 0)) * glm::scale(mat4(1), vec3(.1f)));
    props.follow(lamp, body);
    for (int i = 0; i < 180; ++i) {
        world.update(1.f / 100);
        props.show();
    }
    const auto at = stage.where(object);
    near(at[3].y, .5, .02, "The object lies on the ground");
    near(glm::length(vec3(at[0])), 2, 1e-4, "It keeps its scale");
    near(vec3(at[3] - glm::vec4(world.where(body).at, 1)).x, 0, 1e-6, "It is where the body is");
    near(stage.where(lamp)[3].y, 1.5, .03, "What follows a body keeps its place on it");
    check(props.objects(body).size() == 2, "A body has two objects");
    check(props.remove(body) && !stage.alive(object) && !stage.alive(lamp) && !world.alive(body), "Both go with the body");
    // An object that the game removed is forgotten, and its body stays.
    const auto other = stage.spawn(crate, glm::translate(mat4(1), vec3(0, 9, 0)));
    const auto left = props.add(other, physics::box({1, 1, 1}));
    stage.remove(other);
    world.update(sixtieth);
    world.update(sixtieth);
    props.show();
    check(props.objects(left).empty() && world.alive(left), "An object that is gone is forgotten");
    // Without a shape, what falls gets a hull and what stands gets its triangles.
    const auto third = props.add(stage.spawn(crate, glm::translate(mat4(1), vec3(20, 5, 0))), {.mass = 5});
    const auto fourth = props.add(stage.spawn(crate, glm::translate(mat4(1), vec3(30, 5, 0))), {.motion = Motion::still});
    near(world.shape(third).volume(), 1, .02, "The hull of a model on a stage");
    check(world.shape(fourth).triangles() == 12, "The triangles of a model on a stage");
    const auto top = world.ray({30, 9, 0}, {0, -9, 0});
    check(top && std::abs(top->at.y - 5.5f) < 1e-3f, "They face outwards");
    refuses([&] { (void)props.add(object, {.mass = 5}); }, "not on the stage", "An object that is gone");
    refuses([&] { (void)standOf(glm::rotate(glm::scale(mat4(1), vec3(3, 1, 1)), .5f, vec3(0, 0, 1))); }, "slants", "An object that slants");
    const auto mirror = standOf(glm::scale(mat4(1), vec3(1, 1, -2)));
    near(glm::determinant(glm::mat3(mirror.pose.matrix(mirror.scale))), -2, 1e-4, "A mirrored object stays one");
}

stage::LevelProperty text(std::string key, std::string value) {
    stage::LevelProperty p;
    p.key = std::move(key), p.type = stage::LevelProperty::Type::text, p.text = std::move(value);
    return p;
}
stage::LevelProperty number(std::string key, double value) {
    stage::LevelProperty p;
    p.key = std::move(key), p.type = stage::LevelProperty::Type::number, p.number = value;
    return p;
}
stage::LevelProperty flag(std::string key) {
    stage::LevelProperty p;
    p.key = std::move(key), p.flag = true;
    return p;
}
stage::LevelNode node(std::string name, int model, vec3 at, std::vector<stage::LevelProperty> properties = {}, float scale = 1) {
    stage::LevelNode n;
    n.name = std::move(name), n.model = model, n.properties = std::move(properties);
    n.local = n.world = glm::scale(glm::translate(mat4(1), at), vec3(scale));
    return n;
}
// Two rows of three bricks, one metre wide each, as a wall that breaks.
void shards() {
    stage::Stage stage;
    const auto brick = stage.load(boxModel({1, .5f, .4f}), "brick"), wall = stage.load(boxModel({3, 1, .4f}, .5f), "wall");
    World world;
    world.add(box({40, 1, 40}), {.at = {0, -.5f, 0}, .motion = Motion::still});
    Breakables things(world);
    Shards pictures(things, stage);
    const Pose at{{2, 0, 1}, glm::angleAxis(.5f, vec3(0, 1, 0))};
    std::vector<stage::Object> objects;
    for (int i = 0; i < 6; ++i)
        objects.push_back(stage.spawn(brick, (at * Pose{{float(i % 3) - 1, .25f + .5f * float(i / 3), 0}}).matrix()));
    const auto whole = stage.spawn(wall, at.matrix());
    const Cracks cracks(piecesOf(stage, objects, at));
    check(cracks.bonds().size() == 7, "Bricks from objects fit together: " + std::to_string(cracks.bonds().size()));
    const auto thing = things.add(cracks, {.strength = 10}, {.at = at.at, .turn = at.turn, .motion = Motion::still, .mass = 60});
    pictures.add(thing, objects, whole);
    refuses([&] { pictures.add(thing, std::span(objects).first(2)); }, "one object for each", "Too few objects");
    check(stage.visible(whole) && !stage.visible(objects[0]), "The wall is shown and its bricks wait");
    const auto frame = [&] {
        world.update(sixtieth);
        things.update(sixtieth);
        pictures.show();
    };
    frame();
    check(stage.visible(whole), "Nothing happens by itself");
    const auto before = world.save();
    const auto own = things.save();
    const auto then = stage.where(objects[4]);
    things.hit(things.body(thing), at.turn * vec3(0, 0, 90), at * vec3(0, .75f, -.2f));
    pictures.show();
    check(!stage.visible(whole) && stage.visible(objects[4]) && glm::distance(vec3(stage.where(objects[4])[3]), vec3(then[3])) < 1e-3f, "The bricks take its place where it stood");
    for (int i = 0; i < 90; ++i)
        frame();
    check(stage.where(objects[4])[3].y < .5f && glm::distance(vec3(stage.where(objects[4])[3]), things.where(thing, 4).at) < 1e-3f, "A brick falls with its body");
    check(things.load(before, own), "It goes back");
    pictures.show();
    check(stage.visible(whole) && !stage.visible(objects[4]), "And the wall is shown again");
    things.hit(things.body(thing), at.turn * vec3(0, 0, 90), at * vec3(0, .75f, -.2f));
    frame();
    world.remove(things.body(thing, 4));
    frame();
    check(!stage.visible(objects[4]), "A brick that is gone is not drawn");
    check(pictures.remove(thing) && !stage.alive(objects[0]) && !stage.alive(whole) && world.stats().bodies == 1, "All of it goes together");
}
void levels(const std::vector<std::byte>& pack) {
    stage::LevelFile file;
    file.models.push_back({"House", pack, {}});
    file.nodes = {node("House", 0, {0, 0, 0}), node("Same", 0, {100, 0, 0}, {}, 2), node("Picture", 0, {200, 0, 0}, {text("collider", "none")}),
                  node("Crate", 0, {300, 50, 0}, {number("mass", 25), text("material", "wood"), text("layer", "things")}),
                  node("Lift", 0, {400, 0, 0}, {flag("driven"), text("collider", "box")}), node("Exit", -1, {0, 5, 0}, {text("trigger", "exit")}, 3),
                  node("Empty", -1, {0, 0, 0})};
    enum class M { stone, wood };
    enum class L { world, things };
    const Settings settings{.materials = {{.id = M::stone, .name = "stone"}, {.id = M::wood, .name = "wood"}}, .layers = {{.id = L::world, .name = "world"}, {.id = L::things, .name = "things"}}};
    World world(settings);
    LevelBodies solid(file, world, {.firstTag = 1000});
    check(!solid.add(world), "Bodies wait for their shapes");
    int calls = 1;
    while (!solid.make(1))
        ++calls;
    check(calls >= 4, "Shapes are made one at a time, in " + std::to_string(calls) + " calls");
    while (!solid.add(world, 2)) {}
    check(world.stats().bodies == 5, "Five of seven nodes have a body, not " + std::to_string(world.stats().bodies));
    check(world.motion(solid.body(3)) == Motion::moving && world.motion(solid.body(4)) == Motion::driven && world.motion(solid.body(0)) == Motion::still, "They stand, fall and are driven");
    near(world.mass(solid.body(3)), 25, 1e-3, "The mass of the crate");
    check(!solid.body(2) && !solid.body(6), "A picture and an empty have none");
    check(world.tag(solid.body(5)) == 1005, "The tag is the number of the node");
    const auto trigger = world.shape(solid.body(5));
    near(trigger.maximum().x, 3, 1e-3, "A trigger is as large as its empty");
    near(world.shape(solid.body(1)).maximum().y, 2 * world.shape(solid.body(0)).maximum().y, .02, "A larger copy has a larger body");

    stage::Stage stage;
    stage::Level level(file);
    level.build(stage);
    Props props(world, stage);
    solid.follow(props, level, world);
    for (int i = 0; i < 30; ++i) {
        world.update(sixtieth);
        props.show();
    }
    check(stage.where(level.object(3))[3].y < 49.5f, "The crate of the level falls with its object");
    while (!solid.remove(world, 2)) {}
    check(world.stats().bodies == 0, "The level leaves again");
    check(solid.add(world) && world.stats().bodies == 5, "And comes back");

    // Things that break.
    {
        auto more = file;
        const auto size = hull(more.scene(0)).maximum() - hull(more.scene(0)).minimum();
        for (int copy = 0; copy < 2; ++copy) {
            const auto parent = std::int32_t(more.nodes.size());
            more.nodes.push_back(node("Tower", copy ? 0 : -1, {500 + 100 * copy, 0, 0}, {number("breaks", 40), text("material", "stone"), text("rubble", "things"), number("carries", 1e9)}));
            for (int i = 0; i < 3; ++i) {
                more.nodes.push_back(node("Piece", 0, {500 + 100 * copy, size.y * float(i), 0}));
                more.nodes.back().parent = parent;
            }
        }
        World place(settings);
        refuses([&] { LevelBodies made(more, place); }, "LevelRules::things", "A level that breaks without Breakables");
        Breakables things(place);
        LevelBodies parts(more, place, {.things = &things});
        while (!parts.make(1)) {}
        while (!parts.add(place, 3)) {}
        check(place.stats().bodies == 7 && things.whole(parts.thing(7)) && things.whole(parts.thing(11)) && !parts.thing(8), "Two towers of three pieces: " + std::to_string(place.stats().bodies));
        stage::Stage scene;
        stage::Level built(more);
        built.build(scene);
        Shards pictures(things, scene);
        parts.follow(pictures, built);
        check(scene.visible(built.object(8)) && !scene.visible(built.object(12)) && scene.visible(built.object(11)), "Pieces are shown at once, or when the whole one breaks");
        things.blast({600, size.y, 0}, 60, 1e9f);
        place.update(sixtieth), things.update(sixtieth);
        pictures.show();
        check(!things.whole(parts.thing(11)) && things.whole(parts.thing(7)) && scene.visible(built.object(12)) && !scene.visible(built.object(11)), "One of them breaks");
        while (!parts.remove(place, 2)) {}
        check(place.stats().bodies == 0 && !things.alive(parts.thing(7)), "The level leaves with all pieces");
    }

    const auto wrong = [&](stage::LevelNode bad, const std::string& part) {
        auto copy = file;
        copy.nodes.push_back(std::move(bad));
        refuses([&] { LevelBodies made(copy, world); }, part, "The node " + copy.nodes.back().name);
    };
    wrong(node("Round", 0, {}, {text("collider", "sphere")}), "Round has the collider \"sphere\"");
    {
        auto posts = file;
        posts.nodes = {node("Post", 0, {0, 0, 0}, {text("collider", "cylinder")}), node("Oval", 0, {100, 0, 0}, {text("collider", "cylinder")})};
        posts.nodes[1].world[0] *= 2;
        World place(settings);
        LevelBodies made(posts, place);
        check(made.make() && made.add(place), "Posts are cylinders");
        const auto whole = hull(posts.scene(0)), post = place.shape(made.body(0));
        near(post.maximum().y - post.minimum().y, whole.maximum().y - whole.minimum().y, .05, "A cylinder is as high as its model");
        near(post.maximum().x - post.minimum().x, post.maximum().z - post.minimum().z, 1e-3, "And round");
        const auto oval = place.shape(made.body(1));
        near(oval.maximum().x - oval.minimum().x, 2 * (whole.maximum().x - whole.minimum().x), .05, "One that is wider one way is a hull");
    }
    wrong(node("Mud", 0, {}, {text("material", "mud")}), "Settings::materials");
    wrong(node("Sky", 0, {}, {text("layer", "sky")}), "Settings::layers");
    wrong(node("Heavy", 0, {}, {number("mass", -1)}), "mass");
    wrong(node("Rock", 0, {}, {number("mass", 9), text("collider", "mesh")}), "hull, box or cylinder");
}
} // namespace

int main(int count, char** arguments) {
    try {
        models();
        props();
        shards();
        if (count > 1) {
            std::ifstream input(arguments[1], std::ios::binary | std::ios::ate);
            std::vector<std::byte> bytes(input ? std::size_t(input.tellg()) : 0);
            input.seekg(0);
            input.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()));
            check(!bytes.empty(), "The scene pack is there");
            levels(bytes);
        }
    } catch (const std::exception& error) {
        check(false, std::string("Stopped with ") + error.what());
    }
    if (!failures)
        std::puts("Physics on a stage: all checks passed");
    return failures ? 1 : 0;
}
