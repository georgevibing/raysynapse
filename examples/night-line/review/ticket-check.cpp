// Independent animation verification: compare a single-clip .rig against Blender vertex samples.
// Standalone C++23 (MSVC /W4 /WX, Emscripten -Wall -Wextra -Wpedantic -Werror), link RaySynapse::animation + RaySynapse::assets.
// Usage: ticket-check actor.rig eval.txt [surface-draw]
// Format: line 1 "N K" (1<=N<=5000 tracked vertices, 1<=K<=121 ticks at 60 Hz); next N*K frame-major
//   lines "x y z nx ny nz" (Y-up, metres, unit normals). First N rows are bind pose at t=0.
// Limits: 1 clip, <=100000 rig vertices, bind match <=2e-6 m (seam duplicates resolved by t=0 normal),
//   position <=1e-4 m, normal <=0.5 deg, live/envelope bounds <=1e-4 m, exact packed previous position.
// Recovery: position and normal are reported separately (Blender recomputes geometric normals). Check
//   Y-up/metres export on bind mismatch; ensure tracked vertices overlap multi-weight skinning and
//   nonzero animated morph weights if coverage fails.

#include "raysynapse/animation/import.hpp"
#include "raysynapse/animation/surface.hpp"
#include "raysynapse/render/decal-binding.hpp"
#include <charconv>
#include <filesystem>
#include <span>
#include <string_view>
#include "raysynapse/animation/motion-bounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using raysynapse::animation::Channel;
using raysynapse::animation::Player;
using raysynapse::animation::appendActor;
using raysynapse::render::Scene;

constexpr size_t kMaxTracked = 5'000, kMaxRigVertices = 100'000, kMaxTicks = 121;
constexpr double kBindTol = 2e-6, kPosTol = 1e-4, kNormTolDeg = 0.5, kTimeTol = 1e-5;

struct Sample {
    glm::dvec3 pos, normal;
};
struct Hit {
    double value = -1.0;
    size_t tick = 0, row = 0, rig = 0;
};

