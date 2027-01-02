#include <raysynapse/device/particle-curve.hpp>
#include <bit>
#include <iostream>
#include <vector>
#include "curve-cpu.hpp"

namespace fx = raysynapse::render::fx;
namespace p = raysynapse::device::particles;

int main() try {
    std::array<fx::LifetimeKey, 16> keys{};
    for (unsigned i = 0; i < keys.size(); ++i) {
        float t = (i + 1) / 18.f;
        keys[i] = {t, (i % 2 ? 3.f : .25f) * t, {3 * t, 1 - t, (i % 3) * .125f, t * t}};
    }
    const auto rejects = [](const auto& values) {
        try {
            (void)p::packParticleCurve(values);
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error("Malformed particle curve accepted");
    };
    rejects(std::array{keys[1], keys[1]});
    rejects(std::array{keys[1], keys[0]});
    rejects(std::array<fx::LifetimeKey, 17>{});
    rejects(std::array{fx::LifetimeKey{0, -1}});
    rejects(std::array{fx::LifetimeKey{0, 1, {0, 0, 0, 2}}});

    std::array<fx::LifetimeCurve, 17> reference{};
    std::array<ParticleCurve_0, 17> input{};
    for (unsigned n = 0; n < input.size(); ++n) {
        const auto k = std::span(keys).first(n);
        reference[n].set(k);
        input[n] = std::bit_cast<ParticleCurve_0>(p::packParticleCurve(k));
    }
    std::vector<Vector<float, 4>> output(2 * 257 * input.size());
    GlobalParams_0 buffers{{input.data(), input.size()}, {output.data(), output.size()}};
    ComputeVaryingInput groups{{0, 0, 0}, {17, 257, 1}};
    curveSample(&groups, nullptr, &buffers);
    float worst = 0;
    for (unsigned n = 0; n < input.size(); ++n) {
        for (unsigned j = 0; j <= 256; ++j) {
            unsigned k = 2 * (n * 257 + j);
            const auto look = reference[n].sample(j / 256.f, .125f);
            const auto color = std::bit_cast<p::Vec4>(output[k]);
            auto check = [&](float a, float b) {
                float error = std::abs(a - b);
                if (!(error <= 1.e-6f))
                    throw std::runtime_error("Shader curve disagrees with CPU");
                worst = (std::max)(worst, error);
            };
            for (int i = 0; i < 4; i++)
                check(color[i], look.color[i]);
            check(output[k + 1].x, look.radius);
        }
    }
    std::cout << "4369 curve samples vs LifetimeCurve passed, maximum absolute error " << worst << '\n';
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
