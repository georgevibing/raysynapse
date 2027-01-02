// A humanoid with 15 bones: walking, hits, falls and getting up.
#include "ragdoll.hpp"

#include <chrono>
#include <cstdio>
#include <functional>
#include <numbers>

namespace {
using namespace raysynapse;
using namespace raysynapse::physics;
using glm::vec3, glm::mat4, glm::quat;

int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label.c_str());
        ++failures;
    }
}
constexpr float frame = 1.f / 60;

struct Figure {
    animation::Rig rig;
    std::vector<std::uint32_t> triangles;
    int bone(const char* name, int parent, vec3 at) {
        rig.bones.push_back({.name = name, .parent = parent, .rest = {.translation = at}});
        return int(rig.bones.size()) - 1;
    }
    // A box of the body that this bone moves.
    void flesh(int of, vec3 middle, vec3 size) {
        animation::Player player;
        glm::mat4 world(1);
        for (int b = of; b >= 0; b = rig.bones[std::size_t(b)].parent)
            world = glm::translate(mat4(1), rig.bones[std::size_t(b)].rest.translation) * world;
        const auto binding = std::uint32_t(rig.bindings.size());
        rig.bindings.push_back({std::uint32_t(of), glm::inverse(world)});
        const auto base = std::uint32_t(rig.vertices.size());
        for (int i = 0; i < 8; ++i) {
            render::Vertex v{};
            v.position = decltype(v.position)(vec3(world[3]) + middle + size * vec3(i & 1 ? .5f : -.5f, i & 2 ? .5f : -.5f, i & 4 ? .5f : -.5f));
            v.normal = {0, 1, 0};
            v.tangent = {1, 0, 0, 1};
            rig.vertices.push_back(v);
            animation::Influence influence;
            influence.bindings[0] = binding, influence.weights[0] = 1;
            rig.influences.push_back(influence);
        }
        for (const auto i : {0u, 1u, 3u, 0u, 3u, 2u, 4u, 7u, 5u, 4u, 6u, 7u, 0u, 5u, 1u, 0u, 4u, 5u, 2u, 3u, 7u, 2u, 7u, 6u, 0u, 2u, 6u, 0u, 6u, 4u, 1u, 5u, 7u, 1u, 7u, 3u})
            triangles.push_back(base + i);
    }
    void turn(animation::Clip& clip, const char* name, const std::function<quat(float)>& at) const {
        animation::Track track{.channel = animation::Channel::rotation, .target = std::uint32_t(rig.bone(name)), .times = {}, .values = {}};
        for (int i = 0; i <= 20; ++i) {
            const float part = float(i) / 20;
            const auto q = at(part);
            track.times.push_back(part * clip.duration);
            track.values.push_back({q.x, q.y, q.z, q.w});
        }
        clip.tracks.push_back(std::move(track));
    }
};
Figure person() {
    Figure f;
    const int hips = f.bone("Hips", -1, {0, .95f, 0}), chest = f.bone("Spine", hips, {0, .15f, 0}), head = f.bone("Head", chest, {0, .42f, 0});
    f.flesh(hips, {0, .02f, 0}, {.32f, .2f, .2f});
    f.flesh(chest, {0, .2f, 0}, {.36f, .38f, .22f});
    f.flesh(head, {0, .15f, 0}, {.18f, .26f, .2f});
    for (const float side : {1.f, -1.f}) {
        const std::string s = side > 0 ? ".L" : ".R";
        const int upper = f.bone(("UpperArm" + s).c_str(), chest, {side * .22f, .34f, 0}), fore = f.bone(("Forearm" + s).c_str(), upper, {0, -.28f, 0}), hand = f.bone(("Hand" + s).c_str(), fore, {0, -.26f, 0});
        f.flesh(upper, {0, -.14f, 0}, {.09f, .28f, .09f});
        f.flesh(fore, {0, -.13f, 0}, {.08f, .26f, .08f});
        f.flesh(hand, {0, -.08f, 0}, {.05f, .16f, .08f});
        const int thigh = f.bone(("Thigh" + s).c_str(), hips, {side * .1f, -.06f, 0}), shin = f.bone(("Shin" + s).c_str(), thigh, {0, -.42f, 0}), foot = f.bone(("Foot" + s).c_str(), shin, {0, -.41f, 0});
        f.flesh(thigh, {0, -.21f, 0}, {.14f, .42f, .14f});
        f.flesh(shin, {0, -.2f, 0}, {.1f, .41f, .1f});
        f.flesh(foot, {0, -.03f, .05f}, {.09f, .06f, .24f});
    }
    const auto swing = [](float angle) { return glm::angleAxis(angle, vec3(1, 0, 0)); };
    animation::Clip walk{.name = "Walk", .duration = 1, .tracks = {}};
    for (const float side : {0.f, .5f}) {
        const std::string s = side > 0 ? ".L" : ".R";
        const auto wave = [side](float t) { return std::sin((t + side) * 2 * std::numbers::pi_v<float>); };
        f.turn(walk, ("Thigh" + s).c_str(), [&](float t) { return swing(-.5f * wave(t)); });
        f.turn(walk, ("Shin" + s).c_str(), [&](float t) { return swing(.45f + .4f * wave(t + .3f)); }); // Backwards only.
        f.turn(walk, ("UpperArm" + s).c_str(), [&](float t) { return swing(.4f * wave(t)); });
        f.turn(walk, ("Forearm" + s).c_str(), [&](float t) { return swing(-.5f - .2f * wave(t)); }); // Forwards only.
    }
    f.rig.clips.push_back(std::move(walk));
    animation::Clip up{.name = "GetUp", .duration = 1.5f, .tracks = {}}; // From its back.
    f.turn(up, "Hips", [&](float t) { return swing(-std::numbers::pi_v<float> / 2 * (1 - glm::smoothstep(0.f, 1.f, t))); });
    animation::Track lift{.channel = animation::Channel::translation, .target = 0, .times = {0, 1.5f}, .values = {{0, .12f, 0, 0}, {0, .95f, 0, 0}}};
    up.tracks.push_back(std::move(lift));
    f.rig.clips.push_back(std::move(up));
    std::string error;
    check(f.rig.validate(error), "The test figure is a rig: " + error);
    return f;
}
mat4 stand(vec3 at) { return glm::translate(mat4(1), at); }
World ground() {
    World world;
    world.add(box({100, 1, 100}), {.at = {0, -.5f, 0}, .motion = Motion::still});
    return world;
}
// The farthest that any limb came off the one above it, and how far a knee bent the wrong way.
struct Health {
    float gap = 0, knee = 0, low = 9, fastest = 0;
};
void look(Health& health, const World& world, const Ragdoll& doll) {
    const auto parts = doll.parts();
    const auto rest = person();
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto body = doll.body(i);
        const auto at = world.exact(body);
        health.fastest = std::max(health.fastest, glm::length(world.velocity(body)));
        for (const auto end : {parts[i].a, parts[i].b})
            health.low = std::min(health.low, (at * end).y - parts[i].radius);
        if (parts[i].parent < 0)
            continue;
        const auto above = world.exact(doll.body(std::size_t(parts[i].parent)));
        // In this figure no bone of the rest pose is turned, so the joint is at the difference of their places.
        vec3 offset(0);
        for (int b = parts[i].bone; b != parts[std::size_t(parts[i].parent)].bone; b = rest.rig.bones[std::size_t(b)].parent)
            offset += rest.rig.bones[std::size_t(b)].rest.translation;
        health.gap = std::max(health.gap, glm::distance(above * offset, at.at));
        if (parts[i].name.starts_with("Shin")) {
            const auto bent = doll_detail::shortest(glm::conjugate(above.turn) * at.turn);
            health.knee = std::max(health.knee, -2 * std::atan2(bent.x, bent.w));
        }
    }
}

