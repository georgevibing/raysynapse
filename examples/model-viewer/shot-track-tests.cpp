#include "shot-player.hpp"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace model_viewer;
using V3 = glm::vec3;
constexpr double kNanD = std::numeric_limits<double>::quiet_NaN(),
                 kInfD = std::numeric_limits<double>::infinity();
constexpr float kNanF = std::numeric_limits<float>::quiet_NaN(),
                kInfF = std::numeric_limits<float>::infinity();
void req(bool ok, const char *msg) {
    if (!ok)
        throw std::runtime_error(msg);
}
template <class Fn> void reqInvalid(Fn &&fn, const char *msg) {
    try {
        fn();
    } catch (const std::invalid_argument &) {
        return;
    }
    throw std::runtime_error(msg);
}
ShotTrack makeTrack(std::initializer_list<ShotKey> ks) {
    ShotTrack t;
    for (const auto &k : ks)
        t.add(k);
    return t;
}
bool poseEq(const ShotPose &a, const ShotPose &b) {
    return a.shot == b.shot && a.eye == b.eye && a.forward == b.forward;
}
void checkPose(const ShotPose &got, const ShotPose &exp, float eyeEps, float fwdEps, const char *msg) {
    auto near = [](const V3 &a, const V3 &b, float eps) {
        return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z) &&
               std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z)}) <= eps;
    };
    const float len = glm::length(got.forward);
    req(got.shot == exp.shot && near(got.eye, exp.eye, eyeEps) && near(got.forward, exp.forward, fwdEps) &&
            std::isfinite(len) && std::abs(len - 1.0f) <= 1e-5f,
        msg);
}
ShotPose oracle(const ShotKey &a, const ShotKey &b, double frame, unsigned shot) {
    const double u = (a.frame == b.frame)
                         ? 0.0
                         : std::clamp((frame - double(a.frame)) / double(b.frame - a.frame), 0.0, 1.0);
    const double s = u * u * (3.0 - 2.0 * u);
    auto mix = [s](float p, float q) { return double(p) + s * (double(q) - double(p)); };
    const double ex = mix(a.eye.x, b.eye.x), ey = mix(a.eye.y, b.eye.y), ez = mix(a.eye.z, b.eye.z);
    const double dx = mix(a.target.x, b.target.x) - ex, dy = mix(a.target.y, b.target.y) - ey,
                 dz = mix(a.target.z, b.target.z) - ez;
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    return {{float(ex), float(ey), float(ez)}, {float(dx / len), float(dy / len), float(dz / len)}, shot};
}
ShotPose keyPose(const ShotKey &k, unsigned shot) { return oracle(k, k, 0.0, shot); }

void testEmptyAndFirstKey() {
    ShotTrack t;
    req(t.empty() && t.lastFrame() == 0u, "empty state");
    for (double f : {0.0, -1.0, 12.5, kNanD, kInfD, -kInfD})
        reqInvalid([&] { (void)t.sample(f); }, "empty sample");
    for (ShotKey bad :
         {ShotKey{1u, {0.f, 0.f, 2.f}, V3{0.f}, true}, ShotKey{0u, {0.f, 0.f, 2.f}, V3{0.f}, false}})
        reqInvalid([&] { t.add(bad); }, "invalid first key");
    req(t.empty() && t.lastFrame() == 0u, "failed first add");
    const ShotKey k0{0u, {1.f, 2.f, 3.f}, {4.f, 1.f, -1.f}, true};
    t.add(k0);
    req(!t.empty() && t.lastFrame() == 0u, "single-key meta");
    for (double f : {-1000.0, -0.0, 0.0, 0.25, 1e9})
        checkPose(t.sample(f), keyPose(k0, 0u), 1e-6f, 1e-6f, "single clamp");
    for (double bad : {kNanD, -kNanD, kInfD, -kInfD})
        reqInvalid([&] { (void)t.sample(bad); }, "non-finite sample");
}

