#include "flow.hpp"
#include <limits>
#include <stdexcept>

namespace {
namespace flow = raysynapse::device::flow;

void require(bool valid) {
    if (!valid)
        throw std::runtime_error("Flow test failed");
}

template<class Run> void reject(Run run) {
    try {
        run();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid flow input accepted");
}

} // namespace

int main() {
    flow::Params params{{9, 5, 7, .125f}, {0, 0, 0, .5f}, {.25f, 0, 0, 0}, {}};
    auto plan = flow::layout(params);
    require(plan.groups == glm::uvec3(2, 2, 2) && plan.cells == 315 && plan.bytes == 25200);
    auto invalid = [&](glm::vec4 grid) {
        auto copy = params;
        copy.grid = grid;
        reject([&] { (void)flow::layout(copy); });
    };
    invalid({2, 8, 8, 1});
    invalid({3.5f, 8, 8, 1});
    invalid({2048, 2048, 2048, 1});
    invalid({8, 8, 8, 0});
    invalid({8, 8, 8, std::numeric_limits<float>::quiet_NaN()});
    unsigned calls = 0;
    for (unsigned n : {0, 1, 3, 66})
        reject([&] { flow::step(n, [&](auto) { ++calls; }); });
    require(calls == 0);
    flow::step(8, [&](flow::Dispatch dispatch) {
        using K = flow::Kernel;
        require(dispatch.pass == (calls == 0 ? K::advect : calls == 1 ? K::divergence :
                                  calls == 10 ? K::project : K::pressure));
        require(dispatch.field == (calls ? 1u : 0u));
        require(dispatch.pressure == (calls < 2 ? 1u : calls % 2));
        ++calls;
    });
    require(calls == 11);
}
