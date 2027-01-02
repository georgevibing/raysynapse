// Standalone checks for raysynapse/render/gameplay.hpp and
// raysynapse/animation/attachments.hpp. Links only RaySynapse::render. Failures throw,
// so Release builds check the same conditions as Debug builds.

#include <raysynapse/animation/attachments.hpp>
#include <raysynapse/render/gameplay.hpp>
#include <raysynapse/render/shadow-pages.hpp>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::render;
namespace game = raysynapse::render::game;

void check(bool pass, const char* message) {
    if (!pass)
        throw std::runtime_error(message);
}

template <class Error> std::string expect(auto&& attempt, const char* label) {
    try {
        attempt();
    } catch (const Error& error) {
        return error.what();
    } catch (const std::exception& other) {
        throw std::runtime_error(std::string(label) + ": wrong exception: " + other.what());
    }
    throw std::runtime_error(std::string(label) + ": expected an exception");
}
void reject(auto&& attempt, const char* label) {
    (void)expect<std::invalid_argument>(attempt, label);
}

glm::mat4 at(float x, float y, float z = 0, float s = 1) {
    return glm::scale(glm::translate(glm::mat4(1), {x, y, z}), glm::vec3(s));
}

const glm::vec3 corners[] = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
const std::uint32_t faces[] = {0, 1, 2, 0, 2, 3};

// One wall outside every pool, four two-part heroes (group root, two child
// meshes) and two single-mesh coins.
struct Fixture {
    Scene scene;
    std::vector<std::uint32_t> heroes, coins;
    std::uint32_t wall = 0, glass = 0;
};

Fixture fixture() {
    Fixture f;
    MeshBuilder b;
    auto solid = b.material({.name = "solid", .base = {.8f, .8f, .8f, 1}});
    auto glass = b.material({.name = "glass", .base = {1, 1, 1, .5f}, .blend = true});
    auto quad = b.geometry(triangles(corners, faces));
    f.wall = b.mesh(quad, solid, at(0, 0, -2, 6)).index();
    for (int k = 0; k < 4; ++k) {
        auto root = b.group(at(0, 0, -50));
        b.mesh(quad, solid, glm::scale(glm::mat4(1), glm::vec3(.4f)), root);
        b.mesh(quad, k == 3 ? glass : solid, at(0, 0, .5f, .2f), root);
        f.heroes.push_back(root.index());
    }
    for (int k = 0; k < 2; ++k)
        f.coins.push_back(b.mesh(quad, solid, at(0, 0, -50, .5f)).index());
    f.scene = b.finish();
    f.glass = glass.index();
    return f;
}

std::vector<unsigned> drawsOf(const game::World& world, const game::Actor& actor) {
    std::vector<unsigned> out;
    for (unsigned d = 0; d < world.scene().draws.size(); ++d)
        if (auto a = world.actor(d); a && *a == actor)
            out.push_back(d);
    return out;
}

ViewInput view(Sampling sampling = Sampling::single) {
    return {.camera = {{0, 0, 10}, {0, 0, -1}, 1.2f, 1.f, .1f, 100.f},
            .width = 64,
            .height = 64,
            .sampling = sampling};
}

bool queued(const auto& frame, unsigned id) {
    return std::ranges::find(frame.opaque, id) != frame.opaque.end() ||
           std::ranges::find(frame.transparent, id) != frame.transparent.end();
}

// Records the effective style of every draw. Caster states are filled as in
// gpu::Pipeline, so they can drive a shadow page set without a device.
struct Classified : FramePacket<0> {
    std::vector<int> blend; // -1 when disabled.
    std::vector<shadows::State> casters;
    void size(std::size_t draws) {
        blend.assign(draws, -2);
        casters.resize(draws);
    }
    void classify(unsigned id, bool enabled, const Material&, const DrawStyle& style) {
        blend[id] = enabled ? (style.blend ? 1 : 0) : -1;
        casters[id] = {enabled, style.castsShadow, style.padding, false};
    }
};

