#include "limbs.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace raysynapse::animation;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
bool close(glm::vec3 a, glm::vec3 b) {
    return glm::length(a - b) < 1e-4f;
}

Rig arm() {
    Rig rig;
    rig.bones = {{"base"}, {"link", 0}, {"tip", 1}};
    rig.bones[1].rest.translation.x = rig.bones[2].rest.translation.x = 1.f;
    rig.bindings = {{0}, {2, glm::translate(glm::mat4(1), glm::vec3(-2, 0, 0))}};
    rig.vertices = {{{2, 0, 0}, {0, 0, 1}, {.5f, 1}, {1, 0, 0, 1}, {1, .5f, 0, .3f}}};
    rig.influences = {{{1}, {1}}};
    rig.morphs = {{"lift", 0, {{0, {0, 1, 0}}}}};
    const glm::vec4 zero(0);
    rig.clips = {
        {"push",
         2,
         {
             {Channel::translation, 0, Interpolation::linear, {0, 2}, {zero, {2, 0, 0, 0}}},
             {Channel::weight,
              0,
              Interpolation::cubic,
              {0, 2},
              {zero, zero, {1, 0, 0, 0}, zero, {1, 0, 0, 0}, zero}},
         }},
        {"turn",
         1,
         {
             {Channel::translation, 0, Interpolation::step, {0, 1}, {zero, {4, 0, 0, 0}}},
             {Channel::rotation, 1, Interpolation::linear, {0, 1}, {{0, 0, 0, 1}, {0, 0, 1, 0}}},
         }},
    };
    return rig;
}

void timeline() {
    auto rig = arm();
    Player player;
    auto vertices = rig.vertices;
    check(!player.play(0) && !player.skin(vertices), "unbound player");
    check(player.bind(rig) && player.play(rig.clip("push"), false) && player.advance(1), "sample push");
    check(player.skin(vertices) && close(vertices[0].position, {3, .75f, 0}), "morph before skin");
    check(vertices[0].color == rig.vertices[0].color, "preserve vertex color");
    std::array<glm::mat4, 2> matrices;
    check(!player.writePalette(std::span(matrices).first(1)) && player.writePalette(matrices),
          "palette extent");
    check(close(glm::vec3(matrices[1][3]), {1, 0, 0}), "inverse bind");
    Player pose;
    auto untouched = rig.vertices;
    std::array<glm::mat4, 2> otherPalette;
    check(pose.bind(rig) && pose.skin(untouched) && pose.bindPose(rig) &&
              pose.play(rig.clip("push"), false) && pose.advance(1) &&
              pose.writePalette(otherPalette) && matrices == otherPalette &&
              pose.weights()[0] == player.weights()[0], "pose-only palette and morph parity");
    const auto atRest = untouched[0].position;
    Rig invalid;
    check(!pose.bindPose(invalid) && pose.boundTo(rig) && !pose.skin(untouched) &&
              untouched[0].position == atRest && pose.minimum() == glm::vec3(0) &&
              pose.maximum() == glm::vec3(0), "pose-only refusal and validation");
    check(pose.bind(rig) && pose.skin(untouched), "return to CPU skinning");
    check(player.layer(rig.clip("turn"), 1, .5f, true, rig.bone("link")), "masked additive blend");
    check(close(player.locals()[0].translation, {1, 0, 0}) &&
              close(glm::vec3(player.joints()[2][3]), {2, 1, 0}),
          "subtree motion");
    check(player.morph("lift", 0) && player.skin(vertices, true), "manual morph");
    check(close(vertices[0].position, {2, 1, 0}) && close(glm::vec3(vertices[0].color), {3, .75f, 0}) &&
              vertices[0].color.w == 33023.f,
          "previous position and packed color");
    check(player.seek(0) && player.play(1, false, 1) && player.advance(.5), "crossfade");
    check(close(player.locals()[0].translation, {.25f, 0, 0}), "outgoing clock stays live");
    const auto visible = player.joints()[2];
    check(player.play(0, true, 1), "interrupt blend");
    for (int i = 0; i < 4; i++) {
        check(glm::length(player.joints()[2][i] - visible[i]) < 1e-5f, "interrupted blend continuity");
    }
    check(player.seek(5) && player.time() == 1 && player.retimeMorph("lift", 0) && player.weights()[0] == 0,
          "wrapped sample and independent morph");
    check(player.play(1, false) && player.seek(2) && player.finished() &&
              player.locals()[0].translation.x == 4,
          "one-shot final step");

    std::vector<Cue> hits;
    const Cue cues[] = {{0, "start"}, {.25, "contact"}};
    check(sampleCues(cues, .25, 2.25, 1, hits) && hits.size() == 4 && hits.back().name == "contact" &&
              hits.front().time == 1,
          "cue boundaries");
    check(!sampleCues(cues, 0, 1e8, 1, hits) && hits.empty(), "bounded cue work");
}