[[noreturn]] void fail(const std::string& msg) { throw std::runtime_error(msg); }
bool finite3(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

double angleDeg(glm::vec3 a, glm::dvec3 b) {
    const glm::dvec3 da(a);
    const double la = glm::length(da), lb = glm::length(b);
    if (!(la > 1e-6 && lb > 1e-6))
        return 180.0;
    const glm::dvec3 ua = da / la, ub = b / lb;
    return std::atan2(glm::length(glm::cross(ua, ub)), glm::dot(ua, ub)) * (180.0 / std::numbers::pi);
}

double outsideBox(glm::dvec3 p, glm::vec3 lo, glm::vec3 hi) {
    return glm::length(glm::max(glm::max(glm::dvec3(lo) - p, p - glm::dvec3(hi)), glm::dvec3(0.0)));
}

void parseEval(const char* path, size_t& n, size_t& k, std::vector<Sample>& out) {
    std::ifstream in(path);
    if (!in || std::filesystem::file_size(path) > (128u << 20))
        fail("Cannot open eval file");
    std::string line, extra;
    if (!std::getline(in, line))
        fail("Empty eval file");
    int64_t rn = 0, rk = 0;
    if (std::istringstream hs(line); !(hs >> rn >> rk) || (hs >> extra) || rn < 1 || rk < 1 ||
                                     static_cast<uint64_t>(rn) > kMaxTracked || static_cast<uint64_t>(rk) > kMaxTicks)
        fail("Invalid header: expected 'N K' with 1<=N<=5000 and 1<=K<=121");
    n = static_cast<size_t>(rn);
    k = static_cast<size_t>(rk);
    out.resize(n * k);
    for (size_t idx = 0; idx < out.size(); ++idx) {
        if (!std::getline(in, line))
            fail("Missing row at line " + std::to_string(idx + 2));
        double v[6]{};
        if (std::istringstream ls(line); !(ls >> v[0] >> v[1] >> v[2] >> v[3] >> v[4] >> v[5]) || (ls >> extra))
            fail("Invalid row at line " + std::to_string(idx + 2));
        for (double d : v)
            if (!std::isfinite(d) || !std::isfinite(static_cast<float>(d)))
                fail("Non-finite value at line " + std::to_string(idx + 2));
        const glm::dvec3 pos(v[0], v[1], v[2]), nrm(v[3], v[4], v[5]);
        if (std::abs(glm::length(nrm) - 1.0) > 1e-2)
            fail("Non-unit normal at line " + std::to_string(idx + 2));
        out[idx] = {pos, nrm};
    }
    if (std::getline(in, line))
        fail("Unexpected trailing row after N*K samples");
}

std::vector<uint32_t> matchBind(const std::vector<raysynapse::render::Vertex>& verts,
                                const std::vector<Sample>& samples, size_t n) {
    std::vector<uint32_t> order(verts.size()), map(n);
    std::iota(order.begin(), order.end(), uint32_t{0});
    std::sort(order.begin(), order.end(),
              [&](uint32_t a, uint32_t b) { return verts[a].position.x < verts[b].position.x; });
    std::vector<uint8_t> used(verts.size(), 0);
    for (size_t i = 0; i < n; ++i) {
        const glm::dvec3 bp = samples[i].pos, bn = glm::normalize(samples[i].normal);
        const double minX = bp.x - kBindTol, maxX = bp.x + kBindTol;
        auto it = std::lower_bound(order.begin(), order.end(), minX,
                                   [&](uint32_t idx, double x) { return static_cast<double>(verts[idx].position.x) < x; });
        uint32_t best = UINT32_MAX;
        glm::vec3 firstPos{};
        double bestDot = -2.0;
        for (; it != order.end() && static_cast<double>(verts[*it].position.x) <= maxX; ++it) {
            const uint32_t idx = *it;
            if (glm::length(glm::dvec3(verts[idx].position) - bp) > kBindTol)
                continue;
            if (best == UINT32_MAX)
                firstPos = verts[idx].position;
            else if (verts[idx].position != firstPos)
                fail("Ambiguous bind position at tracked row " + std::to_string(i));
            const double d = glm::dot(glm::normalize(glm::dvec3(verts[idx].normal)), bn);
            if (d > bestDot) {
                bestDot = d;
                best = idx;
            }
        }
        if (best == UINT32_MAX)
            fail("Unmatched bind vertex at tracked row " + std::to_string(i));
        if (used[best])
            fail("Duplicate tracked bind vertex at row " + std::to_string(i));
        used[best] = 1;
        map[i] = best;
    }
    return map;
}

// ticket.py records only the interior of the printed face. Locate each ink corner
// there independently of the decal clipper's stored triangle and weights.
struct InkPoint {
    std::array<size_t, 3> rows;
    glm::dvec3 weights;
};

std::vector<InkPoint> matchInk(const raysynapse::render::fx::Geometry& ink, std::span<const uint32_t> indices,
                               std::span<const Sample> rest, std::span<const uint32_t> map, size_t count,
                               double lift) {
    std::vector<size_t> rows(count, rest.size());
    for (size_t i = 0; i < map.size(); ++i)
        rows[map[i]] = i;
    const auto det = [](glm::dvec3 a, glm::dvec3 b) { return a.x * b.z - a.z * b.x; };
    std::vector<InkPoint> result;
    for (const auto& corner : ink.vertices) {
        const auto p = glm::dvec3(corner.position) - lift * glm::dvec3(corner.normal);
        const auto before = result.size();
        for (size_t j = 0; j + 2 < indices.size(); j += 3) {
            const auto a = rows[indices[j]], b = rows[indices[j + 1]], c = rows[indices[j + 2]];
            if (a == rest.size() || b == rest.size() || c == rest.size())
                continue;
            const auto ab = rest[b].pos - rest[a].pos, ac = rest[c].pos - rest[a].pos, ap = p - rest[a].pos;
            const double area = det(ab, ac);
            if (std::abs(area) < 1e-14)
                continue;
            const double u = det(ap, ac) / area, v = det(ab, ap) / area;
            if (std::min({1 - u - v, u, v}) < -1e-5 || glm::length(ap - u * ab - v * ac) > kBindTol)
                continue;
            result.push_back({{a, b, c}, {1 - u - v, u, v}});
            break;
        }
        if (result.size() == before)
            fail("Ink outside Blender's tracked interior at corner " + std::to_string(before));
    }
    if (result.empty()) fail("Missing cancellation stripe");
    return result;
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 3 && argc != 4) {
        std::cerr << "Usage: ticket-check actor.rig eval.txt [surface-draw]\n";
        return 1;
    }
    size_t n = 0, k = 0;
    std::vector<Sample> samples;
    parseEval(argv[2], n, k, samples);

    Scene scene;
    const auto actor = appendActor(scene, argv[1]);
    const auto& rig = actor.rig;
    if (rig.clips.size() != 1)
        fail("Expected single-clip .rig (found " + std::to_string(rig.clips.size()) + ")");
    if (rig.vertices.empty() || rig.vertices.size() > kMaxRigVertices)
        fail("Rig vertex count outside supported limit (1..100000)");

    raysynapse::animation::SurfaceFrames frames;
    std::span<const uint32_t> paper;
    if (argc == 4) {
        uint32_t part = 0;
        const std::string_view token(argv[3]);
        const auto end = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, part);
        if (parsed.ec != std::errc{} || parsed.ptr != end || part >= actor.drawCount)
            fail("Invalid surface draw");
        const auto& draw = scene.draws[actor.firstDraw + part];
        const auto indices = std::span(scene.indices).subspan(draw.firstIndex, draw.indexCount);
        if (!frames.bind(rig.vertices, indices, actor.firstVertex))
            fail("Invalid geometry or shared mirror seam");
        if (part == 22) paper = indices;
    }
    const auto bounds = raysynapse::animation::clipBounds(rig);
    if (!bounds) fail("Missing clip envelope");
    if (k != 121 || n != 3325 || std::abs(rig.clips[0].duration - 2.) > kTimeTol)
        fail("Expected the complete two-second ticket sample set");
    const auto map = matchBind(rig.vertices, samples, n);
    raysynapse::render::fx::DecalBinding stamp;
    std::vector<InkPoint> ink;
    constexpr float lift = .00009f;
    double worstInk = 0, worstLift = 0;
    if (!paper.empty()) {
        // Same actor-local stripe as ticket-stamp.stage, on the standalone rig at vertex base zero.
        if (actor.firstVertex != 0) fail("Expected ticket at vertex base zero");
        raysynapse::render::fx::DecalSpec spec;
        spec.box = raysynapse::render::fx::DecalBox::fromNormal(
            {.057f, .01242f, .004f}, {0, 1, 0}, {.029f, .00185f, .0003f}, {0, 0, -1}, .59f);
        spec.surfaceOffset = lift;
        stamp.bind(rig.vertices, paper, spec);
        ink = matchInk(stamp.geometry(), paper, std::span(samples).first(n), map, rig.vertices.size(), lift);
    }
    std::vector<uint8_t> morphed(rig.vertices.size(), 0), animMorph(rig.morphs.size(), 0);
    for (const auto& m : rig.morphs)
        for (const auto& d : m.deltas)
            if (d.position != glm::vec3(0) || d.normal != glm::vec3(0) || d.tangent != glm::vec3(0))
                morphed[d.vertex] = 1;
    for (const auto& tr : rig.clips[0].tracks)
        if (tr.channel == Channel::weight)
            animMorph[tr.target] = 1;

    size_t multiWeight = 0, matchedMorphed = 0, overlap = 0;
    for (uint32_t r : map) {
        const size_t active = static_cast<size_t>(std::count_if(
            rig.influences[r].weights.begin(), rig.influences[r].weights.end(), [](float w) { return w > 0.0f; }));
        const bool mw = active >= 2, mp = morphed[r] != 0;
        multiWeight += mw ? 1 : 0;
        matchedMorphed += mp ? 1 : 0;
        overlap += (mw && mp) ? 1 : 0;
    }

    Player player;
    if (!player.bind(rig) || !player.play(0, false))
        fail("Failed to bind or play clip 0");

    std::vector<glm::vec3> prevPos(rig.vertices.size());
    glm::vec3 envMin(std::numeric_limits<float>::max()), envMax(-std::numeric_limits<float>::max());
    Hit worstPos, firstPos, worstNorm, firstNorm, worstBounds, firstBounds, firstPrev, firstTime;
    size_t posFails = 0, normFails = 0, liveBoundsFails = 0, envBoundsFails = 0, prevFails = 0, timeFails = 0;
    double worstTime = 0.0, maxMorphWeight = 0.0;

    for (size_t tick = 0; tick < k; ++tick) {
        const double t = static_cast<double>(tick) / 60.0;
        if (!player.seek(t))
            fail("Seek failed at tick " + std::to_string(tick));
        if (const double dt = std::abs(player.time() - t); dt > worstTime)
            worstTime = dt;
        if (const double dt = std::abs(player.time() - t); dt > kTimeTol && ++timeFails == 1)
            firstTime = {dt, tick, 0, 0};
        for (size_t m = 0; m < player.weights().size(); ++m)
            if (animMorph[m])
                maxMorphWeight = std::max(maxMorphWeight, static_cast<double>(std::abs(player.weights()[m])));

        for (size_t v = 0; v < rig.vertices.size(); ++v)
            prevPos[v] = scene.vertices[actor.firstVertex + v].position;
        if (!actor.skin(scene, player, true) || scene.deform.revision != tick + 1)
            fail("Skin failed at tick " + std::to_string(tick));

        if (argc == 4 && !frames.update(std::span(scene.vertices).subspan(actor.firstVertex, rig.vertices.size())))
            fail("Frame reconstruction failed");
        if (!ink.empty()) {
            stamp.update(scene.vertices);
            if (stamp.geometry().vertices.size() != ink.size()) fail("Ink topology changed");
            for (size_t i = 0; i < ink.size(); ++i) {
                const auto& [rows, w] = ink[i];
                const auto& a = samples[tick * n + rows[0]];
                const auto& b = samples[tick * n + rows[1]];
                const auto& c = samples[tick * n + rows[2]];
                const auto ref = w.x * a.pos + w.y * b.pos + w.z * c.pos;
                const auto normal = glm::normalize(w.x * a.normal + w.y * b.normal + w.z * c.normal);
                const auto& v = stamp.geometry().vertices[i];
                const auto delta = glm::dvec3(v.position) - ref;
                const double slip = glm::length(delta - double(lift) * glm::dvec3(v.normal));
                const double liftError = std::abs(glm::dot(delta, normal) - lift);
                if (!std::isfinite(slip) || !std::isfinite(liftError) || slip > kPosTol || liftError > kPosTol)
                    fail("Ink outside tolerance at tick " + std::to_string(tick) + " corner " + std::to_string(i));
                worstInk = std::max(worstInk, slip);
                worstLift = std::max(worstLift, liftError);
            }
        }
        glm::vec3 frameMin(std::numeric_limits<float>::max()), frameMax(-std::numeric_limits<float>::max());
        for (size_t v = 0; v < rig.vertices.size(); ++v) {
            const auto& vtx = scene.vertices[actor.firstVertex + v];
            if (!finite3(vtx.position) || !finite3(vtx.normal))
                fail("Non-finite skinned output at tick " + std::to_string(tick));
            if (glm::vec3(vtx.color) != prevPos[v] && ++prevFails == 1)
                firstPrev = {0.0, tick, 0, v};
            if (outsideBox(vtx.position, bounds->minimum, bounds->maximum) > 0) ++envBoundsFails;
            frameMin = glm::min(frameMin, vtx.position);
            frameMax = glm::max(frameMax, vtx.position);
        }
        bool boundsOk = player.minimum() == frameMin && player.maximum() == frameMax;
        for (uint32_t d = 0; d < actor.drawCount && boundsOk; ++d) {
            const auto& draw = scene.draws[actor.firstDraw + d];
            boundsOk = draw.minimum == player.minimum() && draw.maximum == player.maximum();
        }
        if (!boundsOk && ++liveBoundsFails == 1)
            firstBounds = {std::numeric_limits<double>::infinity(), tick, 0, 0};
        envMin = glm::min(envMin, player.minimum());
        envMax = glm::max(envMax, player.maximum());

        for (size_t i = 0; i < n; ++i) {
            const auto& ref = samples[tick * n + i];
            const uint32_t r = map[i];
            const auto& got = scene.vertices[actor.firstVertex + r];
            const double pe = glm::length(glm::dvec3(got.position) - ref.pos);
            if (pe > worstPos.value)
                worstPos = {pe, tick, i, r};
            if (pe > kPosTol && ++posFails == 1)
                firstPos = {pe, tick, i, r};
            const double ne = angleDeg(got.normal, ref.normal);
            if (ne > worstNorm.value)
                worstNorm = {ne, tick, i, r};
            if (ne > kNormTolDeg && ++normFails == 1)
                firstNorm = {ne, tick, i, r};
            const double bm = outsideBox(ref.pos, player.minimum(), player.maximum());
            if (bm > worstBounds.value)
                worstBounds = {bm, tick, i, r};
            if (bm > kPosTol && ++liveBoundsFails == 1)
                firstBounds = {bm, tick, i, r};
        }
    }
    if (!finite3(envMin) || !finite3(envMax) || !glm::all(glm::lessThanEqual(envMin, envMax)))
        ++envBoundsFails;
    for (const auto& s : samples)
        if (outsideBox(s.pos, envMin, envMax) > kPosTol)
            ++envBoundsFails;

    const bool posPass = posFails == 0, normPass = normFails == 0;
    const bool boundsPass = liveBoundsFails == 0 && envBoundsFails == 0;
    const bool motionPass = prevFails == 0, timePass = timeFails == 0;
    const bool covPass = overlap > 0 && maxMorphWeight > 0.0;
    const auto tag = [](bool ok) { return ok ? "PASS" : "FAIL"; };

    std::cout << std::fixed << std::setprecision(9) << "counts: matched=" << n << " rig=" << rig.vertices.size()
              << " ticks=" << k << " multi_weight=" << multiWeight << " morphed=" << matchedMorphed
              << " overlap=" << overlap << " max_anim_morph=" << maxMorphWeight << '\n'
              << "position: " << tag(posPass) << " worst=" << worstPos.value << "m (tick=" << worstPos.tick
              << " row=" << worstPos.row << " rig=" << worstPos.rig << ") fails=" << posFails;
    if (!posPass)
        std::cout << " first=(tick=" << firstPos.tick << " row=" << firstPos.row << " rig=" << firstPos.rig
                  << " err=" << firstPos.value << "m)";
    std::cout << "\nnormal: " << tag(normPass) << " worst=" << worstNorm.value << "deg (tick=" << worstNorm.tick
              << " row=" << worstNorm.row << " rig=" << worstNorm.rig << ") fails=" << normFails;
    if (!normPass)
        std::cout << " first=(tick=" << firstNorm.tick << " row=" << firstNorm.row << " rig=" << firstNorm.rig
                  << " err=" << firstNorm.value << "deg)";
    std::cout << "\nbounds: " << tag(boundsPass) << " live_fails=" << liveBoundsFails
              << " env_fails=" << envBoundsFails << " worst_miss=" << worstBounds.value << "m env=[" << envMin.x
              << ',' << envMin.y << ',' << envMin.z << "]..[" << envMax.x << ',' << envMax.y << ',' << envMax.z << ']';
    if (liveBoundsFails)
        std::cout << " first=(tick=" << firstBounds.tick << " row=" << firstBounds.row << " rig=" << firstBounds.rig
                  << ')';
    std::cout << "\nmotion: " << tag(motionPass) << " prev_pos_fails=" << prevFails;
    if (!motionPass)
        std::cout << " first=(tick=" << firstPrev.tick << " rig=" << firstPrev.rig << ')';
    std::cout << " | time: " << tag(timePass) << " worst=" << worstTime << "s fails=" << timeFails;
    if (!timePass)
        std::cout << " first=(tick=" << firstTime.tick << ')';
    std::cout << " | coverage: " << tag(covPass) << '\n';
    if (!ink.empty())
        std::cout << "ink: PASS corners=" << ink.size() << " ticks=" << k << " surface_error=" << worstInk
                  << "m lift_error=" << worstLift << "m\n";
    return (posPass && normPass && boundsPass && motionPass && timePass && covPass) ? 0 : 1;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
