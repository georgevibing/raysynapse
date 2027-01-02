#include "coordinates.hpp"
#include "../render/camera.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace raysynapse::world;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <typename F> void reject(F attempt) {
    try {
        attempt();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("Invalid coordinate accepted");
}

void boundaries() {
    Grid grid;
    const auto lo = std::numeric_limits<std::int64_t>::min();
    const auto hi = std::numeric_limits<std::int64_t>::max();
    const double limit = std::nextafter(64., 0.);
    const double epsilon = 64. - limit;
    const auto left = grid.split({-64, -64.5, -epsilon});
    check(left == Position{{-1, -2, -1}, {0, 63.5, limit}}, "negative floor");
    check(grid.split({limit, 64., 0}) == Position{{0, 1, 0}, {limit, 0, 0}}, "positive floor");
    check(grid.normalize({{1, 1, 1}, {-1, -66, 64}}) == Position{{0, -1, 2}, {63, 62, 0}},
          "normalize crossing both sides");
    const Position a{{hi - 1, lo + 1, -1}, {limit, 0, limit}};
    const Position b{{hi, lo, 0}, {epsilon * .25, limit, epsilon}};
    check(grid.delta(b, a) == glm::dvec3(1.25 * epsilon, -epsilon, 2 * epsilon),
          "opposite sides of a boundary");
    check(grid.delta(a, b) == -grid.delta(b, a), "symmetry");
    check(grid.delta({{lo, hi, 0}, {}}, {{hi, lo, 0}, {}}) == glm::dvec3(-0x1p70, 0x1p70, 0),
          "overflow-free long separation");
    check(grid.translate({{lo, hi, 0}, {2, 0, 0}}, {-1, 1, 0}) == Position{{lo, hi, 0}, {1, 1, 0}},
          "legal inward motion at limits");
    check(grid.translate({{}, {.125, .25, .75}}, {0x1p60, -0x1p60, 0}).local == glm::dvec3(.125, .25, .75),
          "a large displacement swallowed the local offset");
    const Grid decimal(10.);
    check(decimal.split({-10, 30, -0.5}) == Position{{-1, 3, -1}, {0, 0, 9.5}}, "non-power-of-two width");
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto inf = std::numeric_limits<double>::infinity();
    reject([] { Grid invalid(0); });
    reject([] { Grid invalid(-1); });
    reject([&] { Grid invalid(nan); });
    reject([&] { Grid invalid(inf); });
    reject([&] { (void)grid.split({1, nan, 0}); });
    reject([&] { (void)grid.split({0, -inf, 0}); });
    reject([&] { (void)grid.split({0, 0, 0x1p69}); });
    reject([&] { (void)grid.translate({{lo, 0, 0}, {}}, {-1, 0, 0}); });
    reject([&] { (void)grid.translate({{hi, 0, 0}, {63, 0, 0}}, {1, 0, 0}); });
    reject([&] { (void)grid.relative({{}, {64, 0, 0}}, {}); });
    reject([&] { (void)grid.relative({}, {{}, {0, -1, 0}}); });
}

void motion() {
    const Grid grid;
    const raysynapse::render::Perspective camera{
        {0, 0, 0}, glm::normalize(glm::vec3(.1f, .05f, -1)), 1, 1.8f, .05f, 12000};
    const auto vp = camera.projection() * camera.view();
    auto clip = [&](const Position& point, const Position& eye) {
        return vp * glm::vec4(grid.relative(point, eye), 1);
    };
    constexpr std::int64_t FAR = (std::int64_t(1) << 57) + 1;
    unsigned repeatedFloat = 0, repeatedDouble = 0;
    for (int tick = -500; tick <= 500; ++tick) {
        double s = tick / 1024.;
        if (float(1e7 + s) == float(1e7 + s + 1. / 1024))
            ++repeatedFloat;
        if ((0x1p62 + s) == (0x1p62 + s + 1. / 1024))
            ++repeatedDouble;
        // A camera and moving object cross two boundaries with different velocities.
        glm::dvec3 eye(64 + s, -.5 * s, -64 - s);
        glm::dvec3 point(64 + .5 * s, .125, -65);
        for (auto cell : std::array{Cell{156250, -156250, 156250}, Cell{-FAR, FAR, FAR + 1}}) {
            Position anchor{cell, {}};
            auto at = [&](glm::dvec3 v) { return grid.translate(anchor, v); };
            const auto eyeHere = at(eye), pointHere = at(point);
            check(grid.relative(pointHere, eyeHere) == glm::vec3(point - eye), "incorrect relative pose");
            check(clip(pointHere, eyeHere) == clip(grid.split(point), grid.split(eye)),
                  "rebase changed clip");
            auto prev = grid.translate(eyeHere, {-1. / 1024, .5 / 1024, 1. / 1024});
            auto prevPoint = grid.translate(pointHere, {-.5 / 1024, 0, 0});
            check(clip(prevPoint, prev) == clip(at(point - glm::dvec3(.5 / 1024, 0, 0)),
                                                at(eye - glm::dvec3(1. / 1024, -.5 / 1024, -1. / 1024))),
                  "previous frame mismatch");
            const auto otherEye = grid.translate(eyeHere, {.0625, 0, 0});
            check(grid.relative(pointHere, otherEye) == glm::vec3(point - eye - glm::dvec3(.0625, 0, 0)),
                  "second view corrupted first origin");
        }
    }
    check(repeatedFloat > 900 && repeatedDouble > 900, "absolute-coordinate control lost sensitivity");
    std::printf("absolute near-step repetitions out of 1001: float %u, double %u\n", repeatedFloat,
                repeatedDouble);
    Position p{{FAR, -FAR, 0}, {}};
    constexpr glm::dvec3 step{.125, -.625, 1.25};
    for (int i = 0; i < 100000; ++i)
        p = grid.translate(p, step);
    check(grid.delta(p, {{FAR, -FAR, 0}, {}}) == 100000. * step, "long diagonal traversal");
    for (int i = 0; i < 100000; ++i)
        p = grid.translate(p, -step);
    check(p == Position{{FAR, -FAR, 0}, {}}, "reverse drift");
}

