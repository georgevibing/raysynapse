// Independent passive transport control. See docs/flow.md for the translation command.
#include <raysynapse/device/flow.hpp>
#include <bit>
#include <stdexcept>
#include <vector>
#include "flow-cpu.hpp"

namespace flow = raysynapse::device::flow;

static void require(bool valid) {
    if (!valid)
        throw std::runtime_error("Passive flow changed the uniform velocity or field");
}

// Advect an unrelated four-channel field exactly one cell in a padded
// dispatch. A uniform incoming velocity has zero divergence on every face.
void translate(flow::Params params) {
    using Cell = Vector<float, 4>;
    using Pressure = Vector<float, 2>;
    const auto plan = flow::layout(params);
    const auto count = plan.cells;
    auto uniform = std::bit_cast<FlowParams_0>(params);
    std::vector<Cell> v[2], f[2];
    std::vector<Pressure> p[2];
    for (unsigned slot : {0, 1}) {
        v[slot].resize(count);
        f[slot].resize(count);
        p[slot].resize(count);
    }
    for (auto& velocity : v[0])
        velocity = {.25f, 0, 0, 0};
    const unsigned start = 2 + 9 * (2 + 5 * 2);
    f[0][start] = {.25f, .5f, .75f, 1};
    ComputeFunc kernels[]{advectMain, divergenceMain, pressureMain, projectMain};
    flow::step(8, [&](flow::Dispatch pass) {
        auto a = pass.field, b = pass.pressure;
        GlobalParams_0 bindings{&uniform, {v[a].data(), count}, {f[a].data(), count},
                                {v[1-a].data(), count}, {f[1-a].data(), count},
                                {p[b].data(), count}, {p[1-b].data(), count}};
        ComputeVaryingInput groups{{0, 0, 0}, {plan.groups.x, plan.groups.y, plan.groups.z}};
        kernels[unsigned(pass.pass)](&groups, nullptr, &bindings);
    });
    for (unsigned i = 0; i < count; ++i) {
        require(v[0][i].x == .25f && v[0][i].y == 0 && v[0][i].z == 0);
        auto sample = f[0][i];
        float expected = i == start + 1 ? 1.f : 0.f;
        require(sample.x == .25f * expected && sample.y == .5f * expected &&
                sample.z == .75f * expected && sample.w == expected);
    }
}

int main() {
    flow::Params params{{9, 5, 7, .125f}, {0, 0, 0, .5f}, {.25f, 0, 0, 0}, {}};
    translate(params);
    params.options.y = 1;
    translate(params);
}