void lifecycle() {
    auto f = fixture();
    game::World world(f.scene);
    auto heroes = world.pool(f.heroes);
    auto coins = world.pool(f.coins);
    check(world.capacity(heroes) == 4 && world.capacity(coins) == 2 && world.live(heroes) == 0, "capacity");
    for (auto r : f.heroes)
        check(!f.scene.nodes[r].visible, "pool hides inactive slots");

    const auto before = world.revision();
    auto a = world.spawn(heroes, at(-3, 1), {.layers = 1u});
    check(world.alive(a) && world.node(a) == f.heroes[0], "lowest slot spawns first");
    check(!f.scene.nodes[f.heroes[0]].visible && f.scene.nodes[f.heroes[0]].world == at(0, 0, -50) &&
              world.revision() == before,
          "spawn is staged until update");
    world.update();
    check(f.scene.nodes[f.heroes[0]].visible && f.scene.nodes[f.heroes[0]].world == at(-3, 1) &&
              f.scene.nodes[f.heroes[0] + 1].world == at(-3, 1) * glm::scale(glm::mat4(1), glm::vec3(.4f)) &&
              world.revision() != before,
          "update commits roots and descendants");
    const auto settled = world.revision();
    world.update();
    check(world.revision() == settled, "an idle update keeps the revision");

    for (int k = 1; k < 4; ++k)
        (void)world.spawn(heroes, at(-3.f + 2.f * float(k), 1));
    check(world.live(heroes) == 4 && !world.trySpawn(heroes, at(0, 0)), "full pool returns no value");
    (void)expect<std::length_error>([&] { (void)world.spawn(heroes, at(0, 0)); }, "spawn on full pool");

    // Malformed input leaves the actor unchanged.
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    auto broken = at(1, 1);
    broken[3].x = nan;
    reject([&] { world.move(a, broken); }, "nonfinite move");
    reject([&] { world.move(a, glm::scale(glm::mat4(1), {-1, 1, 1})); }, "mirrored move");
    auto projective = at(1, 1);
    projective[0].w = .5f;
    reject([&] { world.move(a, projective); }, "projective move");
    reject([&] { world.style(a, {.opacity = 2}); }, "opacity range");
    reject([&] { world.style(a, {.tint = {-1, 1, 1}}); }, "tint range");
    reject([&] { world.style(a, {.flash = {nan, 0, 0}}); }, "nonfinite flash");
    reject([&] { (void)world.spawn(coins, at(0, 0), {.opacity = -.1f}); }, "spawn style");
    check(world.local(a) == at(-3, 1) && world.style(a) == game::Style{} && world.live(coins) == 0,
          "rejected calls do not mutate");

    // Stale, foreign and default handles.
    const auto slot = world.node(a);
    world.destroy(a);
    check(!world.alive(a) && world.live(heroes) == 3, "destroy");
    reject([&] { world.move(a, at(0, 0)); }, "stale move");
    reject([&] { world.destroy(a); }, "double destroy");
    reject([&] { (void)world.node(a); }, "stale node");
    auto again = world.spawn(heroes, at(3, -1));
    check(world.node(again) == slot && again != a && again.version() == a.version() + 1 && !world.alive(a),
          "respawn reuses the slot with a new generation");
    check(!world.alive(game::Actor{}), "default actor");
    reject([&] { world.style(game::Actor{}, {}); }, "default actor style");
    reject([&] { (void)world.spawn(game::Pool{}, at(0, 0)); }, "default pool");

    auto g = fixture();
    game::World other(g.scene);
    auto theirs = other.pool(g.coins);
    auto stranger = other.spawn(theirs, at(0, 0));
    check(!world.alive(stranger), "foreign actor is not alive here");
    reject([&] { world.destroy(stranger); }, "foreign actor");
    reject([&] { (void)world.spawn(theirs, at(0, 0)); }, "foreign pool");
    check(other.alive(stranger), "owner still accepts it");

    // Draw lookup resolves the current occupant only.
    world.update();
    const auto parts = drawsOf(world, again);
    check(parts.size() == 2 && f.scene.draws[parts[0]].node == slot + 1, "draws of a slot");
    check(!world.actor(f.wall), "scene draws have no actor");
    reject([&] { (void)world.actor(f.scene.draws.size()); }, "draw out of range");
}