void movingFrame() {
    const Grid grid(8.);
    const Cell huge{INT64_MAX - 10000, INT64_MIN + 10000, 9007199254740993LL};
    LocalFrame near(grid), far(grid, huge);
    auto relative = [](const LocalFrame& frame, glm::vec3 root, glm::vec3 offset) {
        return ((root - frame.high()) - frame.low()) + offset;
    };
    constexpr glm::vec3 offset(1.f / 131072, 1.f / 131072, 0);
    unsigned changes = 0, lost = 0;
    for (int i = -2048; i <= 2048; ++i) {
        // Cross each active frame boundary with submillimetre camera motion.
        const glm::dvec3 root(i * 8 + 4, i * -8 - 4, i * 8 + 3);
        for (double dx : {-0x1p-16, 0., 0x1p-16}) {
            const auto eye = root + glm::dvec3(dx, -dx, 1);
            const auto prior = far.origin();
            far.recenter(far.world(eye));
            near.recenter(near.world(eye));
            changes += prior != far.origin();
            check(far.high() == near.high() && far.low() == near.low(), "camera uniform changed at scale");
            check(std::abs(far.low().x) <= 4 && std::abs(far.low().y) <= 4, "failed recenter");
            const auto ideal = glm::vec3(root - eye + glm::dvec3(offset));
            const auto got = relative(far, glm::vec3(root), offset);
            check(got == ideal && relative(near, glm::vec3(root), offset) == ideal,
                  "lost small feature near moving frame boundary");
            lost += glm::vec3(root) + offset - glm::vec3(eye) != ideal;
        }
    }
    check(changes > 8000 && lost > 10000, "weak moving-origin control");
    std::printf("moving-frame transitions %u, absolute-float detail losses %u/12291\n", changes, lost);
    const auto prior = far.eye();
    reject([&] { far.recenter({{}, {8, 0, 0}}); });
    check(far.eye() == prior, "invalid move replaced camera");
    far.recenter({{INT64_MAX, INT64_MIN, 0}, {7., .25, 4.}});
    check(far.low() == glm::vec3(7, .25f, -4), "overflow on last cell");
}

void benchmark() {
    const Grid grid;
    constexpr int N = 16384;
    const Position eye = grid.split({1e7, -1e7, 0});
    std::vector<Position> points;
    std::vector<glm::dvec3> global;
    std::vector<glm::vec3> output(N);
    for (int i = 0; i < N; ++i) {
        global.emplace_back(1e7 + (i % 256) / 1024., -1e7 + (i % 64) * 3, -(i % 1024) * .5);
        points.push_back(grid.split(global.back()));
    }
    constexpr const char* names[] = {"absolute-f32", "absolute-f64", "split"};
    using Clock = std::chrono::steady_clock;
    for (int run = 0; run < 3; ++run)
        for (int turn = 0; turn < 3; ++turn) {
            int method = (run + turn) % 3;
            std::vector<double> samples;
            double checksum = 0;
            for (int frame = -16; frame < 100; ++frame) {
                auto next = glm::dvec3(1e7 + frame / 1024., -1e7, 0);
                auto view = grid.translate(eye, {frame / 1024., 0, 0});
                auto start = Clock::now();
                if (method == 0)
                    for (int i = 0; i < N; ++i)
                        output[i] = glm::vec3(global[i]) - glm::vec3(next);
                if (method == 1)
                    for (int i = 0; i < N; ++i)
                        output[i] = glm::vec3(global[i] - next);
                if (method == 2)
                    for (int i = 0; i < N; ++i)
                        output[i] = grid.relative(points[i], view);
                const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                if (frame >= 0)
                    samples.push_back(elapsed);
                for (auto v : output)
                    checksum += v.x + double(v.y) + v.z;
            }
            std::sort(samples.begin(), samples.end());
            std::printf("run=%d method=%s p50=%.6f p95=%.6f p99=%.6f max=%.6f checksum=%.9f\n", run,
                        names[method], samples[49], samples[94], samples[98], samples.back(), checksum);
        }
}
} // namespace

int main(int argc, char** argv) {
    boundaries();
    motion();
    movingFrame();
    if (argc > 1 && std::string_view(argv[1]) == "--benchmark")
        benchmark();
}
