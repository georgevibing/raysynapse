// Runs engine/device/shaders/light-shape.slang on the CPU: what a surface gets from the light that a probe keeps, against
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
    std::vector<Vector<float, 4>> results(2 * lights * normals);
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
    if (!failures) std::puts("light-shape: passed");
    return failures != 0;
}