void testSmoothstepAndPrecision() {
    const ShotKey k0{0u, {0.f, 1.f, 5.f}, V3{0.f}, true}, k1{30u, {4.f, 3.f, 5.f}, {2.f, 1.f, 1.f}, false},
        k2{90u, {4.f, 2.f, 9.f}, {2.f, 0.5f, 3.f}, false};
    const ShotTrack t = makeTrack({k0, k1, k2});
    req(t.lastFrame() == 90u, "lastFrame");
    for (double f : {-50.0, -0.0, 0.0})
        checkPose(t.sample(f), keyPose(k0, 0u), 1e-6f, 1e-6f, "low clamp");
    for (double f : {90.0, 90.5, 1e12})
        checkPose(t.sample(f), keyPose(k2, 0u), 1e-6f, 1e-6f, "high clamp");
    for (double f : {0.5, 7.5, 15.0, 22.5, 29.75})
        checkPose(t.sample(f), oracle(k0, k1, f, 0u), 1e-5f, 1e-5f, "seg0");
    for (double f : {30.0, 45.0, 89.9})
        checkPose(t.sample(f), oracle(k1, k2, f, 0u), 1e-5f, 1e-5f, "seg1");
    req(std::abs(t.sample(7.5).eye.x - 4.f * 0.15625f) <= 1e-5f &&
            std::abs(t.sample(22.5).eye.x - 4.f * 0.84375f) <= 1e-5f,
        "ease");
    const ShotKey h0{0u, {9000.f, 0.f, 0.f}, {9000.f, 0.f, -1.f}, true},
        h1{107998u, {9000.f, 0.f, 0.f}, {9000.f, 0.f, -0.5f}, true},
        h2{108000u, {9002.f, 0.25f, 0.f}, {9002.f, 0.25f, -0.5f}, false};
    const ShotTrack hi = makeTrack({h0, h1, h2});
    req(hi.lastFrame() == 108000u, "max frame");
    for (double f : {107998.0, 107998.3, 107999.5, 108000.0})
        checkPose(hi.sample(f), oracle(h1, h2, f, 1u), 1e-3f, 1e-5f, "precision");
}

void testCutsAndSeeks() {
    const ShotKey k[] = {{0u, {0.f, 0.f, 3.f}, V3{0.f}, true},
                         {30u, {3.f, 0.f, 3.f}, {1.f, 0.f, 0.f}, false},
                         {60u, {-2.f, 1.f, -4.f}, V3{0.f}, true},
                         {75u, {0.f, 5.f, 2.f}, V3{0.f}, true},
                         {105u, {2.f, 5.f, 2.f}, {2.f, 0.f, 0.f}, false},
                         {120u, {10.f, 0.f, 0.f}, V3{0.f}, true}};
    const ShotTrack t = makeTrack({k[0], k[1], k[2], k[3], k[4], k[5]});
    struct P {
        double f;
        ShotPose exp;
        float eps;
    };
    for (const P &p :
         {P{30.0, keyPose(k[1], 0u), 1e-6f}, P{std::nextafter(60.0, 0.0), keyPose(k[1], 0u), 1e-6f},
          P{60.0, keyPose(k[2], 1u), 1e-6f}, P{std::nextafter(75.0, 0.0), keyPose(k[2], 1u), 1e-6f},
          P{75.0, keyPose(k[3], 2u), 1e-6f}, P{90.0, oracle(k[3], k[4], 90.0, 2u), 1e-5f},
          P{std::nextafter(120.0, 0.0), keyPose(k[4], 2u), 1e-6f}, P{120.0, keyPose(k[5], 3u), 1e-6f},
          P{500.0, keyPose(k[5], 3u), 1e-6f}, P{15.0, oracle(k[0], k[1], 15.0, 0u), 1e-5f},
          P{120.0, keyPose(k[5], 3u), 1e-6f}, P{std::nextafter(60.0, 0.0), keyPose(k[1], 0u), 1e-6f},
          P{-10.0, keyPose(k[0], 0u), 1e-6f}})
        checkPose(t.sample(p.f), p.exp, p.eps, p.eps, "cut/seek");
}