void pools() {
    MeshBuilder b;
    auto solid = b.material({});
    auto quad = b.geometry(triangles(corners, faces));
    auto hero = [&](std::optional<MeshBuilder::NodeId> parent = {}) {
        auto root = b.group(glm::mat4(1), parent);
        b.mesh(quad, solid, glm::mat4(1), root);
        b.mesh(quad, solid, at(0, 0, 1), root);
        return root;
    };
    const auto a = hero().index(), c = hero().index();
    auto odd = b.group();
    b.mesh(quad, solid, glm::mat4(1), odd);
    const auto lonely = b.group().index();
    auto outer = b.group();
    const auto nested = hero(outer).index();
    auto shifted = b.group();
    b.mesh(quad, solid, glm::mat4(1), shifted);
    b.mesh(quad, solid, at(0, 0, 1), shifted);
    auto partner = b.geometry(triangles(corners, faces));
    auto other = b.group();
    b.mesh(quad, solid, glm::mat4(1), other);
    b.mesh(partner, solid, at(0, 0, 1), other);
    auto scene = b.finish();
    game::World world(scene);

    reject([&] { (void)world.pool({}); }, "empty pool");
    const std::uint32_t outside[] = {static_cast<std::uint32_t>(scene.nodes.size())};
    reject([&] { (void)world.pool(outside); }, "root out of range");
    const std::uint32_t twice[] = {a, a};
    reject([&] { (void)world.pool(twice); }, "repeated root");
    const std::uint32_t mismatch[] = {a, odd.index()};
    reject([&] { (void)world.pool(mismatch); }, "different node trees");
    const std::uint32_t geometry[] = {a, other.index()};
    reject([&] { (void)world.pool(geometry); }, "different geometry ranges");
    const std::uint32_t none[] = {lonely};
    reject([&] { (void)world.pool(none); }, "slot without draws");
    const std::uint32_t overlap[] = {outer.index(), nested};
    reject([&] { (void)world.pool(overlap); }, "nested roots in one pool");
    check(scene.nodes[a].visible && scene.nodes[nested].visible, "failed pools change nothing");

    const std::uint32_t pair[] = {a, c, shifted.index()};
    auto first = world.pool(pair);
    check(world.capacity(first) == 3, "matching topology accepted");
    const std::uint32_t child[] = {a + 1};
    reject([&] { (void)world.pool(child); }, "root inside an existing slot");
    const std::uint32_t inner[] = {nested};
    auto second = world.pool(inner);
    const std::uint32_t container[] = {outer.index()};
    reject([&] { (void)world.pool(container); }, "root containing an existing slot");
    check(world.capacity(second) == 1 && first != second, "multiple pools on one world");

    // A slot root under a scene parent takes locals relative to that parent.
    scene.nodes[outer.index()].local = at(5, 0);
    world.update();
    auto x = world.spawn(second, at(1, 0));
    world.update();
    check(scene.nodes[nested].world == at(6, 0), "parented slot");
    scene.nodes[outer.index()].local = glm::scale(glm::mat4(1), glm::vec3(1e10f));
    world.update();
    reject([&] { world.move(x, at(0, 0, 0, 1e5f)); }, "parent product overflow");
}

void visibility() {
    auto f = fixture();
    game::World world(f.scene, 1u);
    auto heroes = world.pool(f.heroes);
    auto coins = world.pool(f.coins);
    auto lit = world.spawn(heroes, at(-3, 1));
    auto tinted = world.spawn(heroes, at(-1, 1),
                              {.tint = {1, .5f, .5f}, .flash = {1, 0, 0}, .layers = 1u, .unlit = true});
    auto hidden = world.spawn(heroes, at(1, 1), {.visible = false});
    auto glassy = world.spawn(heroes, at(3, 1));
    auto ghost = world.spawn(coins, at(-2, -2, 0, .5f), {.layers = 2u});
    auto faded = world.spawn(coins, at(2, -2, 0, .5f), {.opacity = .5f});
    world.update();
    check(!f.scene.nodes[world.node(hidden)].visible, "hidden actors clear the root node");

    Renderer<> renderer(f.scene);
    game::Picker picker(world);
    picker.refit();
    for (std::uint32_t mask : {0u, 1u, 2u, 3u}) {
        const auto& frame = renderer.prepare(view(), {}, world.policy(mask));
        for (unsigned d = 0; d < f.scene.draws.size(); ++d) {
            check(queued(frame, d) == world.visible(d, mask), "render and gameplay visibility agree");
            const auto& bounds = f.scene.draws[d];
            const auto center = glm::vec3(f.scene.nodes[bounds.node].world *
                                          glm::vec4((bounds.minimum + bounds.maximum) * .5f, 1));
            const Ray down{center + glm::vec3(0, 0, 5), {0, 0, -1}, 20};
            const auto hit = picker.raycast(down, mask, [&](std::size_t id) { return id != d; });
            check(hit.has_value() == world.visible(d, mask), "picking and rendering agree per draw");
            check(game::same(hit, picker.linear(down, mask, [&](std::size_t id) { return id != d; })),
                  "indexed and linear agree per draw");
        }
    }
    const auto& frame = renderer.prepare(view(), {}, world.policy(1));
    const auto tintedDraw = drawsOf(world, tinted)[0], litDraw = drawsOf(world, lit)[0];
    check(frame.instances[tintedDraw].base == glm::vec4(.8f, .4f, .4f, 1) &&
              glm::vec3(frame.instances[tintedDraw].emissive) == glm::vec3(1, 0, 0) &&
              frame.instances[tintedDraw].detail.w == 1,
          "tint, flash and unlit");
    check(frame.instances[litDraw].base == glm::vec4(.8f, .8f, .8f, 1) &&
              frame.instances[litDraw].detail.w == 0,
          "default style keeps the material");

    // A half-faded opaque coin moves to the transparent path without shadows.
    const auto fadedDraw = drawsOf(world, faded)[0];
    const auto glassDraw = drawsOf(world, glassy)[1];
    check(std::ranges::find(frame.transparent, fadedDraw) != frame.transparent.end() &&
              std::ranges::find(frame.opaque, fadedDraw) == frame.opaque.end() &&
              frame.instances[fadedDraw].base.a == .5f,
          "faded actor is transparent");
    check(std::ranges::find(frame.transparent, glassDraw) != frame.transparent.end(), "authored blend kept");

    const ShadowView sun{glm::orthoRH_ZO(-10.f, 10.f, -10.f, 10.f, .1f, 50.f) *
                         glm::lookAtRH(glm::vec3(0, 0, 20), glm::vec3(0), glm::vec3(0, 1, 0))};
    Renderer<1> shadowed(f.scene);
    const auto& lightFrame = shadowed.prepare(view(), {sun}, world.policy(1));
    const auto& casters = lightFrame.shadows[0];
    check(std::ranges::find(casters, fadedDraw) == casters.end() &&
              std::ranges::find(casters, litDraw) != casters.end(),
          "faded actor casts no shadow");

    // A derived packet's classify sees the effective blend.
    Renderer<0, Classified> classified(f.scene);
    classified.output().size(f.scene.draws.size());
    const auto& seen = classified.prepare(view(), {}, world.policy(1));
    check(seen.blend[fadedDraw] == 1 && seen.blend[litDraw] == 0 && seen.blend[glassDraw] == 1 &&
              seen.blend[drawsOf(world, ghost)[0]] == -1,
          "classify relays effective blend");

    // Opacity zero hides like visible = false. The default policy still
    // honours node visibility, so inactive and hidden slots stay hidden.
    world.style(faded, {.opacity = 0});
    world.update();
    check(!f.scene.nodes[world.node(faded)].visible, "zero opacity hides the node");
    const auto& plain = renderer.prepare(view());
    check(!queued(plain, fadedDraw) && !queued(plain, drawsOf(world, hidden)[0]) &&
              queued(plain, fadedDraw - 1),
          "default policy respects gameplay node visibility");
    check(plain.instances[tintedDraw].base == glm::vec4(.8f, .8f, .8f, 1), "default policy ignores styles");

    // Scene draws follow sceneLayers in both consumers.
    world.sceneLayers(2u);
    const auto& onlyActors = renderer.prepare(view(), {}, world.policy(1));
    check(!queued(onlyActors, f.wall) && !world.visible(f.wall, 1), "scene layers");
    const Ray centre{{0, 0, 5}, {0, 0, -1}, 20};
    check(!picker.raycast(centre, 1) && picker.raycast(centre, 2)->draw == f.wall, "scene layers in picks");
}

