#include "surface.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <glm/glm.hpp>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace {
using raysynapse::animation::SurfaceFrames;
using raysynapse::render::Vertex;

void check(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
}
bool finite3(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite4(glm::vec4 v) { return finite3(glm::vec3(v)) && std::isfinite(v.w); }
bool close3(glm::vec3 a, glm::vec3 b) { return finite3(a) && glm::length(a - b) < 1e-4f; }
bool close4(glm::vec4 a, glm::vec4 b) { return finite4(a) && glm::length(a - b) < 1e-4f; }
bool sameBits(const Vertex& a, const Vertex& b) { return std::memcmp(&a, &b, sizeof(Vertex)) == 0; }
bool sameSpan(std::span<const Vertex> a, std::span<const Vertex> b) {
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!sameBits(a[i], b[i]))
            return false;
    return true;
}
bool keptData(const Vertex& a, const Vertex& b) {
    return a.position == b.position && a.uv == b.uv && a.color == b.color;
}
Vertex makeVertex(glm::vec3 p, glm::vec2 uv, float tag, glm::vec4 tan = {0.f, 1.f, 0.f, 1.f}) {
    return {p, {0.f, 0.f, -1.f}, uv, tan, {tag, tag * 0.5f, 0.25f, 1.f}};
}

void shearedPatch() {
    const std::vector<Vertex> rest = {
        makeVertex({0.f, 0.f, 0.f}, {0.f, 0.f}, 0.1f), makeVertex({1.f, 0.f, 0.f}, {1.f, 0.f}, 0.2f),
        makeVertex({1.f, 1.f, 0.f}, {1.f, 1.f}, 0.3f), makeVertex({0.f, 1.f, 0.f}, {0.f, 1.f}, 0.4f),
    };
    const uint32_t off = 17u;
    const std::vector<uint32_t> idx = {off, off + 1u, off + 2u, off, off + 2u, off + 3u};
    SurfaceFrames frames;
    check(frames.bind(rest, idx, off), "bind sheared patch with offset");

    const glm::vec3 origin{3.f, -2.f, 5.f}, eu{1.5f, 0.6f, -0.3f}, ev{0.9f, 1.4f, 0.8f};
    auto def = rest;
    for (auto& v : def)
        v.position = origin + v.uv.x * eu + v.uv.y * ev;
    const auto before = def;
    check(frames.update(def), "update sheared patch");

    const glm::vec3 n = glm::normalize(glm::cross(eu, ev));
    const glm::vec3 t = glm::normalize(eu - n * glm::dot(n, eu));
    const float w = glm::dot(glm::cross(n, t), ev) >= 0.f ? 1.f : -1.f;
    for (size_t i = 0; i < def.size(); ++i)
        check(keptData(def[i], before[i]) && close3(def[i].normal, n) && close4(def[i].tangent, {t, w}),
              "sheared patch frame and data");
}

void reflectedIslands() {
    const glm::vec2 uvs[3][4] = {
        {{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}},
        {{1.f, 0.f}, {0.f, 0.f}, {0.f, 1.f}, {1.f, 1.f}},
        {{0.f, 1.f}, {1.f, 1.f}, {1.f, 0.f}, {0.f, 0.f}},
    };
    const glm::vec2 xy[4] = {{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}};
    std::vector<Vertex> rest;
    std::vector<uint32_t> idx;
    for (uint32_t q = 0; q < 3u; ++q) {
        const uint32_t base = q * 4u;
        for (uint32_t k = 0; k < 4u; ++k)
            rest.push_back(makeVertex({xy[k].x, xy[k].y, static_cast<float>(q)}, uvs[q][k],
                                      0.05f * static_cast<float>(base + k)));
        idx.insert(idx.end(), {base, base + 1u, base + 2u, base, base + 2u, base + 3u});
    }
    SurfaceFrames frames;
    check(frames.bind(rest, idx), "bind reflected uv islands");

    const glm::vec3 ex{0.8f, 0.6f, 0.2f}, ey{-0.3f, 0.7f, 1.1f};
    auto def = rest;
    for (auto& v : def)
        v.position = v.position.x * ex + v.position.y * ey + glm::vec3(0.f, 0.f, v.position.z);
    const auto before = def;
    check(frames.update(def), "update reflected uv islands");

    const glm::vec3 n = glm::normalize(glm::cross(ex, ey));
    const glm::vec3 tx = glm::normalize(ex - n * glm::dot(n, ex));
    const glm::vec4 expected[3] = {{tx, 1.f}, {-tx, -1.f}, {tx, -1.f}};
    for (size_t i = 0; i < def.size(); ++i)
        check(keptData(def[i], before[i]) && close3(def[i].normal, n) &&
                  close4(def[i].tangent, expected[i / 4]),
              "reflected island frame and handedness");
}