void testDirectionsAndBridges() {
    const V3 z{0.f};
    req(makeTrack({{0u, z, {1.f, 20.f, 0.f}, true},
                   {10u, z, {1.f, -20.f, 0.f}, true},
                   {20u, z, {0.015625f, 0.3125f, 0.f}, true},
                   {30u, z, {0.f, -0.3125f, -0.015625f}, true}})
                .lastFrame() == 30u,
        "boundary dirs");
    for (const V3 &tgt :
         {z, V3{0.f, 5.f, 0.f}, V3{0.f, -5.f, 0.f}, V3{0.009f, 0.f, 0.f}, V3{0.f, 0.f, -0.009f},
          V3{0.006f, 0.f, 0.006f}, V3{1.f, 20.01f, 0.f}, V3{0.f, -20.01f, 1.f}, V3{0.1f, 2.05f, 0.f}}) {
        ShotTrack t0, t1 = makeTrack({{0u, {0.f, 0.f, 2.f}, z, true}});
        reqInvalid([&] { t0.add({0u, z, tgt, true}); }, "bad first dir");
        reqInvalid([&] { t1.add({10u, z, tgt, true}); }, "bad cut dir");
    }
    const ShotKey bridges[][2] = {{{0u, {0.f, 0.f, 2.f}, z, true}, {30u, {0.f, 0.f, -2.f}, z, false}},
                                  {{0u, z, {1.f, 0.f, 0.f}, true}, {30u, z, {-3.f, 0.f, 0.f}, false}},
                                  {{0u, z, {1.f, 0.f, 0.005f}, true}, {30u, z, {-1.f, 0.f, 0.005f}, false}},
                                  {{0u, z, {1.f, 5.f, 0.1f}, true}, {30u, z, {-1.f, 5.f, 0.1f}, false}}};
    for (const auto &pair : bridges) {
        ShotTrack sm = makeTrack({pair[0]}), ct = makeTrack({pair[0]});
        reqInvalid([&] { sm.add(pair[1]); }, "invalid bridge");
        ShotKey cutB = pair[1];
        cutB.cut = true;
        ct.add(cutB);
        req(ct.sample(30.0).shot == 1u, "cut skips bridge");
    }
    const ShotKey sa{0u, z, {1.f, 0.2f, 0.02f}, true}, sb{20u, z, {-1.f, 0.2f, 0.02f}, false};
    checkPose(makeTrack({sa, sb}).sample(10.0), oracle(sa, sb, 10.0, 0u), 1e-5f, 1e-5f, "safe near-miss");
}