void temporal() {
    auto f = fixture();
    game::World world(f.scene);
    auto heroes = world.pool(f.heroes);
    auto a = world.spawn(heroes, at(-3, 1));
    auto c = world.spawn(heroes, at(-1, 1));
    world.update();
    Renderer<> first(f.scene), second(f.scene);
    const auto input = view(Sampling::temporal);
    (void)first.prepare(input, {}, world.policy(~0u));
    (void)second.prepare(input, {}, world.policy(~0u));
    const auto ad = drawsOf(world, a)[0], cd = drawsOf(world, c)[0];
    const auto x = [](const glm::mat4& m) { return m[3].x; };

    world.move(a, at(-2.9f, 1));
    world.move(c, at(-.9f, 1));
    world.update();
    {
        const auto& one = first.prepare(input, {}, world.policy(~0u));
        const auto& two = second.prepare(input, {}, world.policy(~0u));
        check(!one.view.reset && !two.view.reset, "steady camera");
        check(x(one.instances[ad].previous) == -3 && x(one.instances[ad].world) == -2.9f &&
                  x(two.instances[cd].previous) == -1,
              "continuous motion keeps history");
    }

    // Respawn into the same slot. Only the first view renders this frame.
    world.destroy(a);
    auto b = world.spawn(heroes, at(3, 1));
    check(drawsOf(world, b)[0] == ad, "same slot reused");
    world.move(c, at(-.8f, 1));
    world.update();
    {
        const auto& one = first.prepare(input, {}, world.policy(~0u));
        check(!one.view.reset && one.instances[ad].previous == one.instances[ad].world &&
                  x(one.instances[ad].world) == 3,
              "respawn restarts history");
        check(x(one.instances[cd].previous) == -.9f, "other actors keep history");
    }

    world.move(b, at(3.1f, 1));
    world.move(c, at(-.7f, 1));
    world.update();
    {
        const auto& one = first.prepare(input, {}, world.policy(~0u));
        check(x(one.instances[ad].previous) == 3 && x(one.instances[ad].world) == 3.1f,
              "history resumes after a respawn");
        const auto& two = second.prepare(input, {}, world.policy(~0u));
        check(!two.view.reset && two.instances[ad].previous == two.instances[ad].world,
              "a view that missed the respawn still restarts it");
        check(x(two.instances[cd].previous) == -.9f && x(two.instances[cd].world) == -.7f,
              "that view keeps its own history for other actors");
        check(two.instances[f.wall].previous == two.instances[f.wall].world, "static draws");
    }

    world.move(b, at(0, -1), game::Motion::teleport);
    world.move(c, at(-.6f, 1));
    world.update();
    for (auto* renderer : {&first, &second}) {
        const auto& frame = renderer->prepare(input, {}, world.policy(~0u));
        check(frame.instances[ad].previous == frame.instances[ad].world &&
                  x(frame.instances[cd].previous) == -.7f,
              "teleport restarts only the teleported actor");
    }
    world.update();
    const auto& idle = first.prepare(input, {}, world.policy(~0u));
    check(idle.instances[ad].previous == idle.instances[ad].world && x(idle.instances[ad].world) == 0,
          "idle frame");

    // Policies without history keep the old behaviour.
    world.move(b, at(.5f, -1));
    world.update();
    const auto& legacy = first.prepare(input);
    check(x(legacy.instances[ad].previous) == 0 && x(legacy.instances[ad].world) == .5f,
          "default policy history");
}