void posePrototype() {
    const auto rig = arm();
    const auto prototype = [&] {
        Player p;
        check(p.bindPose(rig), "bind pose prototype");
        return p;
    }();
    Player direct;
    check(direct.bindPose(rig), "bind direct pose player");
    Player a = prototype, b = prototype;
    check(a.boundTo(rig) && b.boundTo(rig) && !a.driven() && a.clip() == -1 && a.time() == 0 &&
              std::ranges::equal(a.joints(), direct.joints()) &&
              std::ranges::equal(a.weights(), direct.weights()),
          "copied pose prototype matches direct bindPose");
    auto untouched = rig.vertices;
    const auto atRest = untouched[0].position;
    check(!a.skin(untouched) && untouched[0].position == atRest && a.minimum() == glm::vec3(0) &&
              a.maximum() == glm::vec3(0),
          "copied pose prototype stays pose-only");

    check(direct.play(rig.clip("push"), false) && direct.advance(1) &&
              direct.layer(rig.clip("turn"), 1, .5f, true, rig.bone("link")) && direct.morph("lift", .5f),
          "advance direct pose player");
    check(a.play(rig.clip("push"), false) && a.advance(1) &&
              a.layer(rig.clip("turn"), 1, .5f, true, rig.bone("link")) && a.morph("lift", .5f),
          "advance copied pose actor");
    check(b.play(rig.clip("turn"), false) && b.seek(1), "advance sibling actor independently");
    std::array<glm::mat4, 2> directPalette, copyPalette;
    check(direct.writePalette(directPalette) && a.writePalette(copyPalette) && directPalette == copyPalette &&
              std::ranges::equal(a.joints(), direct.joints()) &&
              std::ranges::equal(a.weights(), direct.weights()),
          "copied actor matches direct bindPose progression and palette");
    check(!std::ranges::equal(b.joints(), a.joints()) && prototype.clip() == -1 && prototype.time() == 0 &&
              !std::ranges::equal(prototype.joints(), a.joints()),
          "sibling and pristine prototype stay independent");

    check(b.bind(rig) && b.drive(a.locals(), a.weights()) && b.driven() && b.skin(untouched) &&
              b.minimum() != glm::vec3(0),
          "driven CPU-bound actor before reset");
    b = prototype;
    const auto afterReset = untouched[0].position;
    check(b.boundTo(rig) && !b.driven() && b.clip() == -1 && b.time() == 0 && !b.skin(untouched) &&
              untouched[0].position == afterReset && b.minimum() == glm::vec3(0) &&
              b.maximum() == glm::vec3(0) && std::ranges::equal(b.joints(), prototype.joints()) &&
              std::ranges::equal(b.weights(), prototype.weights()),
          "copy assignment resets actor to pristine pose-only state");
    check(b.play(rig.clip("push"), false) && b.advance(1) &&
              b.layer(rig.clip("turn"), 1, .5f, true, rig.bone("link")) && b.morph("lift", .5f) &&
              std::ranges::equal(b.joints(), direct.joints()),
          "reset actor advances cleanly");

    Player survivor;
    {
        Player scoped;
        check(scoped.bindPose(rig), "bind scoped prototype");
        survivor = scoped;
    }
    check(survivor.boundTo(rig) && survivor.play(rig.clip("push"), false) && survivor.advance(1) &&
              survivor.layer(rig.clip("turn"), 1, .5f, true, rig.bone("link")) && survivor.morph("lift", .5f) &&
              std::ranges::equal(survivor.joints(), direct.joints()),
          "copy outlives destroyed prototype");
}