void testBoundsCapacityAndRollback() {
    req(makeTrack({{0u, V3{-10000.f}, {-9999.f, -10000.f, -10000.f}, true},
                   {30u, V3{10000.f}, {9999.f, 10000.f, 10000.f}, true}})
                .lastFrame() == 30u,
        "bounds");
    for (float bad :
         {std::nextafter(10000.f, 20000.f), std::nextafter(-10000.f, -20000.f), kNanF, kInfF, -kInfF})
        for (int a = 0; a < 3; ++a) {
            V3 e{0.f, 0.f, 2.f}, g{0.f};
            e[a] = bad;
            ShotTrack te, tg;
            reqInvalid([&] { te.add({0u, e, g, true}); }, "bad eye");
            e = {0.f, 0.f, 2.f};
            g[a] = bad;
            reqInvalid([&] { tg.add({0u, e, g, true}); }, "bad target");
        }
    ShotTrack full;
    for (unsigned i = 0u; i < 256u; ++i)
        full.add({i, {float(i), 0.f, 2.f}, {float(i), 0.f, 0.f}, i == 0u || (i % 64u == 0u)});
    const ShotPose fullEnd = full.sample(255.0);
    req(full.lastFrame() == 255u && fullEnd.shot == 3u, "256 capacity");
    for (bool c : {false, true})
        reqInvalid([&] { full.add({256u, {256.f, 0.f, 2.f}, {256.f, 0.f, 0.f}, c}); }, "257th");
    req(full.lastFrame() == 255u && poseEq(full.sample(255.0), fullEnd), "capacity rollback");

    const V3 e0{0.f, 0.f, 2.f}, g0{1.f, 0.f, 2.f};
    const ShotKey r2{60u, e0, g0, true}, r3{90u, {0.f, 0.5f, 4.f}, {2.f, 0.5f, 4.f}, false};
    ShotTrack rb =
        makeTrack({{0u, {0.f, 0.f, 3.f}, V3{0.f}, true}, {30u, {2.f, 1.f, 3.f}, {1.f, 0.f, 0.f}, false}, r2});
    const double probes[6] = {0.0, 15.0, 30.0, 59.5, 60.0, 80.0};
    ShotPose base[6]{};
    for (int i = 0; i < 6; ++i)
        base[i] = rb.sample(probes[i]);
    for (const ShotKey &bad : {ShotKey{60u, e0, g0, false},
                               {60u, e0, g0, true},
                               {30u, e0, g0, true},
                               {108001u, e0, g0, true},
                               {std::numeric_limits<unsigned>::max(), e0, g0, true},
                               {70u, {0.f, kNanF, 2.f}, g0, false},
                               {70u, e0, {1.f, 0.f, kInfF}, false},
                               {70u, {10001.f, 0.f, 2.f}, {9999.f, 0.f, 2.f}, true},
                               {70u, e0, e0, false},
                               {70u, e0, {0.1f, 3.f, 2.f}, true},
                               {70u, e0, {-1.f, 0.f, 2.f}, false},
                               {70u, e0, {-1.f, 5.f, 2.1f}, false}}) {
        reqInvalid([&] { rb.add(bad); }, "rollback invalid");
        req(rb.lastFrame() == 60u, "rollback meta");
        for (int i = 0; i < 6; ++i)
            req(poseEq(rb.sample(probes[i]), base[i]), "rollback pose");
    }
    rb.add(r3);
    checkPose(rb.sample(75.0), oracle(r2, r3, 75.0, 1u), 1e-5f, 1e-5f, "post-rollback add");
}
void testTakeClock() {
    ShotPlayer player;
    const auto track = makeTrack({{0, {0, 0, 1}, {0, 0, 0}, true},
                                  {97, {0, 0, -1}, {0, 0, 0}, true},
                                  {300, {0, 0, -2}, {0, 0, 0}, false}});
    req(!player.key({}, 'T') && !player.seek({}, 0), "empty track");
    req(player.key(track, 'T') && player.playing(), "start take");
    player.advance(track, .07);
    req(player.frame() == 0, "frame zero");
    for (unsigned i = 0; i < 48; ++i)
        player.advance(track, 1.0 / 15);
    player.advance(track, .025);
    req(player.frame() == 96.75 && player.key(track, 'L') && player.frame() == 97, "step to cut");
    player.advance(track, .1);
    req(!player.playing() && player.frame() == 97, "step stays paused");
    req(player.key(track, 'J') && player.frame() == 96, "reverse across cut");
    req(!player.seek(track, 301) && player.frame() == 96, "invalid seek");
    req(player.key(track, 'P') && player.playing(), "resume");
    player.advance(track, 0);
    player.advance(track, 1.0 / 120);
    req(player.key(track, 'J') && player.frame() == 96, "reverse fractional");
    req(player.key(track, 'K') && player.frame() == 0, "restart");
    player.advance(track, 0);
    player.advance(track, 11);
    req(!player.playing() && player.frame() == 300, "hold last");
    req(player.key(track, 'T') && !player.active(), "exit");
}
void testTakeReplacement() {
    const ShotKey start{0, {0, 0, 1}, {0, 0, 0}, true};
    const ShotKey end{60, {1, 0, 1}, {0, 0, 0}, false};
    const auto track = makeTrack({start, end});
    req(track == makeTrack({start, end}), "identical take refused");
    req(track != ShotTrack{} && track != makeTrack({start}), "missing or truncated take accepted");
    // At frame zero all these edits would look identical. They change the subsequent move.
    for (const ShotKey &edit : {ShotKey{61, end.eye, end.target, false},
                                {60, end.eye, end.target, true},
                                {60, {2, 0, 1}, end.target, false},
                                {60, end.eye, {1, 0, 0}, false}})
        req(track != makeTrack({start, edit}), "changed camera key accepted");
}
} // namespace

int main() {
    try {
        testTakeClock();
        testTakeReplacement();
        testEmptyAndFirstKey();
        testSmoothstepAndPrecision();
        testCutsAndSeeks();
        testDirectionsAndBridges();
        testBoundsCapacityAndRollback();
        std::cout << "shot-track-tests passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "shot-track-tests failed: " << e.what() << '\n';
        return 1;
    }
}