void picking() {
    auto f = fixture();
    game::World world(f.scene);
    auto heroes = world.pool(f.heroes);
    auto coins = world.pool(f.coins);
    std::vector<game::Actor> actors;
    for (int k = 0; k < 4; ++k)
        actors.push_back(world.spawn(heroes, at(-3.f + 2.f * float(k), 1), {.layers = k % 2 ? 2u : 1u}));
    auto coin = world.spawn(coins, at(0, -2, 0, .5f));
    world.update();

    game::Picker picker(world);
    const Ray centre{{0, 0, 5}, {0, 0, -1}, 20};
    const auto never = expect<std::logic_error>([&] { (void)picker.raycast(centre, 1); }, "no tree yet");
    check(never.find("refit") != std::string::npos && picker.stale(), "no tree diagnostic");
    picker.refit();
    check(!picker.stale() && picker.stats().draws == 1 + 8 + 1, "inactive slots stay out of the tree");

    const auto compare = [&](const char* label) {
        int hits = 0;
        const auto camera = view().camera;
        for (std::uint32_t mask : {1u, 2u, 3u, ~0u})
            for (int i = 0; i <= 40; ++i)
                for (int j = 0; j <= 40; ++j) {
                    const auto ray = camera.ray(float(i) / 40, float(j) / 40);
                    const Ray parallel{{-5 + .25f * float(i), -5 + .25f * float(j), 5}, {0, 0, -1}, 20};
                    for (const auto& r : {*ray, parallel}) {
                        const auto indexed = picker.raycast(r, mask);
                        if (!game::same(indexed, picker.linear(r, mask)))
                            throw std::runtime_error(std::string(label) +
                                                     ": indexed and linear picks differ");
                        if (mask == ~0u && !game::same(indexed, raycast(f.scene, r)))
                            throw std::runtime_error(std::string(label) +
                                                     ": picker and scene raycast differ");
                        hits += indexed.has_value();
                    }
                }
        check(hits > 1000, label);
    };
    compare("before moving");

    const Ray onHero{{-1, 1, 5}, {0, 0, -1}, 20};
    auto hit = picker.raycast(onHero, 3);
    check(hit && world.actor(hit->draw) == actors[1] && hit->distance == 4.5f, "front part of hero 1");
    check(!picker.raycast(onHero, 1) || picker.raycast(onHero, 1)->draw == f.wall, "layer filter");
    const auto front = hit->draw;
    auto behind = picker.raycast(onHero, 3, [&](std::size_t d) { return d == front; });
    check(behind && behind->draw == front - 1 && behind->distance == 5, "ignore predicate");
    check(game::same(behind, picker.linear(onHero, 3, [&](std::size_t d) { return d == front; })),
          "filtered reference");

    // Equal distances resolve to the lowest draw in both paths.
    world.move(actors[2], at(-3, 1));
    world.update();
    const auto old = expect<std::logic_error>([&] { (void)picker.raycast(centre, 1); }, "stale after a move");
    check(old.find("stale") != std::string::npos && picker.stale(), "stale diagnostic");
    const auto builds = picker.rebuildCount();
    picker.refit();
    check(picker.rebuildCount() == builds && !picker.stale(), "moves keep the tree shape");
    compare("after a refit");
    picker.rebuild();
    check(picker.rebuildCount() == builds + 1, "explicit rebuild");
    compare("after a rebuild");
    const Ray tie{{-3, 1, 5}, {0, 0, -1}, 20};
    hit = picker.raycast(tie, 3);
    check(hit && hit->draw == drawsOf(world, actors[0])[1] && game::same(hit, picker.linear(tie, 3)),
          "deterministic tie");

    for (std::size_t k = 0; k < actors.size(); ++k) {
        const auto t = float(k);
        world.move(actors[k], at(2.5f - 1.7f * t, -1.f + .9f * t, .3f * t));
    }
    world.destroy(coin);
    world.update();
    const auto shaped = picker.rebuildCount();
    picker.refit();
    check(picker.rebuildCount() == shaped + 1 && picker.stats().draws == 1 + 8,
          "deactivation rebuilds the tree");
    compare("after moving");

    // Replace one active slot with another in a single update. The draw count
    // is unchanged, so only a per-draw comparison can notice the swap.
    auto early = world.spawn(coins, at(-4, 4, 1, .5f));
    world.update();
    picker.refit();
    auto late = world.spawn(coins, at(4, -4, 1, .5f));
    world.destroy(early);
    world.update();
    picker.refit();
    hit = picker.raycast({{4, -4, 5}, {0, 0, -1}, 20}, 1);
    check(hit && world.actor(hit->draw) == late, "swapped slots are found");
    compare("after a swap");
    world.destroy(late);
    world.update();
    picker.refit();
    auto fresh = world.spawn(coins, at(4, 4, 1, .5f));
    world.update();
    picker.refit();
    compare("after respawn");
    hit = picker.raycast({{4, 4, 5}, {0, 0, -1}, 20}, 1);
    check(hit && world.actor(hit->draw) == fresh, "picked respawned actor");

    // Style changes need no refit. Picks follow the committed look.
    const auto settled = world.revision();
    world.style(fresh, {.visible = false});
    check(picker.raycast({{4, 4, 5}, {0, 0, -1}, 20}, 1).has_value(), "staged style not yet visible");
    world.update();
    check(world.revision() == settled && !picker.stale(), "style update keeps the tree");
    check(!picker.raycast({{4, 4, 5}, {0, 0, -1}, 20}, 1) ||
              !world.actor(picker.raycast({{4, 4, 5}, {0, 0, -1}, 20}, 1)->draw),
          "hidden actor is not picked");

    // Malformed rays.
    reject([&] { (void)picker.raycast({{0, 0, 5}, {0, 0, -2}, 20}, 1); }, "non-unit direction");
    reject(
        [&] {
            (void)picker.raycast({{std::numeric_limits<float>::quiet_NaN(), 0, 5}, {0, 0, -1}, 20}, 1);
        },
        "nonfinite origin");
    reject([&] { (void)picker.raycast({{0, 0, 5}, {0, 0, -1}, 0}, 1); }, "zero reach");

    // Nonfinite bounds disable the picker until a valid refit.
    const auto saved = f.scene.nodes[f.wall].local;
    f.scene.nodes[f.wall].local = glm::scale(glm::mat4(1), glm::vec3(1e30f));
    world.update();
    const auto why = expect<std::invalid_argument>([&] { picker.refit(); }, "nonfinite bounds");
    check(why.find("Draw 0") != std::string::npos, "bounds diagnostic names the draw");
    expect<std::logic_error>([&] { (void)picker.raycast(centre, 1); }, "failed refit");
    f.scene.nodes[f.wall].local = saved;
    world.update();
    picker.refit();
    compare("after recovery");

    // Topology changes are rejected everywhere until restored.
    f.scene.nodes.push_back({});
    reject([&] { (void)picker.raycast(centre, 1); }, "picker topology");
    reject([&] { (void)picker.linear(centre, 1); }, "linear topology");
    reject([&] { world.update(); }, "world topology");
    f.scene.nodes.pop_back();
    world.update();
    picker.refit();
    compare("after topology recovery");

    // A world with no pools picks its scene draws.
    auto g = fixture();
    game::World still(g.scene, ~0u);
    game::Picker plain(still);
    plain.refit();
    check(plain.raycast(centre, 1)->draw == g.wall &&
              game::same(plain.raycast(centre, 1), raycast(g.scene, centre)),
          "nonpooled world");
}

