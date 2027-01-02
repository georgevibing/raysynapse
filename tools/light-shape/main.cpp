// Runs raysynapse/device/shaders/light-shape.slang on the CPU: what a surface gets from the light that a probe keeps, against
// the sum over all directions. The first three of 64 normals point up, sideways and down.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>
#include "light-shape-cpu.hpp"

int main() {
    constexpr unsigned lights = 5, normals = 64;
    // The mean error, as a share of the mean light, that each light may have.
    constexpr struct {
        const char* name;
        float limit;
    } cases[lights] = {{"even light", .003f}, {"half a sky", .02f}, {"a tilted opening", .05f}, {"ground under a sky", .02f}, {"two openings", .25f}};
    constexpr unsigned faces = 2 * lights * normals + 12;
    std::vector<Vector<float, 4>> results(faces + 32);
    GlobalParams_0 buffers{{results.data(), results.size()}};
    ComputeVaryingInput groups{{0, 0, 0}, {lights, normals, 1}};
    shapeSample(&groups, nullptr, &buffers);
    int failures = 0;
    for (unsigned light = 0; light < lights; ++light) {
        float error = 0, sum = 0;
        for (unsigned n = 0; n < normals; ++n) {
            const auto &got = results[2 * (light * normals + n)], &exact = results[2 * (light * normals + n) + 1];
            error += std::abs(got.x - exact.x) + std::abs(got.y - exact.y) + std::abs(got.z - exact.z);
            sum += exact.x + exact.y + exact.z;
        }
        std::printf("light-shape: %s, narrow %.3f, mean error %.4f, limit %.3f\n", cases[light].name,
                    results[2 * light * normals].w, error / sum, cases[light].limit);
        failures += !(error / sum <= cases[light].limit);
    }
    // Under an open sky the ground gets all of it, a wall half and a ceiling nothing.
    const float want[3] = {1, .5f, 0};
    for (unsigned n = 0; n < 3; ++n) {
        const float got = results[2 * (normals + n)].x;
        std::printf("light-shape: half a sky on normal %u gives %.3f, exact %.3f\n", n, got, want[n]);
        const float wide = results[2 * (normals + n) + 1].w;
        std::printf("light-shape: the curve for lamps gives %.3f there\n", wide);
        failures += !(std::abs(got - want[n]) <= .01f && std::abs(wide - want[n]) > .05f);
    }
    const auto &ledge = results[2 * lights * normals], &edge = results[2 * lights * normals + 1];
    std::printf("light-shape: ledge %.3f behind %.3f distant %.3f back %.3f, coplanar %.3f soft %.3f partial %.3f wide %.3f\n",
                ledge.x, ledge.y, ledge.z, ledge.w, edge.x, edge.y, edge.z, edge.w);
    failures += !(ledge.x == 1 && ledge.y == 0 && ledge.z == 0 && ledge.w == 0);
    failures += !(edge.x == 0 && std::abs(edge.y - .5f) < .001f && edge.z == .75f && edge.w == 1);
    const auto &fit = results[2 * lights * normals + 2], &gain = results[2 * lights * normals + 3];
    const auto &fade = results[2 * lights * normals + 4];
    std::printf("light-shape: range %.3f distant %.3f, gain %.3f approaching %.3f, weak lamp %.3f\n", fit.x, fit.y,
                gain.x, gain.y, fade.y);
    failures += !(fit.x == .75f && fit.y == 0 && fit.z == 0 && fit.w == 0);
    failures += !(std::abs(gain.x - .64f) < .001f && gain.y == 1 && gain.z == .5f && gain.w == 1);
    failures += !(fade.x == 1 && fade.y == .5f && fade.z == 0 && fade.w == 0);
    const auto &spread = results[2 * lights * normals + 5], &middle = results[2 * lights * normals + 6];
    std::printf("light-shape: spread %.3f, midpoint %.3f, grazing %.3f, behind %.3f\n", spread.y, middle.x,
                middle.y, middle.w);
    failures += !(spread.x == 0 && spread.y == .5f && spread.z == 0 && spread.w >= 1);
    failures += !(middle.x == 1 && middle.y == 0 && middle.z == 0 && middle.w == 0);
    const auto &hit = results[2 * lights * normals + 7], &through = results[2 * lights * normals + 8];
    const auto &side = results[2 * lights * normals + 9], &limits = results[2 * lights * normals + 10];
    std::printf("light-shape: blocker %.3f partial %.3f, sideways %.3f extended %.3f\n", hit.x, through.y, side.x, side.w);
    failures += !(hit.x == 1 && hit.y == 0 && hit.z == 0 && hit.w == 0);
    failures += !(through.x == 1 && through.y == .5f && through.z == 0 && through.w == 1);
    // A disk with a 60 degree half-angle at sqrt(3) cells has a radius of three cells.
    failures += !(std::abs(side.x - .8f) < .001f && side.y == 1 && side.z == 1 && std::abs(side.w - 36.f / 37) < .001f);
    failures += !(limits.x == 1 && limits.y == 1 && limits.z == .5f && limits.w == 1);
    const auto &lift = results[2 * lights * normals + 11];
    failures += !(lift.x == 1 && lift.y == 1 && lift.z == .5f && lift.w == 0);
    for (unsigned flags = 0; flags < 4; ++flags) {
        for (unsigned ray = 0; ray < 4; ++ray) {
            const auto &face = results[faces + 4 * flags + ray];
            const bool rear = ray == 1 || ray == 3, sheet = flags == 2 || flags == 3;
            const float sign = rear && sheet ? -1.f : 1.f;
            if (face.x != -.6f * sign || face.y != .8f * sign || face.z != 0 || face.w != float(rear && !sheet)) {
                std::printf("light-shape: flags %u ray %u gave normal (%g, %g, %g), back %g\n",
                            flags, ray, face.x, face.y, face.z, face.w);
                ++failures;
            }
        }
    }
    const auto &crossing = results[faces + 16], &fill = results[faces + 17];
    failures += !(crossing.x == 1 && crossing.y == .25f && crossing.z == 1 && crossing.w == 1);
    failures += !(fill.x == 1 && fill.y == 1 && fill.z == 0 && fill.w == 0);
    const auto &horizon = results[faces + 18], &plain = results[faces + 19];
    failures += !(horizon.x == 0 && horizon.y == .625f && horizon.z == 1 && horizon.w == 1);
    failures += !(plain.x == 1 && plain.y == .5f && plain.z == 0 && plain.w == 0);
    const auto &wall = results[faces + 20];
    failures += !(wall.x == wall.y && wall.x > .1f && wall.x < .11f && wall.z == 0 && wall.w == 0);
    const auto &levels = results[faces + 21], &border = results[faces + 22];
    failures += !(std::abs(levels.x - .1f) < 1.e-6f && levels.y == levels.x && levels.z == 1 && levels.w == 1);
    failures += !(border.x == 1 && border.y == 1 && std::abs(border.z - .55f) < 1.e-6f && border.w > border.z && border.w < 1);
    const auto &rim = results[faces + 23], &rimFade = results[faces + 24];
    const auto &sky = results[faces + 25], &screen = results[faces + 26];
    failures += !(rim.x == 1 && rim.y == 0 && rim.z == 0 && rim.w == 0);
    failures += !(rimFade.x == 0 && rimFade.y == 0 && rimFade.z == .5f && rimFade.w == 0);
    failures += !(sky.x == .125f && sky.y == .5625f && sky.z == 1 && sky.w == 1);
    failures += !(screen.x == 1 && screen.y == 0 && screen.z == 0 && screen.w == 0);
    const auto &fresh = results[faces + 27], &stale = results[faces + 28];
    failures += !(fresh.x == 1 && fresh.y == .84375f && fresh.z == .5f && fresh.w == .15625f);
    failures += !(stale.x == 0 && stale.y == 0 && stale.z == 0 && stale.w == 1);
    const auto &last = results[faces + 29], &box = results[faces + 30], &retry = results[faces + 31];
    failures += !(last.x == 1048575 && last.y == 2047 && last.z == 1 && last.w == 1);
    failures += !(box.x == 2 && box.y == 9 && box.z == 0 && box.w == 0);
    failures += !(retry.x == 1 && retry.y == 1 && retry.z == 1 && retry.w == 1);
    if (!failures) std::puts("light-shape: passed");
    return failures != 0;
}
