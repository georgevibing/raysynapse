#include "animation.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace engine::animation;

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
} // namespace

int main() try {
    timeline();
    skinRuns();
    deformation();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