void resumePlayback() {
    auto rig = arm(), edited = rig;
    std::swap(edited.clips[0], edited.clips[1]);
    Player live, staged;
    check(live.bind(rig) && live.play(0) && live.seek(1.5) && live.play(1, false, 1) &&
              live.advance(.25) && staged.bind(edited) && staged.resumeFrom(live),
          "resume a running fade by name");
    // The outgoing push loops during the fade. The incoming turn must stop on its final step.
    for (double step : {0., .375, .5}) {
        if (step > 0)
            check(live.advance(step) && staged.advance(step), "advance both players");
        check(staged.clip() == 0 && staged.time() == live.time() &&
                  staged.finished() == live.finished() &&
                  close(glm::vec3(staged.joints()[2][3]), glm::vec3(live.joints()[2][3])) &&
                  staged.weights()[0] == live.weights()[0],
              "both cursors and the fade continue after reordering");
    }

    auto shorter = rig;
    shorter.vertices[0].position.z = 1;
    shorter.clips[0].duration = 1;
    for (auto& track : shorter.clips[0].tracks)
        track.times.back() = 1;
    auto vertices = shorter.vertices;
    check(live.play(0, false) && live.seek(1) && staged.bind(shorter) && staged.resumeFrom(live) &&
              staged.time() == .5 && !staged.finished() && staged.skin(vertices) &&
              close(vertices[0].position, {3, .625f, 1}), // Cubic tangent remains one unit per second.
          "changed duration preserves phase on the new mesh");
    const auto atEdit = vertices[0].position;
    check(staged.skin(vertices, true) && close(glm::vec3(vertices[0].color), atEdit) &&
              staged.advance(.5) && staged.skin(vertices, true) && staged.finished() &&
              close(vertices[0].position, {4, 1, 1}) && close(glm::vec3(vertices[0].color), atEdit),
          "seed zero motion then pack the replacement pose as previous");
    check(live.seek(2) && staged.resumeFrom(live) && staged.time() == 1 && staged.finished(),
          "a completed one-shot stays at the new endpoint");

    auto hold = rig;
    hold.clips[0].duration = 3;
    check(live.bind(hold) && staged.bind(hold) && live.play(0) && live.seek(.9) &&
              staged.resumeFrom(live) && staged.time() == .9,
          "unchanged duration preserves exact seconds without a phase round trip");
}

void refusePlayback() {
    auto rig = arm();
    Player live;
    check(live.bind(rig) && live.play(0) && live.play(1, false, 1) && live.advance(.25),
          "prepare live fade");
    auto refuse = [&](const Rig& replacement) {
        Player staged;
        check(staged.bind(replacement) && staged.play(0, false) && staged.seek(.5) &&
                  !staged.resumeFrom(live) && staged.boundTo(replacement) && staged.clip() == 0 &&
                  staged.time() == .5 && close(staged.locals()[0].translation, {.5f, 0, 0}) &&
                  staged.advance(1.5) && staged.finished(),
              "failed resume preserves the staged cursor, pose and loop flag");
    };
    auto bad = rig;
    bad.clips[0].name = "Push";
    refuse(bad); // Outgoing name missing even though the incoming clip matches.
    bad = rig;
    bad.clips.push_back(rig.clips[1]);
    refuse(bad);
    check(live.play(0, true, 1), "interrupt fade");
    refuse(rig);
    check(live.bind(bad) && live.play(1), "play duplicate source clip by index");
    refuse(rig);
    auto blank = rig;
    blank.clips[0].name = " ";
    check(live.bind(blank) && live.play(0), "play unnamed clip by index");
    refuse(blank);
}

