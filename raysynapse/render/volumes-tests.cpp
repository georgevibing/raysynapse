#include "volumes-scatter.hpp"
#include <iostream>

namespace {
using namespace raysynapse::render::volumes;
void check(bool valid) {
    if (!valid)
        throw std::runtime_error("Volume transfer mismatch");
}
template <typename F> void reject(F attempt) {
    try {
        attempt();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid volume accepted");
}
void transfer() {
    const glm::vec3 source(1, 2, 4), background(.2f, .3f, .4f);
    const auto full = homogeneous(.42f, 3.5f, source);
    const auto split = compose(homogeneous(.42f, .5f, source), homogeneous(.42f, 3, source));
    const auto t = float(std::exp(-.42 * 3.5));
    check(std::abs(full.transmission - t) < .000001f);
    check(glm::length(split.over(background) - glm::mix(source, background, t)) < .000002f);
    check(homogeneous(0, 3, source).over(background) == background);
    reject([&] { (void)homogeneous(-1, 1, source); });
    reject([] { (void)aperture({0, 0, 0}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}); });
    auto opening = aperture({0, 0, 0}, {0, 0, 1}, {1, 0, 0}, {0, 1, 0});
    for (auto plane : opening)
        check(glm::dot(plane, glm::vec4(0, 0, 2, 1)) > 0);
}
void scattering() {
    std::vector<float> density(27);
    density[13] = 1;
    const auto grid = build({2, 2, 2}, glm::vec3(-1), glm::vec3(1), density);
    check(grid.majorant == std::vector<float>(8, 1));
    const Medium medium{.extinction = .45f, .albedo = {.55f, .85f, .9f}, .asymmetry = .25f};
    const glm::vec3 sun(0, 1, 0);
    const auto on = scatter(grid, medium, sun);
    const auto off = scatter(grid, medium, sun, {.cacheBytes = 0});
    const auto vacuum = scatter(grid, {}, sun);
    check(on.size() == 27 && on[13].coefficients[0].x > 0);
    for (size_t i = 0; i < on.size(); ++i)
        for (size_t j = 0; j < on[i].coefficients.size(); ++j) {
            check(glm::length(on[i].coefficients[j] - off[i].coefficients[j]) < .000001f);
            check(vacuum[i].coefficients[j] == glm::vec4(0));
        }
    reject([&] { (void)scatter(grid, medium, sun, {.orders = 17}); });
    reject([&] { (void)scatter(grid, medium, 2.f * sun); });
    reject([&] { (void)scatter(grid, medium, sun, {.cacheBytes = 16777217}); });
    density[0] = 1;
    const auto open = build({2, 2, 2}, glm::vec3(0), glm::vec3(1), density);
    reject([&] { (void)scatter(open, medium, sun); });
    density[1] = -1;
    reject([&] { (void)build({2, 2, 2}, glm::vec3(0), glm::vec3(1), density); });
    reject([] { (void)build({4096, 4096, 4096}, glm::vec3(0), glm::vec3(1), {}); });
}
} // namespace

int main() try {
    transfer();
    scattering();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
