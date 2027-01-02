// SPDX-License-Identifier: MIT
// Usage: relay-check <relay.rig> <spare.rig>. Expected values derive from
// instrument.py, not the player: the lever turns -3 degrees about Blender Y (+3
// about glTF Z) through the journal at Z=69 mm.
#include "instrument.hpp"
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
using glm::vec3;
int failures = 0;
void expect(bool ok, const char* what, double t = -1) {
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL %s (t=%g)\n", what, t);
    }
}
const float press = glm::radians(3.f);
const vec3 journal{0, .069f, 0}, tipRest{-.078f, .058f, 0}; // Silver tip underside: (-78, 61-3) mm.
vec3 turn(vec3 p, float a) {
    p -= journal;
    return journal + vec3(p.x * std::cos(a) - p.y * std::sin(a), p.x * std::sin(a) + p.y * std::cos(a), p.z);
}
bool near(vec3 a, vec3 b, float e = 3e-5f) {
    return glm::all(glm::lessThanEqual(glm::abs(a - b), vec3(e)));
}
float ease(double x) {
    float f = float(x);
    return f * f * (3 - 2 * f);
} // Player cross-fade curve.
std::vector<vec3> positions(const Instrument& k) {
    std::vector<vec3> out;
    for (auto& v : std::span(k.scene.vertices).subspan(k.actor.firstVertex, k.actor.rig.vertices.size()))
        out.push_back(v.position);
    return out;
}
// Fixed seek: pure clip pose, paused, exact AABB in every draw, lever rigid and
// everything else still.
void sample(Instrument& k, const std::vector<vec3>& rest, const std::vector<bool>& lever, double t, float a) {

    k.seek(t);
    double length = k.actor.rig.clips[size_t(k.clips[k.selected])].duration;
    expect(k.paused && std::abs(k.player.time() - std::fmod(std::max(0., t), length)) < 1e-9,
           "seek is absolute and wraps", t);
    expect(near(k.tip(), turn(tipRest, a), 2e-5f) && k.closed() == (a > .99f * press), "contact tip", t);
    auto now = positions(k);
    vec3 lo(1e30f), hi(-1e30f);
    bool rigid = true;
    for (size_t i = 0; i < now.size(); ++i) {
        rigid &= near(now[i], lever[i] ? turn(rest[i], a) : rest[i]);
        lo = glm::min(lo, now[i]), hi = glm::max(hi, now[i]);
    }
    expect(rigid, "lever turns rigidly about the journal and fixed parts stay", t);
    for (uint32_t d = 0; d < k.actor.drawCount; ++d)
        expect(k.scene.draws[k.actor.firstDraw + d].minimum == lo &&
                   k.scene.draws[k.actor.firstDraw + d].maximum == hi,
               "draw bounds equal skinned AABB", t);
    k.step(.25);
    expect(positions(k) == now && k.player.time() == std::fmod(std::max(0., t), length), "paused clock", t);
}
void run(Instrument& k) {
    const auto& rig = k.actor.rig;
    for (int c : k.clips)
        expect(std::abs(rig.clips[size_t(c)].duration - 3.f) < 1e-4f, "180 frames at 60 Hz");
    k.reset();
    expect(near(vec3(k.player.joints()[size_t(k.pivot)][3]), journal, 1e-6f), "journal at 69 mm");
    auto rest = positions(k);
    std::vector<bool> lever(rest.size());
    float fixedTop = -1, leverBottom = 1;
    for (size_t i = 0; i < rest.size(); ++i) {
        const auto& inf = rig.influences[i];
        expect(inf.weights[0] == 1 && inf.weights[1] == 0, "rigid single binding per vertex");
        for (int b = int(rig.bindings[inf.bindings[0]].bone); b >= 0 && !lever[i];
             b = rig.bones[size_t(b)].parent)
            lever[i] = b == k.pivot;
        if (std::abs(rest[i].x + .078f) < .004f && std::abs(rest[i].z) < .004f)
            (lever[i] ? leverBottom = std::min(leverBottom, rest[i].y)
                      : fixedTop = std::max(fixedTop, rest[i].y));
    }
    // Contact oracle: fixed silver top at 52.2+1.7 mm; the pressed tip lands on
    // it, 4.1 mm above at rest.
    expect(std::abs(fixedTop - .0539f) < 1e-4f && std::abs(leverBottom - tipRest.y) < 1e-4f, "contact faces");
    expect(std::abs(turn(tipRest, press).y - fixedTop) < 1e-4f && tipRest.y - fixedTop > .004f,
           "contact gap");
    // Plateaus (frame, pressed) from the authored pulses, including a wrap and a
    // negative clamp.
    const std::pair<double, bool> call[] = {{-60, 0}, {2, 0},  {12, 1}, {25, 0},  {36, 1}, {48, 0},
                                            {60, 1},  {71, 0}, {95, 1}, {150, 0}, {192, 1}};
    const std::pair<double, bool> reply[] = {{3, 0}, {30, 1}, {58, 0}, {85, 1}, {113, 0}, {135, 1}, {170, 0}};
    for (auto [f, on] : call)
        sample(k, rest, lever, f / 60, on ? press : 0);
    k.change(); // Seek during the fade cancels it.
    for (auto [f, on] : reply)
        sample(k, rest, lever, f / 60, on ? press : 0);
    // Blend continuity: Call held at 1.5 s fades into open Reply; smoothstep(0.5)
    // is half the press.
    k.reset();
    k.seek(1.5);
    vec3 before = k.tip();
    k.change();
    expect(k.selected == 1 && !k.paused && k.player.clip() == k.clips[1] && near(k.tip(), before, 1e-6f),
           "fade start");
    k.step(.09);
    expect(near(k.tip(), turn(tipRest, press / 2)), "fade midpoint");
    k.step(.1); // Fade done; Reply at frame 11.4 is pressed.
    expect(near(k.tip(), turn(tipRest, press)), "fade end");
    float s = ease(.05 / double(.18f)), a = press * (1 - s);
    k.change();
    k.step(.05); // Live Reply (pressed) into Call frame 3 (open).
    expect(near(k.tip(), turn(tipRest, a)), "live outgoing blend");
    before = k.tip();
    k.change(); // Second interruption snapshots the visible pose.
    expect(near(k.tip(), before, 1e-6f), "interruption continuity");
    k.step(.05);
    expect(near(k.tip(), turn(tipRest, a * (1 - s))), "frozen snapshot blend");
    sample(k, rest, lever, .5, press); // Cancel mid-fade: pure Reply frame 30.
    k.reset();
    expect(!k.paused && k.selected == 0 && k.player.time() == 0 && positions(k) == rest, "reset");
    k.step(-1), k.step(NAN);
    expect(positions(k) == rest, "invalid steps ignored");
    k.step(.2);
    expect(near(k.tip(), turn(tipRest, press)) && k.closed(), "clock resumes after reset");
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 3)
        return std::fprintf(stderr, "usage: %s <relay.rig> <spare.rig>\n", argv[0]), 2;
    for (auto bad : {std::filesystem::path(argv[1]) / "absent.rig", std::filesystem::path(__FILE__)})
        try {
            Instrument k(bad);
            expect(false, "accepted invalid file");
        } catch (const std::exception&) {
        }
    Instrument a(argv[1]),
        b(argv[2]); // Both alive at once, each with its own scene and rig.
    bool distinct = a.scene.vertices.size() != b.scene.vertices.size();
    for (auto& m : a.scene.materials)
        distinct |= std::none_of(b.scene.materials.begin(), b.scene.materials.end(),
                                 [&](auto& n) { return n.base == m.base; });
    expect(distinct, "inputs differ (enamel, knob or engraving)");
    run(a);
    run(b);
    Instrument reference(argv[1]);
    reference.reuse = false;
    a.reset();
    auto begin = a.scene.deform.revision;
    for (int tick = 0; tick < 360; ++tick) {
        if (tick == 180) {
            a.change();
            reference.change();
        }
        a.step(1. / 60);
        reference.step(1. / 60);
        expect(std::memcmp(a.scene.vertices.data(), reference.scene.vertices.data(),
                           a.scene.vertices.size() * sizeof(raysynapse::render::Vertex)) == 0,
               "identical skin", tick / 60.);
        expect(a.closed() == reference.closed() && a.player.minimum() == reference.player.minimum() &&
                   a.player.maximum() == reference.player.maximum(),
               "contact and bounds", tick / 60.);
    }
    const auto changes = a.scene.deform.revision - begin;
    std::printf("360 steps, %llu skin updates including one blend, %zu bytes per "
                "update\n",
                static_cast<unsigned long long>(changes),
                a.scene.vertices.size() * sizeof(raysynapse::render::Vertex));
    expect(changes > 0 && changes < 180, "at least half the updates avoided on the fixed route");
    a.seek(1.5);
    auto held = positions(a);
    auto revision = a.scene.deform.revision;
    b.reset(), b.change(), b.step(.3);
    expect(positions(a) == held && a.scene.deform.revision == revision && a.player.boundTo(a.actor.rig) &&
               !a.player.boundTo(b.actor.rig) && b.player.boundTo(b.actor.rig),
           "independent instruments");
    std::printf("relay check: %d failures\n", failures);
    return failures != 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "relay check: %s\n", e.what());
    return 1;
}