void skinRuns() {
    auto rig = arm();
    rig.clips.clear();
    rig.bindings[1].inverseBind = glm::mat4(1); // Adds two metres in X.
    rig.vertices.resize(7, rig.vertices.front());
    for (size_t i = 0; i < rig.vertices.size(); ++i)
        rig.vertices[i].position.x = static_cast<float>(i);
    const Influence root{{0}, {1}}, blend{{0, 1}, {.75f, .25f}}, reversed{{0, 1}, {.25f, .75f}};
    rig.influences = {root, root, blend, blend, reversed, reversed, root};
    rig.morphs = {
        {"empty", 1, {}}, {"lift", 0, {{4, {0, 1, 0}}, {2, {0, 2, 0}}}}, {"drop", 0, {{3, {0, -1, 0}}}}};
    Player player;
    auto vertices = rig.vertices;
    check(player.bind(rig) && player.morph("lift", 1) && player.skin(vertices, true), "grouped skin");
    const float x[] = {0, 1, 2.5f, 3.5f, 5.5f, 6.5f, 6};
    for (size_t i = 0; i < vertices.size(); ++i) {
        const float y = i == 2 ? 2.f : i == 4 ? 1.f : 0.f;
        check(close(vertices[i].position, {x[i], y, 0}) &&
                  close(glm::vec3(vertices[i].color), rig.vertices[i].position),
              "distinct weights and per-vertex motion");
    }
    check(player.morph("lift", 0) && player.morph("drop", 1) && player.skin(vertices, true),
          "switch active morph");
    check(close(vertices[2].position, {2.5f, 0, 0}) && close(vertices[4].position, {5.5f, 0, 0}) &&
              close(glm::vec3(vertices[2].color), {2.5f, 2, 0}) &&
              close(glm::vec3(vertices[4].color), {5.5f, 1, 0}) && close(player.minimum(), {0, -1, 0}) &&
              close(player.maximum(), {6.5f, 0, 0}),
          "restore unsorted morph endpoints and preserve motion");
    auto other = rig;
    other.vertices.back().position.z = 3;
    check(player.bind(other) && player.morph("lift", 1) && player.skin(vertices) &&
              close(vertices.back().position, {6, 0, 3}),
          "rebind resets untouched vertices");
    auto empty = other;
    empty.morphs.resize(1);
    check(player.bind(empty) && player.skin(vertices) && close(vertices[2].position, {2.5f, 0, 0}),
          "nonzero empty shape leaves rest vertices intact");
}

void replacementTables() {
    const auto rig = arm();
    auto edit = rig;
    auto vertices = rig.vertices;
    Player original, replacement;
    check(original.bind(rig) && replacement.bind(edit), "same-size players");
    // The old table remains live on original. Replace the other rig at the
    // same address, changing only one input at a time.
    replacement = Player{};
    edit.vertices[0].color = {0, 1, 0, 1};
    check(replacement.bind(edit) && replacement.skin(vertices, true) && vertices[0].color.w == 65280,
          "recheck packed colour on replacement");
    Player retained = replacement;
    auto other = edit;
    other.influences[0] = {{0}, {1}};
    check(replacement.bind(other) && replacement.play(1, false) && replacement.seek(1) &&
              replacement.skin(vertices) && close(vertices[0].position, {6, 0, 0}),
          "same run count, different binding");
    check(retained.play(1, false) && retained.seek(1) && retained.skin(vertices) && close(vertices[0].position, {4, 0, 0}),
          "older binding remains independent");
    auto altered = other;
    altered.morphs.push_back({"also", 0, {{0, {0, -2, 0}}}});
    check(replacement.bind(altered) && replacement.morph("lift", 1) && replacement.morph("also", .25f) &&
              replacement.skin(vertices, true) && close(vertices[0].position, {2, .5f, 0}) &&
              close(glm::vec3(vertices[0].color), {4, 0, 0}), "overlapping morphs preserve motion once");
    const auto saved = vertices[0];
    check(replacement.amend([](auto, auto weights) { weights[1] = std::numeric_limits<float>::infinity(); }) &&
              !replacement.skin(vertices, true) && vertices[0].position == saved.position && vertices[0].color == saved.color,
          "bad later weight refuses before staging any vertices");
}