// A failed update writes nothing and keeps its changes staged.
void recovery() {
    auto f = fixture();
    game::World world(f.scene);
    auto heroes = world.pool(f.heroes);
    auto a = world.spawn(heroes, at(-3, 1));
    world.update();
    game::Picker picker(world);
    picker.refit();

    const auto root = world.node(a), part = root + 1;
    const auto authored = f.scene.nodes[part].local;
    const auto settled = world.revision();
    world.move(a, at(3, 1));
    f.scene.nodes[part].local = glm::scale(glm::mat4(1), glm::vec3(0));
    reject([&] { world.update(); }, "singular child");
    check(f.scene.nodes[root].world == at(-3, 1) && f.scene.nodes[root].local == at(-3, 1) &&
              world.revision() == settled && !picker.stale(),
          "failed update writes nothing");
    f.scene.nodes[part].local = authored;
    world.update();
    check(f.scene.nodes[root].world == at(3, 1) && picker.stale(), "staged move survives the failure");
    picker.refit();

    const auto parent = f.scene.nodes[part].parent;
    f.scene.nodes[part].parent = -1;
    reject([&] { world.update(); }, "edited parent");
    f.scene.nodes[part].parent = parent;
    world.update();
    check(!picker.stale(), "restored parent");

    // Retarget the wall draw to a valid node, so only the recorded topology
    // can reveal the edit.
    auto& draw = f.scene.draws[0];
    const auto node = draw.node;
    draw.node = part;
    reject([&] { world.update(); }, "edited draw node");
    reject([&] { (void)world.pool(f.coins); }, "pool with an edited draw node");
    check(f.scene.nodes[f.coins[0]].visible, "the refused pool hides nothing");
    draw.node = node;
    world.update();
    check(!picker.stale(), "restored draw node");
    check(world.capacity(world.pool(f.coins)) == 2, "pool accepted after the repair");
}

