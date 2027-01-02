// CPU checks for light points: the constants light-points.slang reads, against cameras of both
// projections, with reversed depth for the one that can have it, and the layout of the points.
#include "light-points.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstdio>
#include <string>

namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::detail;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "light-points: FAILED %s\n", what.c_str());
        ++failures;
    }
}
// A place in the world, through the matrix to a depth value and back through the constants.
void roundTrip(const char* name, glm::mat4 projection, bool reverse) {
    if (reverse) // 1 - z, as the devices draw it.
        for (int c = 0; c < 4; ++c)
            projection[c][2] = projection[c][3] - projection[c][2];
    const glm::vec3 eye(12, 3, -7), target(9, 1, 4);
    const glm::mat4 vp = projection * glm::lookAtRH(eye, target, glm::vec3(0, 1, 0));
    const auto points = pointFrame(vp, eye, 1919, 1079, reverse, 7, 11, {.enabled = true, .radius = .75f}, 13);
    const auto& f = points.view;
    const bool parallel = projection[2][3] == 0;
    expect((f.forward.w > 0) == parallel, std::string(name) + " knows its projection");
    expect(f.depth.z == (reverse ? 0.f : 1.f), std::string(name) + " knows an empty pixel");
    for (const glm::vec3 p : {glm::vec3(9, 1, 4), glm::vec3(10.5f, 2, 1), glm::vec3(2, 0, 25)}) {
        const glm::vec4 clip = vp * glm::vec4(p, 1);
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        const glm::vec4 h = f.unproject * glm::vec4(ndc, 1);
        expect(glm::distance(glm::vec3(h) / h.w + eye, p) < .002f * glm::distance(p, eye), std::string(name) + " finds the place again");
        const float axial = glm::dot(p - eye, glm::vec3(f.forward)), key = ndc.z * f.depth.x + f.depth.y;
        expect(std::abs((parallel ? key : 1 / key) - axial) < .002f * axial, std::string(name) + " finds the axial depth");
    }
    expect(points.layout == glm::uvec4(11, 480, 270, 13) && f.depth.w == 7, std::string(name) + " covers the last pixels");
    expect(f.right.w == .75f && f.control.x == 6 && f.control.y == 10, std::string(name) + " searches as its tier says");
}
} // namespace

int main() {
    const auto deep = glm::perspectiveRH_ZO(1.f, 16.f / 9, .1f, 200.f), flat = glm::orthoRH_ZO(-16.f, 16.f, -9.f, 9.f, .1f, 200.f);
    roundTrip("perspective", deep, false);
    roundTrip("reversed perspective", deep, true);
    roundTrip("parallel", flat, false);
    expect(pointLayout(1920, 1080) == PointLayout{480, 270}, "whole blocks");
    expect(pointLayout(1, 1).words() == pointWords * pointLayers, "a single pixel");
    expect(pointLayout(5, 9) == PointLayout{2, 3}, "part blocks");
    // A tiny view traces every pixel. A view of any size has room for its rays.
    expect(!pointsCarryRays(640, 360) && pointsCarryRays(641, 360) && pointsCarryRays(1920, 1080), "large views trace from points");
    const auto points = occlusionRaw(1920, 1080, true);
    expect(points == 777600 && occlusionRaw(3840, 2160, true) == 4 * points, "three words per point at full blocks");
    expect(occlusionRaw(640, 360, false) == 640 * 360 && occlusionRaw(641, 360, true) == 6 * 161 * 90,
           "both sides of the ray threshold");
    expect(occlusionRaw(1, 1, false) == 1 && occlusionRaw(5, 1, false) == 5, "a word per pixel in tiny views");
    expect(occlusionRaw(1, 1, true) == 6 && occlusionRaw(5, 1, true) == 12, "partial blocks may cost more than pixels");
    for (unsigned w : {1u, 5u, 641u, 1919u, 1921u})
        for (unsigned h : {1u, 3u, 361u, 1079u, 1081u}) {
            const auto layout = pointLayout(w, h);
            const auto last = (pointLayers * layout.down - 1) * layout.across + layout.across - 1;
            // smoothPass writes the last point's mean and variance, then its count.
            expect(occlusionRaw(w, h, true) == (last + 1) + 2 * last + 2, "last smoothed point fits exactly");
            expect(occlusionRaw(w, h, false) == w * h, "every pixel fits exactly");
        }
    const auto grown = occlusionRaw(1920, 1080, false, points);
    expect(grown == 1920 * 1080 && occlusionRaw(1920, 1080, true, grown) == grown, "switch paths once without repeated allocation");
    expect(occlusionRaw(1920, 1080, true) == points, "a fresh view starts with its own capacity");
    // The first word and the size of the largest view must survive as floats.
    const unsigned first = (1u << 24) - 1;
    const auto packed = pointOcclusion(.5f, first, 15360, 8640);
    const auto size = unsigned(packed.w);
    expect(packed.x == 8.5f && unsigned(packed.z) == first, "the first word survives");
    expect(size % 8192 == 3840 && size / 8192 == 2160, "the size of an 8K window x 2 survives");
    if (!failures)
        std::puts("light-points: passed");
    return failures != 0;
}
