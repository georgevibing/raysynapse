// Compare the Slang math translated for CPU execution to the public
// double-precision reference. See docs/medium.md for the build command.
#include <engine/render/medium.hpp>
#include <algorithm>
#include <iostream>
#include <vector>
#include "medium-cpu.hpp"

int main() {
    using namespace engine::render::volume;
    std::vector<Vector<float, 4>> inputs;
    for (float tau : {0.f, .001f, .123f, 1.f, 20.f, 100.f})
        for (int c = -100; c <= 100; ++c)
            for (float g : {-.94f, -.5f, 0.f, .35f, .83f, .97f})
                for (int i = 0; i <= 6; ++i)
                    inputs.push_back({tau, float(c * .01), g, float(i)});
    std::vector<Vector<float, 4>> results(inputs.size());
    GlobalParams_0 bindings{{inputs.data(), inputs.size()}, {results.data(), results.size()}};
    ComputeVaryingInput groups{{0, 0, 0}, {unsigned(inputs.size()), 1, 1}};
    measureMedium(&groups, nullptr, &bindings);

    double scatter = 0., bend = 0., depth = 0.;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto a = inputs[i], b = results[i];
        if (!std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.z) || !std::isfinite(b.w)) {
            std::cerr << "Non-finite shader result at sample " << i << '\n';
            return 1;
        }
        double source = singleScatter({2., 4., 1.}, a.x, 2., .5, a.y, a.z).y;
        auto offset = refractiveStep({.0002, -.0001}, a.w, 6., .25);
        double weight = refractionWeight(2., 2. + .03 * a.w, .125);
        scatter = std::max(scatter, std::abs(source - b.x) / std::max(1., std::abs(source)));
        bend = std::max({bend, std::abs(offset.x - b.y), std::abs(offset.y - b.z)});
        depth = std::max(depth, std::abs(weight - b.w));
    }
    std::cout << inputs.size() << " samples, max normalized scatter error " << scatter
              << ", bend " << bend << ", guard " << depth << '\n';
    return scatter > 2.e-5 || bend > 1.e-10 || depth > 5.e-6;
}