void replacement() {
    auto f = fixture();
    Renderer<> renderer(f.scene);
    const auto input = view(Sampling::temporal);
    game::Pool oldPool;
    game::Actor oldActor;
    {
        game::World world(f.scene);
        oldPool = world.pool(f.heroes);
        oldActor = world.spawn(oldPool, at(-3, 1));
        world.update();
        check(world.alive(oldActor), "first World");
        (void)renderer.prepare(input, {}, world.policy(1));
    }
    game::World world(f.scene);
    auto heroes = world.pool(f.heroes);
    auto b = world.spawn(heroes, at(3, 1));
    // Slot and generation match, so only the World identity tells them apart.
    check(oldActor.slot() == b.slot() && oldActor.version() == b.version() && oldActor != b &&
              oldPool != heroes,
          "handles carry their World identity");
    check(!world.alive(oldActor), "an actor does not survive its World");
    reject([&] { world.move(oldActor, at(0, 0)); }, "actor of a destroyed World");
    reject([&] { (void)world.spawn(oldPool, at(0, 0)); }, "pool of a destroyed World");
    check(world.live(heroes) == 1 && world.local(b) == at(3, 1), "old handles change nothing");
    world.update();
    const auto& frame = renderer.prepare(input, {}, world.policy(1));
    const auto d = drawsOf(world, b)[0];
    check(!frame.view.reset && frame.instances[d].previous == frame.instances[d].world,
          "a replacement World restarts history on a shared renderer");

    auto other = fixture();
    Renderer<> wrong(other.scene);
    reject([&] { (void)wrong.prepare(input, {}, world.policy(1)); }, "policy of another scene");
}

void cutouts() {
    MeshBuilder b;
    auto leaf = b.material({.name = "leaf", .cutoff = .4f});
    const std::uint32_t roots[] = {b.mesh(triangles(corners, faces), leaf).index()};
    auto scene = b.finish();
    game::World world(scene);
    auto pool = world.pool(roots);
    auto a = world.spawn(pool, glm::mat4(1), {.opacity = .5f});
    world.update();
    Renderer<> renderer(scene);
    const auto& frame = renderer.prepare(view(), {}, world.policy(1));
    check(frame.transparent.size() == 1 && frame.instances[0].base.a == .5f &&
              frame.instances[0].surface.w == .4f * .5f && scene.materials[0].cutoff == .4f,
          "a fade keeps the authored cutout mask");
    world.style(a, {});
    world.update();
    (void)renderer.prepare(view(), {}, world.policy(1));
    check(frame.opaque.size() == 1 && frame.transparent.empty() && frame.instances[0].surface.w == .4f,
          "full opacity restores the opaque path");
}