void deformation() {
    auto rig = arm();
    Player player;
    check(player.bind(rig) && player.reach(0, 1, 2, {1, 1, 0}, {1, 0, 0}), "two-link solver");
    check(close(glm::vec3(player.joints()[2][3]), {1, 1, 0}), "reach target");
    check(player.aim(2, {1, 0, 0}, {1, 1, 1}, 3.15f) && close(glm::vec3(player.joints()[2][0]), {0, 0, 1}),
          "aim target");

    auto mirrored = arm();
    mirrored.bones[0].rest.scale = {-2, 3, 1};
    mirrored.bindings.clear();
    auto& inf = mirrored.influences[0];
    for (uint32_t i = 0; i < 8; i++) {
        mirrored.bindings.push_back({0, glm::translate(glm::mat4(1), glm::vec3(i, 0, 0))});
        inf.bindings[i] = i;
        inf.weights[i] = 1.f / 8;
    }
    auto vertices = mirrored.vertices;
    check(player.bind(mirrored) && player.skin(vertices) && close(vertices[0].position, {-11, 0, 0}),
          "eight influences");
    check(close(vertices[0].normal, {0, 0, 1}) && close(glm::vec3(vertices[0].tangent), {-1, 0, 0}) &&
              vertices[0].tangent.w == -1,
          "mirrored tangent basis");
    rig.bones[0].parent = 1;
    check(!player.skin(mirrored.vertices), "refuse in-place writes into borrowed rest data");
    check(!player.bind(rig) && player.boundTo(mirrored) && player.skin(vertices),
          "failed bind keeps prior pose");
    rig = arm();
    rig.clips[0].tracks[1].times[1] = 0;
    check(!player.bind(rig), "repeated key time");
    rig = arm();
    rig.influences[0].weights[0] = .8f;
    check(!player.bind(rig), "invalid influence sum");
    Player moved(std::move(player));
    check(moved.boundTo(mirrored) && !player.bound() && !player.play(0) && !player.skin(vertices),
          "move preserves only the destination binding");
    check(player.bind(mirrored) && player.skin(vertices), "rebind moved-from player");
}

// One library of clips on two bodies: a rig with other lengths, another joint order, a joint of
// its own and no morph.
void sharedClips() {
    const auto library = arm();
    Rig tall;
    tall.bones = {{"base"}, {"hat", 0}, {"link", 0}, {"tip", 2}};
    tall.bones[0].rest.translation.y = 1;
    tall.bones[2].rest.translation.x = tall.bones[3].rest.translation.x = 2;
    tall.bindings = {{3, glm::mat4(1)}};
    tall.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4(1)}};
    tall.influences = {{{0}, {1}}};
    check(shareClips(tall, library, 2) == 1, "one morph track has no target");
    std::string error;
    check(tall.validate(error) && tall.clips.size() == 2, "shared clips are valid");
    Player player;
    check(player.bind(tall) && player.play(tall.clip("push"), false) && player.advance(1), "play a shared clip");
    // Rest height stays, the travel of one unit doubles and the longer links keep their length.
    check(close(player.joints()[3][3], {6, 1, 0}), "a shared translation keeps the rest offset");
    check(player.play(tall.clip("turn"), false) && player.advance(1), "play a shared turn");
    check(close(player.joints()[3][3], {8, 1, 0}), "a shared rotation finds its joint by name");

    const auto refuses = [&](Rig rig, const Rig& from, float scale, const char* named) {
        const auto before = rig.clips.size();
        try {
            (void)shareClips(rig, from, scale);
        } catch (const std::invalid_argument& e) {
            check(std::string_view(e.what()).contains(named) && rig.clips.size() == before, "a refusal names its cause");
            return;
        }
        check(false, "a wrong library was accepted");
    };
    refuses(tall, library, 1, "push");
    refuses(tall, library, 0, "travelScale");
    auto bent = tall;
    bent.clips.clear();
    bent.bones[2].rest.rotation = glm::angleAxis(.1f, glm::vec3(0, 0, 1));
    refuses(bent, library, 1, "link");
    auto stranger = bent;
    for (auto& bone : stranger.bones)
        bone.name += "2";
    refuses(stranger, library, 1, "push");
}

