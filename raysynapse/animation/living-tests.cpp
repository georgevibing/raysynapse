// Contracts of swinging parts and of faces. The rigs below are synthetic fixtures owned by this test.
// Pass --bench to time 100 characters.
#include "face.hpp"
#include "swing.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>

// Count heap allocations so the per-update contract can be checked.
namespace {
std::atomic<long long> allocations{0};
std::atomic<std::size_t> allocatedBytes{0};
thread_local std::size_t failAtBytes = 0;
}
void* operator new(std::size_t size) {
    if (failAtBytes && size >= failAtBytes) {
        failAtBytes = 0;
        throw std::bad_alloc();
    }
    ++allocations;
    allocatedBytes += size;
    if (void* p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {
    return operator new(size);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {
using namespace raysynapse::animation;

void check(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <class Call> std::string refusal(Call&& call) {
    try {
        call();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    return {};
}
bool near(float a, float b, float by) {
    return std::abs(a - b) <= by;
}
glm::vec3 at(const Player& player, const Rig& rig, const char* joint) {
    return glm::vec3(player.joints()[std::size_t(rig.bone(joint))][3]);
}

// A body with a head, two eyes, and five joints of hair that hang behind it. Up is Y, the face looks along +Z.
Rig person(bool turnedJoints = false) {
    Rig rig;
    const auto joint = [&](const char* name, int parent, glm::vec3 from) {
        Bone bone{name, parent, {}};
        bone.rest.translation = from;
        rig.bones.push_back(bone);
        return int(rig.bones.size()) - 1;
    };
    const int hips = joint("hips", -1, {0, 1, 0}), neck = joint("neck", hips, {0, .5f, 0}), head = joint("head", neck, {0, .1f, 0});
    joint("eye.L", head, {.03f, .08f, .08f}), joint("eye.R", head, {-.03f, .08f, .08f});
    int above = joint("hair.1", head, {0, .1f, -.1f});
    for (int i = 2; i <= 5; ++i)
        above = joint(("hair." + std::to_string(i)).c_str(), above, {0, -.06f, 0});
    if (turnedJoints) { // The same places, with joints that lie any way they like.
        std::vector<glm::mat4> world(rig.bones.size());
        std::vector<glm::vec3> place(rig.bones.size());
        for (std::size_t i = 0; i < world.size(); ++i)
            place[i] = rig.bones[i].rest.translation + (rig.bones[i].parent < 0 ? glm::vec3(0) : place[std::size_t(rig.bones[i].parent)]);
        for (std::size_t i = 0; i < world.size(); ++i) {
            const auto own = glm::angleAxis(.7f * float(i + 1), glm::normalize(glm::vec3(1, float(i) - 3, .5f)));
            const auto parent = rig.bones[i].parent < 0 ? glm::mat4(1) : world[std::size_t(rig.bones[i].parent)];
            world[i] = glm::translate(glm::mat4(1), place[i]) * glm::mat4_cast(own);
            const auto local = glm::inverse(parent) * world[i];
            rig.bones[i].rest = {glm::vec3(local[3]), glm::normalize(glm::quat_cast(glm::mat3(local))), glm::vec3(1)};
        }
    }
    for (std::uint32_t i = 0; i < rig.bones.size(); ++i)
        rig.bindings.push_back({i, glm::mat4(1)});
    for (std::uint32_t i = 0; i < 9; ++i) {
        Vertex v{};
        v.position = {float(i % 3) * .01f, float(i / 3) * .01f + 1.6f, .1f};
        v.normal = {0, 0, 1};
        v.tangent = {1, 0, 0, 1};
        rig.vertices.push_back(v);
        Influence influence;
        influence.bindings[0] = std::uint32_t(head);
        influence.weights[0] = 1;
        rig.influences.push_back(influence);
    }
    for (const char* name : {"eyeBlinkLeft", "eyeBlinkRight", "jawOpen", "mouthSmileLeft", "mouthSmileRight", "mouthPressLeft", "mouthPressRight", "mouthRollLower",
                             "mouthFunnel", "mouthPucker", "eyeLookDownLeft", "eyeLookDownRight"})
        rig.morphs.push_back({name, 0, {{0, {0, .01f, 0}, {}, {}}}});
    Clip clip{"nod", 1, {}};
    Track track{Channel::weight, 2, Interpolation::linear, {0, 1}, {glm::vec4(.2f), glm::vec4(.2f)}}; // The clip opens the jaw a little.
    clip.tracks.push_back(track);
    rig.clips.push_back(clip);
    return rig;
}
SwingPart hair() {
    SwingPart part;
    part.joint = "hair.1";
    return part;
}
struct Actor {
    const Rig& rig;
    Player player;
    glm::mat4 at{1};
    explicit Actor(const Rig& r) : rig(r) { check(player.bind(rig) && player.play(0), "bind"); }
    void step(Finish& finish, float seconds, bool jumped = false) {
        check(player.advance(seconds), "advance");
        finish.apply(player, {.at = at, .seconds = seconds, .jumped = jumped});
    }
};

void hairHangs() {
    for (const bool turned : {false, true}) {
        const Rig rig = person(turned);
        const auto setup = makeSwing(rig, std::array{hair()});
        check(setup.chains.size() == 1 && setup.chains[0].joints.size() == 5, "The part goes down to the last joint");
        Swing swing(rig, setup);
        Actor actor(rig);
        const auto rest = at(actor.player, rig, "hair.5");
        for (int i = 0; i < 120; ++i)
            actor.step(swing, 1.f / 60);
        check(glm::distance(rest, at(actor.player, rig, "hair.5")) < 1e-3f, "Upright and still it keeps the modelled shape");

        // The whole character lies on its side: the hair falls down.
        actor.at = glm::rotate(glm::mat4(1), glm::radians(90.f), glm::vec3(0, 0, 1));
        for (int i = 0; i < 240; ++i)
            actor.step(swing, 1.f / 60);
        const auto root = glm::vec3(actor.at * glm::vec4(at(actor.player, rig, "hair.1"), 1)), tip = glm::vec3(actor.at * glm::vec4(at(actor.player, rig, "hair.5"), 1));
        check(tip.y < root.y - .1f, "Lying down it hangs toward the ground");
        check(near(glm::distance(at(actor.player, rig, "hair.4"), at(actor.player, rig, "hair.5")), .06f, 1e-4f), "Its length stays");
    }
}

void hairFollows() {
    const Rig rig = person();
    const auto setup = makeSwing(rig, std::array{hair()});
    const auto run = [&](float rate, float seconds, float stop) {
        Swing swing(rig, setup);
        Actor actor(rig);
        actor.step(swing, 0);
        std::vector<float> back;
        const int frames = int(std::lround(seconds * rate));
        for (int i = 1; i <= frames; ++i) {
            const float t = float(i) / rate;
            actor.at = glm::translate(glm::mat4(1), glm::vec3(0, 0, 4 * std::min(t, stop)));
            actor.step(swing, 1 / rate);
            if (std::abs(t * 10 - std::round(t * 10)) < 1e-3f)
                back.push_back(at(actor.player, rig, "hair.1").z - at(actor.player, rig, "hair.5").z);
        }
        return back;
    };
    const auto usual = run(60, 4, 2);
    check(usual[18] > .05f, "It streams behind a runner");
    check(*std::ranges::min_element(std::span(usual).subspan(20, 8)) < -.03f, "It swings forward when they stop");
    check(std::abs(usual.back()) < .01f, "It comes to rest");
    for (const float rate : {30.f, 120.f, 240.f}) {
        const auto other = run(rate, 4, 2);
        for (std::size_t i = 0; i < usual.size(); ++i)
            check(near(other[i], usual[i], .025f), "The same motion at " + std::to_string(int(rate)) + " pictures a second: " + std::to_string(other[i]) + " and " + std::to_string(usual[i]));
    }
    // The drag of the air is what bends the hair at a constant speed.
    const auto behind = [&](const Actor& actor) { return at(actor.player, rig, "hair.1").z - at(actor.player, rig, "hair.5").z; };
    for (const float air : {1.6f, 0.f}) {
        Swing swing(rig, setup);
        check(swing.air() == 1.6f, "The air is on by default");
        swing.air(air);
        Actor actor(rig);
        for (int i = 0; i < 240; ++i) {
            actor.at = glm::translate(glm::mat4(1), glm::vec3(0, 0, 5 * float(i) / 60));
            actor.step(swing, 1.f / 60);
        }
        check(air > 0 ? behind(actor) > .05f : std::abs(behind(actor)) < .01f, "At 5 m/s it is " + std::to_string(behind(actor)) + " m behind");
    }
    // Any speed is motion. Only an announced jump to another place is none.
    Swing swing(rig, setup);
    Actor actor(rig);
    actor.step(swing, 1.f / 60);
    const auto rest = at(actor.player, rig, "hair.5");
    for (int i = 1; i <= 30; ++i) {
        actor.at = glm::translate(glm::mat4(1), glm::vec3(0, 0, 100 * float(i) / 60));
        actor.step(swing, 1.f / 60);
    }
    const float streams = behind(actor);
    check(streams > .1f, "At 100 m/s it streams behind, by " + std::to_string(streams) + " m");
    // One frame of a second at the same speed, and those after it.
    for (int i = 0; i <= 10; ++i) {
        actor.at = glm::translate(glm::mat4(1), glm::vec3(0, 0, 150 + 100 * float(i) / 60));
        actor.step(swing, i ? 1.f / 60 : 1);
        check(near(behind(actor), streams, .02f), "A long frame at the same speed changes little: " + std::to_string(behind(actor)) + " and " + std::to_string(streams));
    }
    actor.at = glm::translate(glm::mat4(1), glm::vec3(100.5f, 0, 0));
    actor.step(swing, 1.f / 60, true);
    check(glm::distance(rest, at(actor.player, rig, "hair.5")) < 2e-3f, "An announced jump");
    // A frame of 0 seconds changes nothing.
    actor.at = glm::translate(glm::mat4(1), glm::vec3(100.6f, 0, 0));
    actor.step(swing, 1.f / 60);
    const auto moving = at(actor.player, rig, "hair.5");
    for (int i = 0; i < 5; ++i)
        actor.step(swing, 0);
    check(glm::distance(moving, at(actor.player, rig, "hair.5")) < 1e-4f, "A pause holds the picture");
    actor.at = glm::translate(glm::mat4(1), glm::vec3(110.6f, 0, 0));
    actor.step(swing, 0);
    check(glm::distance(moving, at(actor.player, rig, "hair.5")) < 1e-3f, "A move in a pause takes the hair along");
    // Wind, scale and mirrored characters.
    swing.wind({0, 0, -8});
    for (int i = 0; i < 180; ++i)
        actor.step(swing, 1.f / 60);
    check(at(actor.player, rig, "hair.5").z < at(actor.player, rig, "hair.1").z - .05f, "Wind carries it");
    actor.at = glm::scale(glm::mat4(1), glm::vec3(-2, 2, 2));
    swing.wind({4, 0, 0});
    for (int i = 0; i < 240; ++i)
        actor.step(swing, 1.f / 60);
    check(at(actor.player, rig, "hair.5").x < -.01f, "In a mirrored copy the wind still blows the right way");
}

void hairCollides() {
    const Rig rig = person();
    std::array part{hair()};
    // A post that the body carries, a hand behind the hair.
    const Limb back{std::uint32_t(rig.bone("hips")), {0, .2f, -.28f}, {0, .8f, -.28f}, .12f};
    const auto setup = makeSwing(rig, part, std::array{back});
    check(setup.bodies.size() == 1 && setup.chains[0].bodies.size() == 1, "The part knows the body");
    Swing swing(rig, setup);
    Actor actor(rig);
    float nearest = 1;
    for (int i = 0; i < 400; ++i) {
        const float t = float(i) / 60;
        actor.at = glm::rotate(glm::mat4(1), -.6f * std::sin(t * 3), glm::vec3(1, 0, 0)) * glm::rotate(glm::mat4(1), 2 * std::sin(t * 2), glm::vec3(0, 1, 0));
        actor.step(swing, 1.f / 60);
        for (const char* joint : {"hair.2", "hair.3", "hair.4", "hair.5"}) {
            const auto p = at(actor.player, rig, joint);
            const float gap = glm::distance(p, glm::vec3(0, glm::clamp(p.y, 1.2f, 1.8f), -.28f)) - .12f;
            check(gap > .011f, std::string(joint) + " is only " + std::to_string(gap) + " from the post");
            nearest = std::min(nearest, gap);
        }
    }
    check(nearest < .02f, "It touched the post at all");
    // Two parts on one joint, joints that do not exist and invalid numbers.
    check(refusal([&] { (void)makeSwing(rig, std::array{SwingPart{"tail"}}); }).find("hair.1") != std::string::npos, "A wrong joint names the right ones");
    check(refusal([&] { (void)makeSwing(rig, std::array{hair(), SwingPart{"hair.3"}}); }).find("hair.3") != std::string::npos, "One joint in two parts");
    auto broken = hair();
    broken.drag = 2;
    check(refusal([&] { (void)makeSwing(rig, std::array{broken}); }).find("has a drag of 2. It must be from 0 to 1") != std::string::npos, "A drag above 1");
    check(refusal([&] { swing.air(-1); }).find("air") != std::string::npos, "A negative drag of the air");
    auto heavy = hair();
    heavy.gravity = 200, heavy.radius = 150;
    Swing large(rig, makeSwing(rig, std::array{heavy}));
    check(large.chains() == 1, "Gravity and radius have no maximum");
    auto stiff = setup; // A setup of the caller has the ranges of makeSwing().
    stiff.chains[0].joints[1].stiffness = -2;
    check(refusal([&] { Swing bad(rig, stiff); }).find("\"hair.2\" has a stiffness of -2. It must be 0 or more and finite") != std::string::npos, "A negative stiffness");
    stiff.chains[0].joints[1].stiffness = std::numeric_limits<float>::infinity();
    check(!refusal([&] { Swing bad(rig, stiff); }).empty(), "A stiffness that is not finite");
    auto wrong = setup;
    std::swap(wrong.chains[0].joints[0], wrong.chains[0].joints[1]);
    check(refusal([&] { Swing bad(rig, wrong); }).find("is not a descendant of") != std::string::npos, "Joints in the wrong order");
    // The capsule around the head leaves out what the hair moves.
    auto haired = rig;
    for (std::size_t i = 6; i < 9; ++i)
        haired.influences[i].bindings[0] = std::uint32_t(rig.bone("hair.3"));
    const std::array<std::uint32_t, 6> triangles{0, 1, 2, 6, 7, 8};
    check(bodyTriangles(haired, triangles, part).size() == 3, "Only the body counts");
}

// person() with links of this length. Each joint of the hair bends by this angle, so 0 is a straight strand.
Rig strand(float length, float bend) {
    Rig rig = person();
    for (int i = 1; i <= 5; ++i) {
        auto& rest = rig.bones[std::size_t(rig.bone("hair." + std::to_string(i)))].rest;
        rest.rotation = glm::angleAxis(bend, glm::vec3(1, 0, 0));
        if (i > 1)
            rest.translation = {0, -length, 0};
    }
    return rig;
}

void hairHolds() {
    constexpr float largest = std::numeric_limits<float>::max();
    // The largest change from one frame to the next in a second at rest.
    const auto moves = [](const Rig& rig, Swing& swing, Actor& actor) {
        float most = 0;
        for (int i = 0; i < 60; ++i) {
            const auto before = at(actor.player, rig, "hair.5");
            actor.step(swing, 1.f / 60);
            most = std::max(most, glm::distance(before, at(actor.player, rig, "hair.5")));
        }
        return most;
    };
    for (const float length : {.03f, .06f, .2f})
        for (const float bend : {0.f, .3f, -.5f})
            for (const float stiffness : {1.f, 18.f, 100.f, 1000.f, largest}) {
                // A defect: a soft strand with a bend of -0.5 folds over. With long links this takes 20 seconds, at up to 1.5 mm in a frame.
                const float limit = bend < 0 && stiffness < 18 && length > .1f ? .002f : .001f;
                const Rig rig = strand(length, bend);
                auto part = hair();
                part.stiffness = stiffness;
                Swing swing(rig, makeSwing(rig, std::array{part}));
                Actor actor(rig);
                const auto posed = at(actor.player, rig, "hair.5");
                actor.step(swing, 0);
                // The character moves by a centimetre and stops. An unstable strand would not come to rest.
                for (int i = 1; i <= 360; ++i) {
                    const float moved = .01f * std::min(float(i) / 6, 1.f);
                    actor.at = glm::translate(glm::mat4(1), glm::vec3(moved, 0, moved));
                    actor.step(swing, 1.f / 60);
                }
                const float off = glm::distance(posed, at(actor.player, rig, "hair.5")), moving = moves(rig, swing, actor);
                const auto text = ", with links of " + std::to_string(length) + " m, a bend of " + std::to_string(bend) + " and a stiffness of " + std::to_string(stiffness);
                check(moving < limit, "At rest it moves by " + std::to_string(moving) + " m in a frame" + text);
                check(bend != 0 || off < .001f, "A straight strand rests " + std::to_string(off) + " m from its pose" + text);
            }

    // A link of half a millimetre does not weaken the strand. A second after the start in a character that lies on its side
    // the hair hangs down.
    Rig uneven = person();
    uneven.bones[std::size_t(uneven.bone("hair.3"))].rest.translation = {0, -.0005f, 0};
    for (const float stiffness : {.6f, 18.f}) {
        const float off = [&] {
            auto part = hair();
            part.stiffness = stiffness;
            Swing swing(uneven, makeSwing(uneven, std::array{part}));
            Actor actor(uneven);
            const auto posed = at(actor.player, uneven, "hair.5");
            actor.step(swing, 0);
            for (int i = 1; i <= 360; ++i) {
                const auto before = glm::mat3(actor.player.joints()[std::size_t(uneven.bone("hair.2"))]);
                const float moved = .01f * std::min(float(i) / 6, 1.f);
                actor.at = glm::translate(glm::mat4(1), glm::vec3(moved, 0, moved));
                actor.step(swing, 1.f / 60);
                const auto now = glm::mat3(actor.player.joints()[std::size_t(uneven.bone("hair.2"))]);
                check(i < 300 || glm::distance(before[1], now[1]) < .01f, "The joint of a very short link is steady");
            }
            return glm::distance(posed, at(actor.player, uneven, "hair.5"));
        }();
        check(off < .002f, "With a very short link it rests " + std::to_string(off) + " m from its pose");
    }
    Swing falls(uneven, makeSwing(uneven, std::array{hair()}));
    Actor side(uneven);
    side.at = glm::rotate(glm::mat4(1), glm::radians(90.f), glm::vec3(0, 0, 1));
    side.step(falls, 0);
    const float drop = (side.at * glm::vec4(at(side.player, uneven, "hair.1") - at(side.player, uneven, "hair.5"), 0)).y;
    check(drop > .14f, "With a very short link it falls by " + std::to_string(drop) + " m in a second");
    // The post of hairCollides() pushes the other links away and does not turn the joint of this one. It is the third here,
    // which touches the post.
    Rig third = person();
    third.bones[std::size_t(third.bone("hair.4"))].rest.translation = {0, -.0005f, 0};
    const Limb back{std::uint32_t(third.bone("hips")), {0, .2f, -.28f}, {0, .8f, -.28f}, .12f};
    Swing touches(third, makeSwing(third, std::array{hair()}, std::array{back}));
    Actor turning(third);
    float nearest = 1;
    for (int i = 0; i < 400; ++i) {
        const float t = float(i) / 60;
        turning.at = glm::rotate(glm::mat4(1), -.6f * std::sin(t * 3), glm::vec3(1, 0, 0)) * glm::rotate(glm::mat4(1), 2 * std::sin(t * 2), glm::vec3(0, 1, 0));
        turning.step(touches, 1.f / 60);
        const auto before = glm::mat3(turning.player.joints()[std::size_t(third.bone("hair.2"))]), own = glm::mat3(turning.player.joints()[std::size_t(third.bone("hair.3"))]);
        check(glm::dot(before[1], own[1]) > .96f, "A body does not turn the joint of a very short link");
        for (const char* joint : {"hair.2", "hair.3", "hair.4", "hair.5"}) {
            const auto p = at(turning.player, third, joint);
            const float gap = glm::distance(p, glm::vec3(0, glm::clamp(p.y, 1.2f, 1.8f), -.28f)) - .12f;
            check(gap > .011f, std::string(joint) + " is only " + std::to_string(gap) + " from the post, with a very short link");
            nearest = std::min(nearest, gap);
        }
    }
    check(nearest < .02f, "It touched the post at all, with a very short link");

    // Beyond the largest effect only the ratio of stiffness and gravity counts. Here the character lies on its side.
    const Rig rig = person();
    const auto hangs = [&](float stiffness, float gravity) {
        auto part = hair();
        part.stiffness = stiffness, part.gravity = gravity;
        auto setup = makeSwing(rig, std::array{part});
        setup.chains[0].shaped = false;
        Swing swing(rig, setup);
        Actor actor(rig);
        actor.at = glm::rotate(glm::mat4(1), glm::radians(90.f), glm::vec3(0, 0, 1));
        for (int i = 0; i < 300; ++i)
            actor.step(swing, 1.f / 60);
        return glm::vec3(actor.at * glm::vec4(at(actor.player, rig, "hair.1") - at(actor.player, rig, "hair.5"), 0));
    };
    const auto strong = hangs(5000, 1000);
    check(glm::distance(strong, hangs(2.5e38f, 5e37f)) < .001f, "The same ratio rests in the same place");
    check(glm::distance(strong, hangs(5, 1)) < .02f, "Near the place of weaker forces with this ratio");
    check(near(hangs(.6f, largest).y, .24f, .002f), "Under the largest gravity it hangs straight down");
    // One soft joint in a stiff strand.
    auto mixed = makeSwing(rig, std::array{hair()});
    for (auto& joint : mixed.chains[0].joints)
        joint.stiffness = 1e4f;
    mixed.chains[0].joints[2].stiffness = .6f;
    Swing swing(rig, mixed);
    Actor actor(rig);
    const auto posed = at(actor.player, rig, "hair.5");
    for (int i = 1; i <= 840; ++i) {
        actor.at = glm::translate(glm::mat4(1), glm::vec3(0, 0, 1 - std::cos(float(std::min(i, 240)) / 15)));
        actor.step(swing, 1.f / 60);
    }
    check(glm::distance(posed, at(actor.player, rig, "hair.5")) < .002f && moves(rig, swing, actor) < .001f, "A strand with one soft joint comes to rest in its pose");
}

void faceShows() {
    const Rig rig = person();
    Face face(rig);
    Actor actor(rig);
    const auto weight = [&](const char* name) {
        for (std::size_t i = 0; i < rig.morphs.size(); ++i)
            if (rig.morphs[i].name == name)
                return actor.player.weights()[i];
        return -1.f;
    };
    face.blinking().every = 0;
    face.set("mouthSmile", .7f);
    for (int i = 0; i < 30; ++i)
        face.set("mouthSmile", .7f), actor.step(face, 1.f / 60); // Asking again every frame does not hold it back.
    check(near(weight("mouthSmileLeft"), .7f, 1e-4f) && near(weight("mouthSmileRight"), .7f, 1e-4f), "Both sides smile");
    check(near(weight("jawOpen"), .2f, 1e-4f), "What the clip does stays");
    face.set("jawOpen", 1, 0);
    actor.step(face, 1.f / 60);
    check(near(weight("jawOpen"), 1, 1e-4f), "Together they go no further than the key");
    face.clear(0);
    actor.step(face, 1.f / 60), actor.step(face, 1.f / 60);
    check(near(weight("mouthSmileLeft"), 0, 1e-4f) && near(weight("jawOpen"), .2f, 1e-4f), "All back");
    check(refusal([&] { face.set("mouthSmlie", 1); }).find("mouthSmileLeft") != std::string::npos, "A wrong name lists the right ones");
    check(!refusal([&] { face.set("jawOpen", std::nanf("")); }).empty(), "No numbers that are none");

    // It speaks: closed on p, open on a, and shut when the words end.
    std::array<float, 15> shapes{};
    shapes[1] = 1;
    for (int i = 0; i < 8; ++i)
        face.mouth(shapes), actor.step(face, 1.f / 60);
    check(weight("mouthPressLeft") > .3f && near(weight("jawOpen"), .2f, .03f), "The lips close");
    shapes = {}, shapes[10] = 1;
    for (int i = 0; i < 8; ++i)
        face.mouth(shapes), actor.step(face, 1.f / 60);
    check(weight("jawOpen") > .6f && weight("mouthPressLeft") < .05f, "The mouth opens");
    for (int i = 0; i < 40; ++i)
        actor.step(face, 1.f / 60);
    check(near(weight("jawOpen"), .2f, 1e-3f), "It shuts by itself");
    check(!refusal([&] { face.mouth(std::array<float, 3>{}); }).empty(), "15 shapes");
    for (int i = 0; i < 8; ++i) {
        face.mouth(shapes), check(actor.player.advance(1.f / 60), "advance");
        face.apply(actor.player, {.seconds = 1.f / 60, .pixels = 40});
    }
    check(near(weight("jawOpen"), .2f, 1e-4f), "Far away nobody sees it speak");
    for (int i = 0; i < 40; ++i)
        actor.step(face, 1.f / 60);
    for (const auto& [limit, speaks] : {std::pair{0.f, true}, std::pair{5.f, false}, std::pair{.5f, true}}) {
        auto setup = findFace(rig);
        setup.pixels = limit, setup.blink.every = 0;
        Face other(rig, setup);
        for (int i = 0; i < 20; ++i) {
            other.mouth(shapes), check(actor.player.advance(1.f / 60), "advance");
            other.apply(actor.player, {.seconds = 1.f / 60, .pixels = 40});
        }
        check((weight("jawOpen") > .6f) == speaks, "FaceSetup::pixels decides from which size on it speaks");
    }
    auto negative = findFace(rig);
    negative.pixels = -1;
    check(refusal([&] { Face bad(rig, negative); }).find("FaceSetup::pixels") != std::string::npos, "A negative number of pixels");

    // Blinks come by themselves, shut the eye and are over soon.
    face.blinking().every = 2;
    int blinks = 0, shut = 0;
    float before = 0;
    for (int i = 0; i < 60 * 120; ++i) {
        actor.step(face, 1.f / 60);
        const float now = weight("eyeBlinkLeft");
        blinks += now > .5f && before <= .5f, shut += now > .5f;
        check(now >= 0 && now <= 1 && near(now, weight("eyeBlinkRight"), 1e-6f), "Both lids fall together");
        before = now;
    }
    check(blinks > 35 && blinks < 95, std::to_string(blinks) + " blinks in two minutes");
    check(float(shut) / float(blinks) < 14, "A blink is short");
    // The names that other tools write.
    for (const auto& [left, right] : {std::pair{"Eye_Blink_L", "Eye_Blink_R"}, std::pair{"Face.M_F00_Fcl_EYE_Close_L", "Face.M_F00_Fcl_EYE_Close_R"}, std::pair{"eyeBlink_L", "eyeBlink_R"}}) {
        auto other = rig;
        other.morphs[0].name = left, other.morphs[1].name = right;
        const auto found = findFace(other);
        const bool vroid = std::string_view(left).starts_with("Face.");
        check(vroid || (found.blinkLeft.size() == 1 && found.blinkRight.size() == 1), std::string(left) + " is a blink");
    }
}

// Models whose mouth has only a few shapes for speech, or one.
void fewShapes() {
    Rig rig = person();
    const auto named = [&](std::initializer_list<const char*> names) {
        rig.morphs.clear();
        for (const auto* name : names)
            rig.morphs.push_back({name, 0, {{0, {0, .01f, 0}, {}, {}}}});
        return findFace(rig).mouth;
    };
    const auto is = [](const std::vector<ExpressionPart>& parts, const char* name, float least) {
        return parts.size() == 1 && parts[0].shape == name && parts[0].weight >= least;
    };
    const auto vowels = named({"viseme_aa", "viseme_E", "viseme_I", "viseme_O", "viseme_U"});
    check(is(vowels[10], "viseme_aa", .8f) && is(vowels[13], "viseme_O", .8f) && is(vowels[14], "viseme_U", .8f), "Vowels alone speak");
    check(vowels[7].size() == 2 && vowels[7][0].shape == "viseme_I" && vowels[1].empty(), "and stand in for sounds that are made alike");
    const auto open = named({"mouthOpen", "mouthSmile"});
    check(is(open[10], "mouthOpen", 1) && is(open[14], "mouthOpen", .2f) && open[1].empty(), "One shape opens the mouth");
    check(named({"mouthSmile"})[10].empty(), "A smile does not speak");
}

void eyesLook() {
    for (const bool turned : {false, true}) {
        const Rig rig = person(turned);
        const auto found = findFace(rig);
        check(found.head == rig.bone("head") && found.neck == rig.bone("neck") && found.leftEye == rig.bone("eye.L") && found.rightEye == rig.bone("eye.R"), "It finds the joints");
        Face face(rig);
        face.blinking().every = 0;
        face.gaze().restless = 0;
        Actor actor(rig);
        actor.at = glm::translate(glm::mat4(1), glm::vec3(3, 0, 1)) * glm::rotate(glm::mat4(1), 1.f, glm::vec3(0, 1, 0));
        Player rest;
        check(rest.bind(rig), "bind");
        // Where an eye points: its rest pose looks along +Z.
        const auto sight = [&](const char* joint) {
            const auto id = std::size_t(rig.bone(joint));
            const glm::mat3 now(actor.at * actor.player.joints()[id]), then(rest.joints()[id]);
            return glm::normalize(now * glm::transpose(then) * glm::vec3(0, 0, 1));
        };
        const auto miss = [&](const char* joint, const glm::vec3& to) {
            const auto from = glm::vec3(actor.at * glm::vec4(at(actor.player, rig, joint), 1));
            return glm::degrees(std::acos(glm::clamp(glm::dot(sight(joint), glm::normalize(to - from)), -1.f, 1.f)));
        };
        for (const glm::vec3 to : {glm::vec3(0, 1.7f, 3), glm::vec3(1.5f, 1.2f, 1), glm::vec3(-1.6f, 2.2f, 2), glm::vec3(0, 1.68f, .6f)}) {
            const glm::vec3 world(actor.at * glm::vec4(to, 1));
            face.look(world);
            float first = 0;
            for (int i = 0; i < 120; ++i) {
                actor.step(face, 1.f / 60);
                if (i == 12)
                    first = std::max(miss("eye.L", world), miss("eye.R", world));
            }
            check(miss("eye.L", world) < .5f && miss("eye.R", world) < .5f, "Both eyes meet the target: " + std::to_string(miss("eye.L", world)));
            check(first < 16, "The eyes are there before the head: " + std::to_string(first));
        }
        // The head helps, and less than the eyes ask for.
        const auto headTurn = [&] {
            const auto id = std::size_t(rig.bone("head"));
            const auto way = glm::mat3(actor.player.joints()[id]) * glm::transpose(glm::mat3(rest.joints()[id])) * glm::vec3(0, 0, 1);
            return glm::degrees(std::atan2(way.x, way.z));
        };
        face.look(glm::vec3(actor.at * glm::vec4(3, 1.7f, 3, 1)));
        for (int i = 0; i < 120; ++i)
            actor.step(face, 1.f / 60);
        check(headTurn() > 22 && headTurn() < 38, "The head turns to the left of the character by " + std::to_string(headTurn()));
        // Beyond Gaze::lost it looks ahead.
        face.look(glm::vec3(actor.at * glm::vec4(-.2f, 1.7f, -4, 1)));
        for (int i = 0; i < 180; ++i)
            actor.step(face, 1.f / 60);
        check(std::abs(headTurn()) < 1, "It does not turn its head round");
        face.gaze().restless = 1;
        face.look(glm::vec3(actor.at * glm::vec4(0, 1.7f, 1, 1)));
        float most = 0, moved = 0;
        for (int i = 0; i < 600; ++i) {
            const auto was = sight("eye.L");
            actor.step(face, 1.f / 60);
            most = std::max(most, miss("eye.L", glm::vec3(actor.at * glm::vec4(0, 1.7f, 1, 1))));
            moved += glm::length(sight("eye.L") - was);
        }
        check(most > 1 && most < 6 && moved > .2f, "The eyes wander over a face, by " + std::to_string(most) + " degrees at most");
        check(!refusal([&] { face.look(glm::vec3(std::nanf(""))); }).empty(), "A place is finite");
    }
    // Older avatars look the other way.
    auto other = person();
    std::swap(other.bones[3].name, other.bones[4].name);
    check(findFace(other).forward == glm::vec3(0, 0, -1) && findFace(person()).forward == glm::vec3(0, 0, 1), "The eyes tell where the front is");
    // Lids go down with the eyes.
    const Rig rig = person();
    Face face(rig);
    face.blinking().every = 0;
    Actor actor(rig);
    face.look({0, .9f, .5f});
    for (int i = 0; i < 60; ++i)
        actor.step(face, 1.f / 60);
    check(actor.player.weights()[10] > .2f && actor.player.weights()[11] > .2f, "The lids go with the eyes");
}

void nothingToDo() {
    Rig rig = person();
    rig.morphs.clear(), rig.clips.clear();
    rig.bones.resize(1), rig.bindings.resize(1);
    for (auto& influence : rig.influences)
        influence.bindings[0] = 0;
    Face face(rig);
    Swing swing(rig);
    Player player;
    check(player.bind(rig), "bind");
    face.look({0, 1, 2}), face.blink(), face.mouth(std::array<float, 15>{});
    face.apply(player, {.seconds = .1f}), swing.apply(player, {.seconds = .1f});
    check(face.names().empty() && !face.has("happy") && swing.chains() == 0, "A crate has no face");
    check(refusal([&] { face.set("happy", 1); }).find("no expressions") != std::string::npos, "And says so");
}

void playerStorage() {
    auto rig = person();
    auto smaller = person(), moreBones = person();
    constexpr std::size_t count = 8192;
    rig.vertices.resize(count, rig.vertices.front());
    rig.influences.resize(count, rig.influences.front());
    rig.morphs[2].deltas.push_back({count - 1, {0, 1, 0}});
    Player a, b;
    const auto start = allocatedBytes.load();
    const bool first = a.bind(rig);
    const auto once = allocatedBytes.load();
    const bool second = b.bind(rig);
    const auto twice = allocatedBytes.load();
    check(first && second, "bind two players to one immutable rig");
    // Include validation, temporary storage and all poses. A copy of the vertices
    // alone costs 64 bytes each. A second packed colour array costs four each.
    check(once - start < count * 8 && twice - once < count * 2, "one rigid run, shared colours and no rest copy");
    std::cout << "CPU skin bind bytes, " << count << " rigid vertices with two shape endpoints: "
              << once - start << " first, " << twice - once << " next\n";
    auto left = rig.vertices, right = rig.vertices;
    const auto before = allocations.load();
    const auto* joints = a.joints().data();
    const bool played = a.play(0) && a.advance(.25) && b.drive(a.locals(), a.weights()) &&
                        a.morph("jawOpen", .8f) && a.skin(left, true) && b.skin(right, true) &&
                        b.play(0, true, .5f) && b.advance(.1);
    const bool noWorkBuffers = before == allocations;
    check(played && noWorkBuffers && a.joints().data() == joints && near(left.back().position.y - right.back().position.y, .6f, .0001f),
          "players share immutable tables and keep independent poses without frame allocations");
    auto copy = b;
    check(b.bindPose(rig) && !b.skin(left) && copy.skin(right) && a.skin(left), "rebinding one copy keeps the others usable");

    // Refuse the new packed colours. An old run must never be used with a
    // shorter stream, even if the caller catches the error and draws again.
    smaller.vertices.resize(count / 2, smaller.vertices.front());
    smaller.influences.resize(count / 2, smaller.influences.front());
    const auto interrupted = [&](auto attempt) {
        failAtBytes = sizeof(float) * smaller.vertices.size();
        try {
            attempt();
        } catch (const std::bad_alloc&) {
            return true;
        }
        failAtBytes = 0;
        return false;
    };
    check(interrupted([&] { (void)a.bind(smaller); }) && a.boundTo(rig) && a.skin(left) && copy.skin(right),
          "a failed table allocation preserves the previous binding");
    check(a.bind(smaller) && a.skin(std::span(left).first(smaller.vertices.size())), "retry with the shorter rig");
    moreBones.bones.resize(1024);
    check(interrupted([&] { (void)a.bindPose(moreBones); }) && !a.bound() && !a.advance(0) && a.bind(rig) && a.skin(left),
          "a partially resized pose stays unbound until a successful retry");
}

void costs(bool bench) {
    const Rig rig = person();
    const Limb limbs[]{{0, {0, 0, -.1f}, {0, .45f, -.1f}, .12f}, {2, {0, .05f, 0}, {0, .1f, 0}, .1f}};
    Face face(rig);
    Swing swing(rig, makeSwing(rig, std::array{hair()}, limbs));
    Actor actor(rig);
    actor.step(face, .01f), swing.apply(actor.player, {.seconds = .01f});
    face.look({1, 2, 3}), face.set("mouthSmile", .5f);
    const auto before = allocations.load();
    std::array<float, 15> shapes{};
    const auto start = std::chrono::steady_clock::now();
    const int rounds = bench ? 100000 : 300;
    for (int i = 0; i < rounds; ++i) {
        shapes[10] = float(i % 7) / 7;
        face.mouth(shapes);
        actor.step(face, 1.f / 60);
        swing.apply(actor.player, {.at = actor.at, .seconds = 1.f / 60});
    }
    const bool none = allocations == before; // First, because the text of a check may take memory itself.
    check(none, "A frame allocates nothing");
    if (bench)
        std::cout << std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / rounds << " microseconds for a face and five joints of hair\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        hairHangs();
        hairFollows();
        hairCollides();
        hairHolds();
        faceShows();
        eyesLook();
        fewShapes();
        nothingToDo();
        playerStorage();
        costs(argc > 1 && std::string(argv[1]) == "--bench");
        std::cout << "Swinging parts and faces pass\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