void smoothAndSplit() {
    const float s = 1.f / std::sqrt(2.f);
    const glm::vec3 nL{-s, 0.f, s}, nR{s, 0.f, s};
    const glm::vec4 tL{s, 0.f, s, 1.f}, tR{s, 0.f, -s, 1.f};
    const std::vector<Vertex> rest = {
        makeVertex({0.f, 0.f, 0.f}, {1.f, 0.f}, 0.1f), makeVertex({0.f, 2.f, 0.f}, {1.f, 1.f}, 0.2f),
        makeVertex({-1.f, 1.f, 0.f}, {0.f, 0.5f}, 0.3f), makeVertex({1.f, 1.f, 0.f}, {2.f, 0.5f}, 0.4f),
    };
    const std::vector<uint32_t> smoothIdx = {0u, 1u, 2u, 0u, 3u, 1u};
    SurfaceFrames smooth;
    check(smooth.bind(rest, smoothIdx), "bind smooth tent");
    auto def = rest;
    def[0].position.z = def[1].position.z = 1.f;
    auto before = def;
    check(smooth.update(def), "update smooth tent");
    check(close3(def[0].normal, {0.f, 0.f, 1.f}) && close3(def[1].normal, {0.f, 0.f, 1.f}) &&
              close4(def[0].tangent, {1.f, 0.f, 0.f, 1.f}) && close4(def[1].tangent, {1.f, 0.f, 0.f, 1.f}),
          "smooth ridge basis");
    check(close3(def[2].normal, nL) && close4(def[2].tangent, tL) && close3(def[3].normal, nR) &&
              close4(def[3].tangent, tR),
          "smooth wing basis");
    for (size_t i = 0; i < def.size(); ++i)
        check(keptData(def[i], before[i]), "smooth keeps position, uv, color");

    std::vector<Vertex> splitRest = {rest[0], rest[1], rest[2], rest[0], rest[3], rest[1]};
    splitRest[3].color.r = 0.7f;
    splitRest[5].color.r = 0.8f;
    const std::vector<uint32_t> splitIdx = {0u, 1u, 2u, 3u, 4u, 5u};
    SurfaceFrames split;
    check(split.bind(splitRest, splitIdx), "bind split tent");
    auto splitDef = splitRest;
    splitDef[0].position.z = splitDef[1].position.z = splitDef[3].position.z = splitDef[5].position.z = 1.f;
    before = splitDef;
    check(split.update(splitDef), "update split tent");
    for (size_t i = 0; i < 6; ++i)
        check(keptData(splitDef[i], before[i]) && close3(splitDef[i].normal, i < 3 ? nL : nR) &&
                  close4(splitDef[i].tangent, i < 3 ? tL : tR),
              "split seam has no implicit welding");
}

void degeneracy() {
    const glm::vec4 tanZ{0.f, 0.f, 1.f, 1.f}, tanX{1.f, 0.f, 0.f, -1.f};
    const std::vector<Vertex> rest = {
        makeVertex({0.f, 0.f, 0.f}, {0.f, 0.f}, 0.1f, tanX),
        makeVertex({1.f, 0.f, 0.f}, {1.f, 0.f}, 0.2f, tanX),
        makeVertex({0.f, 1.f, 0.f}, {0.f, 1.f}, 0.3f, tanX),
        makeVertex({5.f, 5.f, 5.f}, {0.2f, 0.8f}, 0.4f, tanX),
        makeVertex({0.f, 0.f, 0.f}, {0.5f, 0.5f}, 0.5f, tanZ),
        makeVertex({1.f, 0.f, 0.f}, {0.5f, 0.5f}, 0.6f, tanZ),
        makeVertex({0.f, 1.f, 0.f}, {0.5f, 0.5f}, 0.7f, tanZ),
        makeVertex({0.f, 0.f, 1.f}, {0.25f, 0.75f}, 0.8f, tanX),
        makeVertex({0.f, 1.f, 1.f}, {0.25f, 0.75f}, 0.9f, tanX),
        makeVertex({0.f, 0.f, 2.f}, {0.25f, 0.75f}, 1.0f, tanX),
    };
    const std::vector<uint32_t> idx = {0u, 1u, 2u, 4u, 5u, 6u, 7u, 8u, 9u};
    SurfaceFrames frames;
    check(frames.bind(rest, idx), "bind degeneracy mesh");
    auto def = rest;
    def[0].position = def[1].position = def[2].position = {2.f, 2.f, 2.f};
    def[5].position = {2.f, 0.f, 0.f};
    def[6].position = {0.f, 2.f, 0.f};
    def[8].position = {0.f, 2.f, 1.f};
    def[9].position = {0.f, 0.f, 3.f};
    const auto before = def;
    check(frames.update(def), "update degeneracy mesh");

    for (size_t i = 0; i < 4; ++i)
        check(sameBits(def[i], before[i]), "collapsed and orphan vertices unchanged");
    for (size_t i = 4; i < 10; ++i) {
        const glm::vec3 wantN = i < 7 ? glm::vec3(0.f, 0.f, 1.f) : glm::vec3(1.f, 0.f, 0.f);
        const glm::vec3 tv(def[i].tangent);
        check(keptData(def[i], before[i]) && close3(def[i].normal, wantN), "collapsed uv normal and data");
        check(finite4(def[i].tangent) && std::abs(glm::length(tv) - 1.f) < 1e-4f &&
                  std::abs(glm::dot(def[i].normal, tv)) < 1e-4f &&
                  def[i].tangent.w == (i < 7 ? 1.f : -1.f),
              "collapsed uv orthogonal finite tangent with input handedness");
    }
}