// Cached shadow pages follow a fade. Draw 0 is the actor, draw 1 a static wall.
void shadowCache() {
    MeshBuilder b;
    auto solid = b.material({});
    auto quad = b.geometry(triangles(corners, faces));
    const std::uint32_t roots[] = {b.mesh(quad, solid).index()};
    b.mesh(quad, solid, at(0, 0, -1, 2));
    auto scene = b.finish();
    game::World world(scene);
    const auto actor = world.spawn(world.pool(roots), glm::mat4(1));
    Renderer<0, Classified> renderer(scene);
    renderer.output().size(scene.draws.size());

    shadows::Options options;
    options.directional = true;
    shadows::Set pages;
    const auto frame = [&](float opacity) {
        world.style(actor, {.opacity = opacity});
        world.update();
        const auto& packet = renderer.prepare(view(), {}, world.policy(1));
        check(packet.blend[0] == (opacity < 1 ? 1 : 0) && packet.casters[0].visible &&
                  packet.casters[0].castsShadow == (opacity == 1) && packet.casters[1].castsShadow,
              "caster states follow the fade");
        pages.build(75, 128, options, scene, packet.instances, packet.casters, {}, {0, 0, 1}, {0, 0, 0},
                    {0, 0, 0}, 4, packet.view);
    };
    const auto redraws = [&](unsigned id) {
        return std::ranges::any_of(pages.updates(), [&](const shadows::Update& page) {
            return std::ranges::find(page.draws, id) != page.draws.end();
        });
    };
    const auto cached = [&] { return pages.stats().updates == 0 && pages.stats().hits > 0; };

    frame(1);
    check(pages.stats().updates > 0 && redraws(0) && redraws(1), "first frame fills the pages");
    frame(1);
    check(cached(), "an opaque actor keeps warm pages");
    frame(.2f);
    check(pages.stats().updates > 0 && !redraws(0) && redraws(1),
          "a fade redraws its pages without the actor");
    frame(.2f);
    check(cached(), "a steady fade keeps warm pages");
    frame(1);
    check(pages.stats().updates > 0 && redraws(0), "full opacity returns the actor to its pages");

    // A host shader can cut coverage from its parameters, so they invalidate pages too.
    auto& material = scene.materials[scene.draws[0].material];
    material.parameters = {.5f, 0, 0, 0};
    frame(1);
    check(cached(), "stock materials ignore parameters");
    const auto untouched = glm::transpose(glm::inverse(renderer.output().instances[0].world))[3];
    check(renderer.output().instances[0].inverseTranspose[3] == untouched, "stock instances keep their data");
    material.shader = 0;
    frame(1);
    check(pages.stats().updates > 0 && redraws(0) &&
              renderer.output().instances[0].inverseTranspose[3] == material.parameters,
          "parameters reach the instance");
    frame(1);
    check(cached(), "steady parameters keep warm pages");
    material.parameters.x = .6f;
    frame(1);
    check(pages.stats().updates > 0 && redraws(0), "changed parameters redraw the shadow");
    for (const auto change : {+[](Material& m) { m.roughness = .25f; }, +[](Material& m) { m.metallic = .5f; },
                              +[](Material& m) { m.base.r = .5f; }, +[](Material& m) { m.emissive.g = 2; },
                              +[](Material& m) { m.coat = .5f; }, +[](Material& m) { m.orm = 0; }}) {
        change(material);
        frame(1);
        check(pages.stats().updates > 0 && redraws(0), "any input of a host shader redraws the shadow");
        frame(1);
        check(cached(), "a steady host surface keeps warm pages");
    }
    material.shader = -1;
    material.orm = -1;
    frame(1);
    check(renderer.output().instances[0].inverseTranspose[3] == untouched, "the stock surface restores its matrix");
    material.roughness = .75f;
    frame(1);
    check(cached(), "a stock caster ignores roughness");
    material.shader = 0;
    material.parameters.x = std::numeric_limits<float>::quiet_NaN();
    reject([&] { frame(1); }, "nonfinite parameters");
}

void attachments() {
    using raysynapse::animation::attachment;
    const std::array joints{glm::mat4(1), at(0, 1, 0), glm::rotate(at(0, 2, 0), .5f, glm::vec3(0, 0, 1))};
    const auto actor = at(5, 0, -1), offset = at(.1f, 0, 0);
    check(attachment(actor, joints, 2u, offset) == actor * joints[2] * offset, "attachment product");
    check(attachment(actor, joints, 1) == actor * joints[1], "identity offset");
    (void)expect<std::out_of_range>([&] { (void)attachment(actor, joints, 3u); }, "bone past the end");
    (void)expect<std::out_of_range>([&] { (void)attachment(actor, joints, -1); }, "negative bone");
    (void)expect<std::out_of_range>([&] { (void)attachment(actor, std::span<const glm::mat4>{}, 0); },
                                    "no joints");
    auto bad = actor;
    bad[1].y = std::numeric_limits<float>::infinity();
    reject([&] { (void)attachment(bad, joints, 0); }, "nonfinite actor");
    auto projective = offset;
    projective[2].w = 1;
    reject([&] { (void)attachment(actor, joints, 0, projective); }, "projective offset");
    reject([&] { (void)attachment(at(0, 0, 0, 1e30f), joints, 0, at(0, 0, 0, 1e30f)); }, "overflow");
    const auto mirror = glm::scale(glm::mat4(1), {-1, 1, 1});
    check(attachment(actor, joints, 0, mirror) == actor * mirror, "mirrored offsets allowed");
}
} // namespace

int main() {
    try {
        lifecycle();
        pools();
        visibility();
        temporal();
        picking();
        recovery();
        replacement();
        cutouts();
        shadowCache();
        attachments();
    } catch (const std::exception& error) {
        std::cerr << "gameplay tests failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "gameplay tests passed\n";
    return 0;
}
