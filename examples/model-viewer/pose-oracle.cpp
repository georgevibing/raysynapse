// Offline double-precision skinning oracle for RaySynapse .rig packs (C++23, GLM).
// Usage: pose-oracle <actor.rig> | pose-oracle --self-test | pose-oracle --help
// Compares skinned geometry given Player::locals() and Player::weights() only (no
// independent curve/fade sampling): 60 Hz single-clip pass + exact end, then 0.25 s
// crossfades (15 steps including the exact end) from each clip end to the next when >= 2 clips exist.
// Checks pos <= 0.0001 m, normal <= 0.5 deg (double LBS, normalized weights, signed
// morphs, mirrored scale), packed previous positions, live bounds and clipBounds.
// Limits: <= 60 s/clip, <= 200k planned ticks, <= 200M planned vertex evals and
// <= 200M joint, binding, morph and delta visits per implementation; rejects
// singular/non-finite inputs. Recovery: split >60 s clips, fix zero scales/degenerate
// normals, re-author high-cancellation rigs exceeding 0.1 mm / 0.5 deg.

#include <raysynapse/animation/import.hpp>
#include <raysynapse/animation/motion-bounds.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace raysynapse::animation;
constexpr double kHz = 60.0, kMaxDur = 60.0, kPosTol = 1e-4, kNormDegTol = 0.5, kDetMin = 1e-18;
constexpr float kFadeSec = 0.25f;
constexpr size_t kFadeTicks = 15, kMaxTicks = 200'000, kMaxEvals = 200'000'000;