void limbCapsules() {
    // An upper and a lower limb of different thickness, with a twist joint, a hand and two fingers
    // of the same name.
    Rig rig;
    rig.bones = {{"top"}, {"twist", 0}, {"mid", 0}, {"hand", 2}, {"finger", 3}, {"finger", 3}};
    rig.bones[0].rest.translation = {0, 2, 0};
    rig.bones[1].rest.translation = {0, -.5f, 0};
    rig.bones[2].rest.translation = rig.bones[3].rest.translation = {0, -1, 0};
    rig.bones[4].rest.translation = {-.03f, -.1f, 0};
    rig.bones[5].rest.translation = {.03f, -.1f, 0};
    std::vector<uint32_t> triangles;
    const auto tube = [&](uint32_t bone, glm::vec3 joint, glm::vec3 from, float length, float radius) {
        const auto binding = uint32_t(rig.bindings.size()), first = uint32_t(rig.vertices.size());
        for (uint32_t ring = 0; ring < 20; ++ring)
            for (uint32_t i = 0; i < 12; ++i) {
                const uint32_t a = first + ring * 12 + i, b = first + ring * 12 + (i + 1) % 12;
                triangles.insert(triangles.end(), {a, b, a + 12, b, b + 12, a + 12});
            }
        rig.bindings.push_back({bone, glm::translate(glm::mat4(1), -joint)});
        for (int ring = 0; ring <= 20; ++ring)
            for (int i = 0; i < 12; ++i) {
                const float a = float(i) * glm::pi<float>() / 6;
                Vertex v{};
                v.position = from + glm::vec3(radius * std::cos(a), -length * float(ring) / 20, radius * std::sin(a));
                v.normal = {0, 0, 1}, v.tangent = {1, 0, 0, 1};
                rig.vertices.push_back(v);
                rig.influences.push_back({{binding, 0}, {.8f, .2f}});
            }
    };
    tube(0, {0, 2, 0}, {0, 2, 0}, .5f, .2f);
    tube(1, {0, 1.5f, 0}, {0, 1.5f, 0}, .5f, .2f);
    tube(2, {0, 1, 0}, {0, 1, 0}, 1, .1f);
    tube(3, {0, 0, 0}, {0, 0, 0}, .1f, .06f);
    tube(4, {-.03f, -.1f, 0}, {-.03f, -.1f, 0}, .08f, .012f);
    tube(5, {.03f, -.1f, 0}, {.03f, -.1f, 0}, .08f, .012f);
    const auto limbs = fitLimbs(rig, triangles, 2);
    check(limbs.size() == 2 && limbs[0].bone == 0 && limbs[1].bone == 2, "small joints join the limb above them");
    check(std::abs(limbs[0].radius - .2f) < .01f && std::abs(limbs[1].radius - .1f) < .01f, "a limb is as thick as its mesh");
    const auto all = fitLimbs(rig, triangles, 16);
    check(all.size() >= 3 && all.size() <= 6 && all[0].bone == 0, "twist joints count as their limb and other joints keep their capsule");
    const auto single = fitLimbs(rig, triangles, 1);
    check(single.size() == 1 && glm::distance(single[0].a, single[0].b) > 1.7f, "one capsule for the whole rig");
    Player player;
    std::vector<raysynapse::render::shade::Capsule> out;
    check(!appendCapsules(limbs, player, glm::mat4(1), 1, out) && out.empty(), "an unbound player adds nothing");
    check(player.bind(rig), "bind the limbs");
    const auto place = glm::scale(glm::translate(glm::mat4(1), glm::vec3(5, 0, 0)), glm::vec3(2));
    check(appendCapsules(limbs, player, place, 7, out) && out.size() == 2 && out[0].body == 7, "add a posed character");
    const auto high = out[0].a.y > out[0].b.y ? out[0].a : out[0].b, low = out[0].a.y > out[0].b.y ? out[0].b : out[0].a;
    check(glm::distance(high, {5, 3.6f, 0}) < .05f && glm::distance(low, {5, 2.4f, 0}) < .05f && std::abs(out[0].radius - .4f) < .02f,
          "capsules follow the joints and the size of the character");
    raysynapse::render::shade::validate(out);
    const std::array foreign{Limb{.bone = 99, .radius = 1}};
    check(!appendCapsules(foreign, player, place, 8, out) && out.size() == 2, "limbs of another rig add nothing");
    const auto refuses = [](const Rig& bad, std::span<const uint32_t> mesh, unsigned most) {
        try {
            (void)fitLimbs(bad, mesh, most);
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    const std::array<uint32_t, 3> beyond{0, 1, 99999};
    check(refuses(rig, triangles, 0) && refuses(rig, triangles, 17) && refuses(Rig{}, triangles, 4), "wrong counts and empty rigs are refused");
    check(refuses(rig, {}, 4) && refuses(rig, beyond, 4) && refuses(rig, std::span(triangles).first(4), 4), "foreign triangles are refused");
}
} // namespace

int main() try {
    timeline();
    posePrototype();
    resumePlayback();
    refusePlayback();
    skinRuns();
    replacementTables();
    deformation();
    sharedClips();
    limbCapsules();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