void tiltedFrame() {
    SurfaceFrames frames;
    const auto t = glm::vec4(glm::normalize(glm::vec3(1)), -1.f);
    std::vector<Vertex> v(3, makeVertex({0,0,0}, {0,0}, .5f, t));
    const uint32_t tri[]{0,1,2};
    check(frames.bind(v, tri), "collapsed rest face");
    v[1].position = {1,-1,0};
    v[2].position = {0,1,-1};
    check(frames.update(v), "opening collapsed face");
    check(close3(v[0].normal, glm::vec3(t)), "unfolded normal");
    check(std::abs(glm::dot(v[0].normal, glm::vec3(v[0].tangent))) < 1e-4f &&
          std::abs(glm::length(glm::vec3(v[0].tangent))-1.f) < 1e-4f && v[0].tangent.w == -1,
          "parallel input tangent needs orthogonal fallback");
    v[1].uv = {1,0};
    v[2].uv = {0,1};
    v.push_back(makeVertex({1,1,0}, {0,1}, .4f));
    const uint32_t bad[]{0,1,2,1,0,3};
    check(!frames.bind(v, bad), "split mirrored seam required");
}

void validation() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const uint32_t hi = std::numeric_limits<uint32_t>::max();
    const std::vector<Vertex> good = {
        makeVertex({0.f, 0.f, 0.f}, {0.f, 0.f}, 0.1f),
        makeVertex({1.f, 0.f, 0.f}, {1.f, 0.f}, 0.2f),
        makeVertex({0.f, 1.f, 0.f}, {0.f, 1.f}, 0.3f),
    };
    const uint32_t off = 10u;
    const std::vector<uint32_t> idx = {off, off + 1u, off + 2u};
    SurfaceFrames frames;
    auto scratch = good;
    check(!frames.update(scratch) && sameSpan(scratch, good), "default unbound update false");
    check(frames.bind(good, idx, off), "valid initial bind");

    auto badPos = good, badUv = good;
    badPos[1].position.x = nan;
    badUv[2].uv.y = -inf;
    const std::vector<uint32_t> badLow = {off - 1u, off + 1u, off + 2u};
    const std::vector<uint32_t> badHigh = {off, off + 1u, off + 3u};
    const std::vector<uint32_t> badCount = {off, off + 1u};
    const std::vector<uint32_t> wrapIdx = {0u, hi - 1u, hi};
    check(!frames.bind({}, idx, 0u) && !frames.bind(good, {}, 0u) && !frames.bind(good, badCount, off),
          "reject empty and nontriangular");
    check(!frames.bind(good, badLow, off) && !frames.bind(good, badHigh, off) &&
              !frames.bind(good, wrapIdx, hi - 1u),
          "reject out of range indices");
    check(!frames.bind(badPos, idx, off) && !frames.bind(badUv, idx, off), "reject nonfinite rest");

    auto def = good;
    check(frames.update(def) && close3(def[0].normal, {0.f, 0.f, 1.f}) &&
              close4(def[0].tangent, {1.f, 0.f, 0.f, 1.f}),
          "failed binds keep prior binding");
    auto shortDef = good;
    shortDef.pop_back();
    const auto shortBefore = shortDef;
    check(!frames.update({}) && !frames.update(shortDef) && sameSpan(shortDef, shortBefore),
          "reject wrong size without edits");
    for (float bad : {nan, inf}) {
        auto badDef = good;
        badDef[2].position.x = bad;
        const auto badBefore = badDef;
        check(!frames.update(badDef) && sameSpan(badDef, badBefore), "reject nonfinite deformed before edits");
    }
}
} // namespace

int main() try {
    shearedPatch();
    reflectedIslands();
    smoothAndSplit();
    degeneracy();
    validation();
    tiltedFrame();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