bool failWith(std::string& err, std::string msg) { err = std::move(msg); return false; }
template <glm::length_t N, typename T> bool finiteVec(const glm::vec<N, T>& v) {
    for (glm::length_t i = 0; i < N; ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}
template <glm::length_t C, glm::length_t R, typename T> bool finiteMat(const glm::mat<C, R, T>& m) {
    for (glm::length_t i = 0; i < C; ++i)
        if (!finiteVec(m[i])) return false;
    return true;
}
bool validBounds(glm::vec3 lo, glm::vec3 hi) {
    return finiteVec(lo) && finiteVec(hi) && lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z;
}
double boundsEscape(glm::vec3 p, glm::vec3 lo, glm::vec3 hi) {
    if (!finiteVec(p) || !finiteVec(lo) || !finiteVec(hi)) return std::numeric_limits<double>::infinity();
    const glm::dvec3 over = glm::max(glm::dvec3(lo) - glm::dvec3(p), glm::dvec3(p) - glm::dvec3(hi));
    return std::max({0.0, over.x, over.y, over.z});
}
double normalErrorDeg(glm::vec3 out, glm::dvec3 ref) {
    if (!finiteVec(out)) return std::numeric_limits<double>::infinity();
    const glm::dvec3 v(out);
    const double len = glm::length(v);
    if (!std::isfinite(len) || std::abs(len - 1.0) > 1e-3) return std::numeric_limits<double>::infinity();
    const glm::dvec3 u = v / len;
    return glm::degrees(2.0 * std::atan2(glm::length(u - ref), glm::length(u + ref)));
}
size_t clipTicks(double dur) { return (dur > 0.0 ? static_cast<size_t>(std::ceil(dur * kHz)) : 0u) + 1u; }

struct Report {
    int firstClip = -1;
    std::string firstClipName;
    size_t firstTick = 0, firstVertex = 0, clips = 0, ticks = 0, vertices = 0, failures = 0;
    const char* firstChannel = "";
    double firstValue = 0.0, worstPos = 0.0, worstDeg = 0.0, worstLive = 0.0, worstClip = 0.0;

    void fail(int clip, std::string_view name, size_t tick, size_t v, const char* ch, double val) {
        if (++failures == 1) {
            firstClip = clip;
            firstClipName = std::string(name);
            firstTick = tick;
            firstVertex = v;
            firstChannel = ch;
            firstValue = val;
        }
    }
    void check(double& worst, double val, double tol, int clip, std::string_view name, size_t tick, size_t v,
               const char* ch) {
        worst = std::max(worst, val);
        if (!(val <= tol)) fail(clip, name, tick, v, ch, val);
    }
    void print(std::string_view label) const {
        if (failures)
            std::fprintf(stdout, "FAIL %.*s: first clip=%d(%s) tick=%zu vertex=%zu channel=%s value=%.6g\n",
                         static_cast<int>(label.size()), label.data(), firstClip, firstClipName.c_str(),
                         firstTick, firstVertex, firstChannel, firstValue);
        std::fprintf(stdout,
                     "%s %.*s: clips=%zu ticks=%zu vertices=%zu worst_pos_m=%.6g worst_norm_deg=%.6g "
                     "worst_live_bounds_m=%.6g worst_clip_bounds_m=%.6g failures=%zu\n",
                     failures ? "SUMMARY" : "PASS", static_cast<int>(label.size()), label.data(), clips, ticks,
                     vertices, worstPos, worstDeg, worstLive, worstClip, failures);
    }
};

bool planWorkload(const Rig& rig, std::string& err) {
    size_t planned = rig.clips.empty() ? 1u : 0u;
    auto addTicks = [&](size_t n) {
        if (n > kMaxTicks - planned) return failWith(err, "Total sample ticks exceed workload limit");
        planned += n;
        return true;
    };
    for (const auto& clip : rig.clips) {
        const double dur = static_cast<double>(clip.duration);
        if (dur > kMaxDur) return failWith(err, "Clip duration >60 s: " + clip.name);
        if (!addTicks(clipTicks(dur))) return false;
    }
    if (rig.clips.size() >= 2 && !addTicks(rig.clips.size() * kFadeTicks)) return false;
    if (rig.vertices.size() > kMaxEvals / planned)
        return failWith(err, "Total vertex evaluations exceed workload limit");
    // A small mesh can still have many animated targets or joint bindings.
    uint64_t visits = uint64_t(rig.bones.size()) + rig.bindings.size() + rig.morphs.size();
    for (const auto& morph : rig.morphs) visits += morph.deltas.size();
    if (visits > kMaxEvals / planned)
        return failWith(err, "Palette or morph workload exceeds limit");
    return true;
}

struct Checker {
    const Rig& rig;
    ClipBounds cb;
    Player player;
    std::vector<Vertex> output;
    std::vector<glm::vec3> prevPos;
    std::vector<glm::dmat4> world, palette;
    std::vector<glm::dvec3> mPos, mNorm;

    bool buildPalette(std::string& err) {
        const auto locals = player.locals();
        if (locals.size() != rig.bones.size()) return failWith(err, "Player pose size mismatch");
        for (size_t b = 0; b < rig.bones.size(); ++b) {
            const glm::dvec3 tr(locals[b].translation), sc(locals[b].scale);
            const glm::dquat q(locals[b].rotation.w, locals[b].rotation.x, locals[b].rotation.y, locals[b].rotation.z);
            const double q2 = glm::dot(q, q);
            if (!finiteVec(tr) || !finiteVec(sc) || !std::isfinite(q2) || q2 <= 1e-12)
                return failWith(err, "Invalid local transform");
            const glm::dmat4 loc =
                glm::translate(glm::dmat4(1.0), tr) * glm::mat4_cast(glm::normalize(q)) * glm::scale(glm::dmat4(1.0), sc);
            const int p = rig.bones[b].parent;
            world[b] = p < 0 ? loc : world[static_cast<size_t>(p)] * loc;
            if (!finiteMat(world[b])) return failWith(err, "Non-finite joint world matrix");
        }
        for (size_t bi = 0; bi < rig.bindings.size(); ++bi) {
            palette[bi] = world[rig.bindings[bi].bone] * glm::dmat4(rig.bindings[bi].inverseBind);
            if (!finiteMat(palette[bi])) return failWith(err, "Non-finite palette matrix");
        }
        return true;
    }

    bool applyMorphs(std::string& err) {
        const auto weights = player.weights();
        if (weights.size() != rig.morphs.size()) return failWith(err, "Player morph weight count mismatch");
        for (size_t v = 0; v < rig.vertices.size(); ++v) {
            mPos[v] = glm::dvec3(rig.vertices[v].position);
            mNorm[v] = glm::dvec3(rig.vertices[v].normal);
        }
        for (size_t m = 0; m < weights.size(); ++m) {
            const double w = static_cast<double>(weights[m]);
            if (!std::isfinite(w)) return failWith(err, "Non-finite morph weight");
            if (w == 0.0) continue;
            for (const auto& d : rig.morphs[m].deltas) {
                mPos[d.vertex] += glm::dvec3(d.position) * w;
                mNorm[d.vertex] += glm::dvec3(d.normal) * w;
            }
        }
        return true;
    }

    bool evalPose(int clipIdx, std::string_view name, size_t tick, Report& rep, std::string& err) {
        if (!player.skin(output, true)) return failWith(err, "Player::skin failed");
        const glm::vec3 lo = player.minimum(), hi = player.maximum();
        if (!validBounds(lo, hi)) return failWith(err, "Invalid Player live bounds");
        if (!buildPalette(err) || !applyMorphs(err)) return false;

        for (size_t v = 0; v < rig.vertices.size(); ++v) {
            const auto& inf = rig.influences[v];
            glm::dmat4 M(0.0);
            double wSum = 0.0;
            for (size_t j = 0; j < inf.weights.size(); ++j) {
                const double w = static_cast<double>(inf.weights[j]);
                if (w == 0.0) continue;
                M += palette[inf.bindings[j]] * w;
                wSum += w;
            }
            if (!finiteMat(M)) return failWith(err, "Non-finite skinning matrix");
            // Accepted packed inputs need not sum to 1; match the host's normalized blend.
            M /= wSum;
            const glm::dvec3 refPos(M * glm::dvec4(mPos[v], 1.0));
            const glm::dmat3 A(M);
            const double det = glm::determinant(A);
            if (!finiteVec(refPos) || !std::isfinite(det) || std::abs(det) <= kDetMin)
                return failWith(err, "Singular or non-finite linear skinning transform");
            if (!finiteVec(mNorm[v]) || glm::length(mNorm[v]) <= 1e-12)
                return failWith(err, "Degenerate morphed normal");
            const glm::dvec3 rawN = glm::transpose(glm::inverse(A)) * mNorm[v];
            const double rawLen = glm::length(rawN);
            if (!finiteVec(rawN) || !std::isfinite(rawLen) || rawLen <= 1e-12)
                return failWith(err, "Degenerate transformed normal");

            const auto& out = output[v];
            const double posErr = finiteVec(out.position) ? glm::length(glm::dvec3(out.position) - refPos)
                                                          : std::numeric_limits<double>::infinity();
            rep.check(rep.worstPos, posErr, kPosTol, clipIdx, name, tick, v, "position");
            rep.check(rep.worstDeg, normalErrorDeg(out.normal, rawN / rawLen), kNormDegTol, clipIdx, name, tick, v, "normal");
            {
                const glm::vec3 prev(out.color);
                if (!finiteVec(prev) || prev != prevPos[v])
                    rep.fail(clipIdx, name, tick, v, "prev_position",
                             finiteVec(prev) ? glm::length(glm::dvec3(prev) - glm::dvec3(prevPos[v]))
                                             : std::numeric_limits<double>::infinity());
            }
            rep.check(rep.worstLive, boundsEscape(out.position, lo, hi), 0.0, clipIdx, name, tick, v, "live_bounds");
            rep.check(rep.worstClip, boundsEscape(out.position, cb.minimum, cb.maximum), 0.0, clipIdx, name, tick, v,
                      "clip_bounds");
            prevPos[v] = out.position;
        }
        ++rep.ticks;
        return true;
    }
};

bool verifyRig(const Rig& rig, Report& rep, std::string& err) {
    if (!rig.validate(err) || !planWorkload(rig, err)) return false;
    for (const auto& bind : rig.bindings) {
        const double det = glm::determinant(glm::dmat4(bind.inverseBind));
        if (!std::isfinite(det) || std::abs(det) <= 1e-20) return failWith(err, "Singular inverse bind");
    }
    const auto cb = clipBounds(rig);
    if (!cb || !validBounds(cb->minimum, cb->maximum)) return failWith(err, "Invalid clipBounds");
    const size_t nV = rig.vertices.size();
    Checker chk{rig, *cb, {}, std::vector<Vertex>(nV), std::vector<glm::vec3>(nV),
                std::vector<glm::dmat4>(rig.bones.size()), std::vector<glm::dmat4>(rig.bindings.size()),
                std::vector<glm::dvec3>(nV), std::vector<glm::dvec3>(nV)};
    if (!chk.player.bind(rig)) return failWith(err, "Player::bind failed");
    rep = {};
    rep.clips = rig.clips.size();
    rep.vertices = nV;
    auto seed = [&] {
        chk.output = rig.vertices;
        for (size_t i = 0; i < nV; ++i) chk.prevPos[i] = rig.vertices[i].position;
    };
    if (rig.clips.empty()) {
        seed();
        return chk.evalPose(-1, "rest", 0, rep, err);
    }
    for (size_t c = 0; c < rig.clips.size(); ++c) {
        if (!chk.player.play(static_cast<int>(c), false)) return failWith(err, "Player::play failed");
        seed();
        const double dur = static_cast<double>(rig.clips[c].duration);
        const size_t steps = clipTicks(dur) - 1u;
        for (size_t k = 0; k <= steps; ++k) {
            if (!chk.player.seek(k == steps ? dur : static_cast<double>(k) / kHz))
                return failWith(err, "Player::seek failed");
            if (!chk.evalPose(static_cast<int>(c), rig.clips[c].name, k, rep, err)) return false;
        }
        // Keep the final skinned frame as the first previous position of the fade.
        if (rig.clips.size() == 1) continue;
        const size_t next = (c + 1u) % rig.clips.size();
        if (!chk.player.play(static_cast<int>(next), false, kFadeSec))
            return failWith(err, "Player::play crossfade failed");
        const std::string label = rig.clips[c].name + "->" + rig.clips[next].name;
        double elapsed = 0;
        for (size_t k = 1; k <= kFadeTicks; ++k) {
            const double target = k == kFadeTicks ? kFadeSec : double(k) / kHz;
            if (!chk.player.advance(target - elapsed)) return failWith(err, "Player::advance failed");
            elapsed = target;
            if (!chk.evalPose(static_cast<int>(c), label, k, rep, err)) return false;
        }
    }
    return true;
}

Rig makeTestRig() {
    auto vtx = [](glm::vec3 p, glm::vec3 n) {
        const glm::vec3 u = glm::normalize(n);
        const glm::vec3 t = glm::normalize(glm::cross(u, std::abs(u.x) < 0.8f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
        return Vertex{p, u, {0.0f, 0.0f}, {t, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}};
    };
    auto rot = [](float a, glm::vec3 ax) {
        const glm::quat q = glm::angleAxis(a, ax);
        return glm::vec4(q.x, q.y, q.z, q.w);
    };
    auto trk = [](Channel ch, uint32_t t, float dur, glm::vec4 a, glm::vec4 b) {
        return Track{ch, t, Interpolation::linear, {0.0f, dur}, {a, b}};
    };
    Rig rig;
    rig.bones = {{"root", -1, {}}, {"alias", 0, {}}, {"mirror", 1, {.scale = {-1.0f, 2.0f, 0.5f}}},
                 {"cancel", 0, {.translation = {100.0f, -80.0f, 60.0f}}}};
    rig.bindings = {{1u, glm::translate(glm::mat4(1.0f), {-0.25f, 0.1f, 0.0f})},
                    {1u, glm::translate(glm::mat4(1.0f), {0.3f, -0.2f, 0.15f}) *
                             glm::mat4_cast(glm::angleAxis(0.5f, glm::vec3(0, 0, 1)))},
                    {2u, glm::mat4(1.0f)},
                    {3u, glm::translate(glm::mat4(1.0f), {-100.0f, 80.0f, -60.0f})},
                    {0u, glm::mat4(1.0f)}};
    rig.vertices = {vtx({0.2f, 0.3f, -0.1f}, {1, 2, 1}), vtx({-0.15f, 0.4f, 0.25f}, {1, -2, 3}),
                    vtx({100.1f, -79.9f, 60.05f}, {0, 1, 1})};
    rig.influences = {{std::array<uint32_t, 8>{0u, 1u, 4u}, std::array<float, 8>{0.35f, 0.45f, 0.2f}},
                      {std::array<uint32_t, 8>{2u}, std::array<float, 8>{1.0f}},
                      {std::array<uint32_t, 8>{3u}, std::array<float, 8>{1.0f}}};
    rig.morphs = {{"signed", 0.0f, {{0u, {0.05f, -0.02f, 0.03f}, {0.1f, 0.0f, -0.1f}, {0, 0, 0}},
                                    {1u, {-0.03f, 0.04f, 0.01f}, {0.0f, 0.1f, 0.05f}, {0, 0, 0}}}}};
    rig.clips = {
        {"ref", 0.5f,
         {trk(Channel::rotation, 1u, 0.5f, {0, 0, 0, 1}, rot(1.1f, {0, 1, 0})),
          trk(Channel::scale, 1u, 0.5f, {1, 1, 1, 0}, {1.5f, 0.7f, 1.2f, 0}),
          trk(Channel::translation, 1u, 0.5f, {0, 0, 0, 0}, {0.2f, -0.1f, 0.3f, 0}),
          trk(Channel::rotation, 2u, 0.5f, {0, 0, 0, 1}, rot(0.8f, {1, 0, 0})),
          trk(Channel::scale, 2u, 0.5f, {-1.0f, 2.0f, 0.5f, 0}, {-1.5f, 0.75f, 1.25f, 0}),
          trk(Channel::translation, 3u, 0.5f, {100.0f, -80.0f, 60.0f, 0}, {100.4f, -79.7f, 60.2f, 0}),
          trk(Channel::weight, 0u, 0.5f, {-0.5f, 0, 0, 0}, {0.75f, 0, 0, 0})}},
        {"alt", 0.3f,
         {trk(Channel::rotation, 1u, 0.3f, rot(-0.6f, {0, 0, 1}), rot(0.5f, {1, 0, 0})),
          trk(Channel::scale, 1u, 0.3f, {0.8f, 1.3f, 0.9f, 0}, {1.2f, 0.9f, 1.1f, 0}),
          trk(Channel::translation, 1u, 0.3f, {-0.15f, 0.2f, -0.1f, 0}, {0.1f, 0.05f, -0.2f, 0}),
          trk(Channel::rotation, 2u, 0.3f, rot(-0.5f, {0, 1, 0}), rot(0.8f, {1, 0, 0})),
          trk(Channel::scale, 2u, 0.3f, {-0.8f, 1.4f, 0.7f, 0}, {-1.2f, 1.1f, 0.9f, 0}),
          trk(Channel::weight, 0u, 0.3f, {0.4f, 0, 0, 0}, {-0.6f, 0, 0, 0})}}};
    return rig;
}

int runSelfTests() {
    const Rig rig = makeTestRig();
    Report rep;
    std::string err;
    auto require = [&](bool ok, const char* name) {
        if (!ok) std::fprintf(stderr, "SELF-TEST FAIL (%s): %s\n", name, err.c_str());
        return ok;
    };
    auto rejectCase = [&](const Rig& r, std::string_view needle, const char* name) {
        return require(!verifyRig(r, rep, err) && (needle.empty() || err.find(needle) != std::string::npos), name);
    };
    // 0.3f is slightly longer than 18/60, so sample at 18/60 and at the exact end.
    if (!require(verifyRig(rig, rep, err) && rep.failures == 0 && rep.ticks == 31 + 20 + 30, "good+crossfade")) {
        rep.print("self-test-good");
        return 1;
    }
    rep.print("self-test-good");

    Rig rounded = rig;
    rounded.influences[0].weights[0] = 0.3496f;
    rounded.influences[2].weights[0] = 0.9995f;
    if (!require(verifyRig(rounded, rep, err) && rep.failures == 0, "rounded weights")) return 1;

    Rig cancel = rig;
    cancel.clips.resize(1);
    cancel.bones[3].rest = {{0.0f, 0.3f, 0.0f}, glm::angleAxis(0.3f, glm::vec3(0, 0, 1)), {1, 1, 1}};
    cancel.bindings[3].inverseBind = glm::translate(glm::mat4(1.0f), {-1e6f, 0.0f, 0.0f});
    cancel.vertices[2].position = {1e6f, 0.0f, 0.0f};
    cancel.clips[0].tracks.erase(cancel.clips[0].tracks.begin() + 5);
    if (!require(verifyRig(cancel, rep, err) && rep.failures > 0 && std::string_view(rep.firstChannel) == "position",
                 "cancellation"))
        return 1;

    Rig rest = rig;
    rest.clips.clear();
    if (!require(verifyRig(rest, rep, err) && !rep.failures && rep.ticks == 1, "rest seed")) return 1;
    Rig singular = rig;
    singular.bones[2].rest.scale = {0.0f, 1.0f, 1.0f};
    singular.clips[0].tracks[4].values[0] = {0.0f, 1.0f, 1.0f, 0.0f};
    Rig tooLong = rig;
    tooLong.clips[0].duration = 61.0f;
    Rig manyTicks = rig;
    manyTicks.clips.assign(56, {"c", 59.5f, {}});
    Rig manyTargets = rig;
    manyTargets.clips.assign(50, {"c", 60.0f, {}});
    manyTargets.morphs.assign(500, rig.morphs.front());
    Rig manyEvals = rig;
    manyEvals.clips.assign(50, {"c", 60.0f, {}});
    manyEvals.vertices.assign(1200, rig.vertices[0]);
    manyEvals.influences.assign(1200, rig.influences[0]);
    if (!rejectCase(singular, {}, "singular") || !rejectCase(tooLong, ">60 s", ">60s") ||
        !rejectCase(manyTargets, "morph workload", "max morph workload") ||
        !rejectCase(manyTicks, "sample ticks", "max ticks") ||
        !rejectCase(manyEvals, "vertex evaluations", "max evals"))
        return 1;

    std::fprintf(stdout, "PASS self-test: aliases, mirrors, signed morphs, crossfade, rounded weights, "
                         "cancellation, singular & limits\n");
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2 || argv[1] == nullptr || argv[1][0] == '\0') {
            std::fprintf(stderr, "Usage: pose-oracle <file.rig> | --self-test\n");
            return 2;
        }
        const std::string_view arg(argv[1]);
        if (arg == "--help" || arg == "-h") {
            std::fprintf(stdout, "Usage: pose-oracle <file.rig> | --self-test\n");
            return 0;
        }
        if (arg == "--self-test") return runSelfTests();
        raysynapse::render::Scene scene;
        const auto actor = appendActor(scene, std::filesystem::path(argv[1]));
        Report rep;
        std::string err;
        if (!verifyRig(actor.rig, rep, err)) {
            std::fprintf(stderr, "REJECT %s: %s\n", argv[1], err.c_str());
            return 1;
        }
        rep.print(argv[1]);
        return rep.failures == 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ERROR: %s\n", e.what());
        return 1;
    }
}