const Figure& figure() {
    static const Figure made = person();
    return made;
}
const std::vector<RagdollPart>& parts() {
    static const auto made = partsOf(figure().rig, animation::fitLimbs(figure().rig, figure().triangles, 15));
    return made;
}

void limits() {
    check(parts().size() >= 13, "Hands may go to the arms, but not more: " + std::to_string(parts().size()));
    float sum = 0;
    for (const auto& part : parts())
        sum += part.share;
    check(std::abs(sum - 1) < 1e-4f, "Their weights are the whole");
    for (const auto& part : parts()) {
        if (part.name.starts_with("Shin"))
            check(part.aside < .2f && part.swing > .9f, "A knee swings one way: " + std::to_string(part.swing) + ", " + std::to_string(part.aside));
        if (part.name.starts_with("UpperArm"))
            check(part.aside > .9f, "A shoulder swings every way");
    }
    bool refused = false;
    try {
        (void)partsOf(figure().rig, {});
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    check(refused, "A rig without limbs is refused");
}
void follows() {
    auto world = ground();
    Ragdoll doll(world, figure().rig, parts(), stand({0, 0, 0}));
    check(doll.animation().play(0), "The walk plays");
    for (int i = 0; i < 90; ++i) {
        world.update(frame);
        doll.place(stand({float(i) * .02f, 0, 0}));
        doll.update(frame);
    }
    world.update(frame);
    const auto joints = doll.animation().joints();
    float worst = 0;
    for (std::size_t i = 0; i < parts().size(); ++i)
        worst = std::max(worst, glm::distance(world.exact(doll.body(i)).at, vec3((doll.where() * joints[std::size_t(parts()[i].bone)])[3])));
    check(worst < 1e-3f, "Its limbs are where the clip says, within " + std::to_string(worst));
    const auto hit = world.ray({1.78f, 1.7f, 5}, {0, 0, -10});
    check(hit && doll.part(hit->body) >= 0 && parts()[std::size_t(doll.part(hit->body))].name == "Head", "A ray finds its head");
    check(world.stats().bodies == 1 + parts().size(), "Limbs are bodies");
    check(std::ranges::equal(doll.locals(), doll.animation().locals(), {}, &animation::Transform::rotation, &animation::Transform::rotation), "And the picture is that of the clip");
}
void falls() {
    for (const float muscles : {0.f, .4f}) {
        auto world = ground();
        Ragdoll doll(world, figure().rig, parts(), stand({0, .06f, 0})); // The feet of this walk sink in.
        doll.animation().play(0);
        for (int i = 0; i < 20; ++i)
            world.update(frame), doll.update(frame);
        doll.limp(muscles);
        doll.push({40, 0, 60});
        Health health;
        int calm = 0;
        for (int i = 0; i < 600 && !doll.rested(); ++i, ++calm) {
            world.update(frame);
            doll.update(frame);
            look(health, world, doll);
        }
        const std::string how = muscles > 0 ? " with muscles" : "";
        check(doll.rested(), "It comes to rest" + how + ", its limbs move with " + std::to_string(health.fastest));
        check(health.gap < .02f, "It stays in one piece" + how + ": " + std::to_string(health.gap));
        check(health.knee < .25f, "No knee bends forwards" + how + ": " + std::to_string(health.knee));
        check(health.low > -.03f, "It stays above the floor" + how + ": " + std::to_string(health.low));
        check(doll.pose(0).at.y < .35f, "It lies down" + how + ": " + std::to_string(doll.pose(0).at.y));
        std::printf("  Rests after %.1f s%s, limbs apart by %.1f mm, knee %.2f, face up %.2f\n", double(calm) / 60, how.c_str(), double(health.gap) * 1000, double(health.knee), double(doll.faceUp()));
        // The picture agrees with the bodies.
        auto all = std::vector<mat4>(doll.locals().size());
        float off = 0;
        for (std::size_t b = 0; b < all.size(); ++b) {
            const auto& t = doll.locals()[b];
            const auto local = glm::translate(mat4(1), t.translation) * glm::mat4_cast(t.rotation);
            const int up = figure().rig.bones[b].parent;
            all[b] = up < 0 ? local : all[std::size_t(up)] * local;
        }
        for (std::size_t i = 0; i < parts().size(); ++i)
            off = std::max(off, glm::distance(vec3((doll.where() * all[std::size_t(parts()[i].bone)])[3]), doll.pose(i).at));
        check(off < .03f, "The picture is where the bodies are" + how + ": " + std::to_string(off));
    }
}
void thrown() {
    auto world = ground();
    world.add(box({.2f, 20, 40}), {.at = {10, 10, 0}, .motion = Motion::still});
    std::vector<Ragdoll> dolls;
    for (int i = 0; i < 12; ++i)
        dolls.emplace_back(world, figure().rig, parts(), stand({float(i % 3) * -2, .1f, float(i / 3) * 3 - 5}));
    for (auto& doll : dolls) {
        doll.limp();
        doll.push({75 * 35, 75 * 5, 0});
    }
    Health health;
    for (int i = 0; i < 300; ++i) {
        world.update(frame);
        for (auto& doll : dolls)
            doll.update(frame), look(health, world, doll);
    }
    float farthest = 0;
    for (const auto& doll : dolls)
        for (std::size_t i = 0; i < parts().size(); ++i)
            farthest = std::max(farthest, doll.pose(i).at.x);
    check(farthest < 10, "Nobody goes through the wall at 35 metres a second: " + std::to_string(farthest));
    check(health.gap < .16f, "And nobody comes apart: " + std::to_string(health.gap));
    std::printf("  Thrown against a wall, limbs apart by %.1f mm, knee %.2f, lowest %.3f\n", double(health.gap) * 1000, double(health.knee), double(health.low));
}
void flinches() {
    auto world = ground();
    Ragdoll doll(world, figure().rig, parts(), stand({0, 0, 0}));
    doll.animation().play(0);
    const auto step = [&] { world.update(frame), doll.update(frame); };
    for (int i = 0; i < 30; ++i)
        step();
    const auto hit = world.ray({0, 1.3f, 5}, {0, 0, -10});
    check(hit && doll.hit(hit->body, {0, 0, -60}, hit->at), "The chest is hit");
    check(!doll.hit(Body{}, {1, 0, 0}, {}), "Nothing is hit");
    float moved = 0, last = 0, jump = 0;
    auto before = std::vector<quat>(doll.locals().size());
    for (std::size_t b = 0; b < before.size(); ++b)
        before[b] = doll.locals()[b].rotation;
    const auto angle = [](quat a, quat b) { return 2 * std::acos(std::min(1.f, std::abs(glm::dot(a, b)))); };
    for (int i = 0; i < 90; ++i) {
        step();
        const auto spine = std::size_t(figure().rig.bone("Spine"));
        last = angle(doll.locals()[spine].rotation, doll.animation().locals()[spine].rotation);
        moved = std::max(moved, last);
        for (std::size_t b = 0; b < before.size(); ++b)
            jump = std::max(jump, angle(before[b], doll.locals()[b].rotation)), before[b] = doll.locals()[b].rotation;
        const auto foot = std::size_t(figure().rig.bone("Foot.L"));
        check(angle(doll.locals()[foot].rotation, doll.animation().locals()[foot].rotation) < .01f, "Its feet go on");
    }
    check(moved > .08f && moved < 1, "The chest gives way: " + std::to_string(moved));
    check(last < 1e-3f, "And comes back: " + std::to_string(last));
    check(jump < .35f, "Without a jump: " + std::to_string(jump));
    check(doll.state() == Ragdoll::State::playing, "It never fell");
    std::printf("  Flinches by %.2f, turns at most %.2f in a frame\n", double(moved), double(jump));
}
void blows() {
    // The limb takes the whole impulse, and the joints hold the figure together.
    float moved[2]{};
    for (const int i : {0, 1}) {
        auto world = ground();
        Ragdoll doll(world, figure().rig, parts(), stand({0, 0, 0}));
        const auto chest = doll.body(1);
        const auto before = world.velocity(chest);
        check(doll.hit(chest, {0, 0, i ? -300.f : -100.f}, world.centre(chest)), "The chest is hit");
        moved[i] = glm::length(world.velocity(chest) - before);
        Health health;
        for (int step = 0; step < 60; ++step)
            world.update(frame), doll.update(frame), look(health, world, doll);
        check(health.gap < .1f, "It stays in one piece: " + std::to_string(health.gap));
    }
    check(std::abs(moved[1] / moved[0] - 3) < .1f, "Three times the blow, three times the speed: " + std::to_string(moved[0]) + " and " + std::to_string(moved[1]));

    { // A punch on the lightest limb does not pull its joint open.
        auto world = ground();
        Ragdoll doll(world, figure().rig, parts(), stand({0, 0, 0}));
        std::size_t lightest = 1;
        for (std::size_t i = 1; i < parts().size(); ++i)
            if (parts()[i].share < parts()[lightest].share)
                lightest = i;
        check(doll.hit(doll.body(lightest), {0, 0, -30}, world.centre(doll.body(lightest))), "The lightest limb is hit");
        Health health;
        for (int step = 0; step < 60; ++step)
            world.update(frame), doll.update(frame), look(health, world, doll);
        check(health.gap < .1f, "Its joint holds a punch: " + std::to_string(health.gap));
    }

    // Without gravity a leg swings on only if its joints have no friction.
    float angle[2]{};
    for (const int i : {0, 1}) {
        World space({.gravity = {0, 0, 0}});
        Ragdoll doll(space, figure().rig, parts(), stand({0, 0, 0}), {.stiff = i ? RagdollSettings{}.stiff : 0});
        doll.limp();
        std::size_t shin = 0;
        for (std::size_t k = 0; k < parts().size(); ++k)
            if (parts()[k].name == "Shin.L")
                shin = k;
        doll.hit(doll.body(shin), {0, 0, -1}, space.exact(doll.body(shin)) * vec3(0, -.35f, 0));
        for (int step = 0; step < 90; ++step)
            space.update(frame), doll.update(frame);
        const auto bent = doll_detail::shortest(glm::conjugate(space.exact(doll.body(std::size_t(parts()[shin].parent))).turn) * space.exact(doll.body(shin)).turn);
        angle[i] = 2 * std::acos(std::min(1.f, bent.w));
    }
    check(angle[0] > .5f && angle[1] < .5f * angle[0], "Friction stops a knee without gravity: " + std::to_string(angle[1]) + " beside " + std::to_string(angle[0]));
}
void rises() {
    auto world = ground();
    Ragdoll doll(world, figure().rig, parts(), glm::rotate(stand({3, 0, 1}), .7f, vec3(0, 1, 0)));
    doll.limp();
    doll.push({0, 0, -150});
    for (int i = 0; i < 900 && !doll.rested(); ++i)
        world.update(frame), doll.update(frame);
    check(doll.rested(), "It lies");
    const auto hips = doll.pose(0).at, head = doll.pose(2).at;
    doll.animation().play(1, false);
    const auto at = doll.rise(.4f);
    check(glm::distance(glm::vec2(at.at.x, at.at.z), glm::vec2(hips.x, hips.z)) < 1.2f && std::abs(at.at.y) < .02f, "It stands up where it lay: " + std::to_string(at.at.y));
    (void)head;
    vec3 before = hips;
    float jump = 0;
    for (int i = 0; i < 120; ++i) {
        world.update(frame);
        doll.place(at);
        doll.update(frame);
        // The hips as they are drawn.
        const auto now = vec3(doll.where() * glm::vec4(doll.locals()[0].translation, 1));
        jump = std::max(jump, glm::distance(now, before));
        before = now;
    }
    check(jump < .06f, "Its hips glide: " + std::to_string(jump) + " metres in a frame");
    check(doll.state() == Ragdoll::State::playing && std::abs(before.y - .95f) < .01f, "It stands: " + std::to_string(before.y));
    std::printf("  Rises, hips move at most %.1f cm in a frame\n", double(jump) * 100);
}
void same() {
    const auto run = [] {
        auto world = ground();
        Ragdoll doll(world, figure().rig, parts(), stand({0, .5f, 0}));
        doll.animation().play(0);
        doll.limp(.2f);
        doll.push({30, 0, 50});
        for (int i = 0; i < 200; ++i)
            world.update(frame), doll.update(frame);
        return doll.pose(2);
    };
    check(run() == run(), "The same fall twice");
    // A world without them has no body left.
    auto world = ground();
    {
        Ragdoll one(world, figure().rig, parts(), stand({0, 0, 0}));
        auto two = std::move(one);
        check(world.stats().bodies == 1 + parts().size() && world.stats().joints == parts().size() - 1, "Moved, not copied");
    }
    check(world.stats().bodies == 1 && world.stats().joints == 0, "Gone with all limbs");
    Ragdoll quiet(world, figure().rig, parts(), stand({0, 0, 0}), {.touchable = false});
    check(world.stats().bodies == 1, "Not in the world until it falls");
    quiet.limp();
    check(world.stats().bodies == 1 + parts().size(), "And there when it does");
}
void shifts() {
    // Two identical worlds, one of them moved with World::shift. The end of a fall depends on the last bit, so the
    // states are compared one step after the shift: in the air, during the fall and at rest.
    const vec3 by{-512, 32, 256};
    for (const int wait : {15, 60, 120, 300}) {
        struct One {
            World world = ground();
            Ragdoll stands{world, figure().rig, parts(), stand({0, 0, 0})}, falls{world, figure().rig, parts(), stand({5, 0, 0})};
            void play(int count) {
                for (int i = 0; i < count; ++i)
                    world.update(frame), stands.update(frame), falls.update(frame);
            }
        } still, moves;
        for (auto* one : {&still, &moves}) {
            one->falls.limp();
            one->falls.push({30, 0, 20});
            one->play(wait);
        }
        moves.world.shift(by);
        moves.play(1), still.play(1);
        float apart = 0, faster = 0, dragged = 0;
        for (std::size_t i = 0; i < parts().size(); ++i) {
            apart = std::max(apart, glm::distance(moves.falls.pose(i).at - by, still.falls.pose(i).at));
            apart = std::max(apart, glm::distance(moves.stands.pose(i).at - by, still.stands.pose(i).at));
            faster = std::max(faster, glm::distance(moves.world.velocity(moves.falls.body(i)), still.world.velocity(still.falls.body(i))));
            dragged = std::max(dragged, glm::length(moves.world.velocity(moves.stands.body(i))));
        }
        const auto when = " after " + std::to_string(wait) + " steps: ";
        check(apart < .001f, "Both figures moved with the world" + when + std::to_string(apart));
        check(faster < .05f, "The one that falls goes on as it did" + when + std::to_string(faster));
        check(dragged < .01f, "The one that stands is not dragged" + when + std::to_string(dragged));
        check(glm::distance(vec3(moves.stands.where()[3]), by) < 1e-3f, "Its picture too" + when);
        check(moves.world.stats().awake == still.world.stats().awake, "Nobody woke up" + when + std::to_string(moves.world.stats().awake));
    }
}
void goesBack() {
    // In each of its states, and into a world and a ragdoll that have moved on.
    for (const bool touchable : {true, false})
        for (const int moment : {20, 70, 200, 420}) {
            auto world = ground();
            Ragdoll doll(world, figure().rig, parts(), stand({0, 0, 0}), {.touchable = touchable});
            doll.animation().play(0);
            const auto play = [&](int from, int count) {
                for (int i = from; i < from + count; ++i) {
                    if (i == 60 && touchable)
                        doll.hit(doll.body(1), {0, 0, -40}, doll.pose(1).at);
                    if (i == 100)
                        doll.limp(.4f), doll.push({60, 0, 90});
                    if (i == 410)
                        doll.animation().play(1, false), doll.rise(.5f);
                    world.update(frame);
                    doll.update(frame);
                }
            };
            const auto look = [&] {
                std::vector<vec3> out;
                for (const auto& bone : doll.locals())
                    out.push_back(vec3(doll.where() * glm::vec4(bone.translation, 1))), out.push_back(vec3(bone.rotation.x, bone.rotation.y, bone.rotation.z));
                for (std::size_t i = 0; i < doll.parts().size(); ++i)
                    out.push_back(doll.pose(i).at);
                return out;
            };
            play(0, moment);
            const auto save = world.save();
            const auto rest = doll.save();
            const auto then = look();
            play(moment, 250);
            const auto end = look();
            const auto when = " at " + std::to_string(moment) + (touchable ? "" : ", not touchable");
            check(world.load(save) && doll.load(rest) && look() == then, "It goes back" + when);
            play(moment, 250);
            check(look() == end, "And goes on as it did" + when);

            auto wrong = rest;
            wrong[wrong.size() / 2] ^= std::byte(4);
            check(!doll.load(wrong) && !doll.load({}) && !doll.load(std::span(rest).first(rest.size() - 9)) && look() == end, "A damaged one changes nothing" + when);
            if (moment == 200 && !touchable) {
                doll.animation().play(1, false), doll.rise(.1f);
                for (int i = 0; i < 20; ++i)
                    world.update(frame), doll.update(frame);
                check(!doll.load(rest) && doll.state() == Ragdoll::State::playing, "Without its world it changes nothing");
            }
        }
}
void times() {
    for (const bool limp : {false, true}) {
        World world({.threads = 0});
        world.add(box({200, 1, 200}), {.at = {0, -.5f, 0}, .motion = Motion::still});
        std::vector<Ragdoll> dolls;
        for (int i = 0; i < 50; ++i)
            dolls.emplace_back(world, figure().rig, parts(), stand({float(i % 10) * 2, .2f, float(i / 10) * 2}));
        for (auto& doll : dolls) {
            doll.animation().play(0);
            if (limp)
                doll.limp(.2f);
        }
        std::vector<double> each, rest;
        for (int i = 0; i < 60; ++i) {
            const auto start = std::chrono::steady_clock::now();
            world.step();
            const auto middle = std::chrono::steady_clock::now();
            for (auto& doll : dolls)
                doll.update(frame);
            each.push_back(std::chrono::duration<double, std::milli>(middle - start).count());
            rest.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - middle).count());
        }
        std::ranges::sort(each), std::ranges::sort(rest);
        std::printf("50 ragdolls that %s: %.2f ms a step, %.2f ms a frame for poses\n", limp ? "fall" : "play clips", each[30], rest[30]);
    }
}
} // namespace

int main(int count, char** arguments) {
    if (count > 1 && std::string(arguments[1]) == "--time")
        return times(), 0;
    for (const auto test : {limits, follows, falls, thrown, flinches, blows, rises, same, shifts, goesBack})
        try {
            test();
        } catch (const std::exception& error) {
            check(false, std::string("Stopped with ") + error.what());
        }
    if (!failures)
        std::puts("Ragdolls: all checks passed");
    return failures ? 1 : 0;
}
