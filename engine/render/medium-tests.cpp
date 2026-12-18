#include <engine/render/emission.hpp>
#include <engine/render/medium.hpp>
#include <iostream>
#include <limits>

namespace {
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void rejects(auto call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Malformed medium input accepted");
}
} // namespace

int main() {
    using namespace engine::render::volume;
    constexpr double pi = std::numbers::pi;
    // The full solid angle integrates to one. The directional first
    // moment recovers g, including the backward-scattering convention.
    for (double g : {-.75, 0., .45, .8}) {
        constexpr unsigned n = 65536;
        double energy = 0., moment = 0.;
        for (unsigned i = 0; i < n; ++i) {
            double c = (i + .5) * 2. / n - 1.;
            double mass = 4. * pi / n * henyeyGreenstein(c, g);
            energy += mass;
            moment += c * mass;
        }
        require(std::abs(energy - 1.) < 1.e-7 && std::abs(moment - g) < 1.e-7, "Wrong phase measure");
    }
    for (double g : {-.999999, .999999}) {
        const double k = 1. - std::abs(g);
        const double pole = henyeyGreenstein(std::copysign(1., g), g);
        require(std::abs(4. * pi * pole * k * k - (1. + std::abs(g))) < 1.e-12, "Unstable phase pole");
    }
    const glm::dvec3 beam{2., 4., 1.};
    const engine::render::volumes::Medium dye{2.f, {.25f, .5f, 0.f}, 0.f};
    const auto source = singleScatter(beam, std::log(2.), dye, -.4);
    const auto transmitted = integrate(source, dye.extinction, .5);
    const glm::dvec3 expected = beam * glm::dvec3(dye.albedo) * ((1. - std::exp(-1.)) / (8. * pi));
    require(glm::length(transmitted.radiance - expected) < 1.e-14, "Shadow or camera loss counted twice");
    for (auto dark : {singleScatter(beam, 0., 0., .8, 1., .3), singleScatter(beam, 0., 1., 0., 1., .3),
                      singleScatter(beam, 1000., 1., .8, 1., .3)})
        require(dark == glm::dvec3(0.), "Empty, absorbing or occluded sample scattered");

    // A linear log-index ramp covering the ray has half the lever arm
    // of a thin lens at the eye. A kick at the surface has none.
    const glm::dvec2 gradient{.002, -.001};
    for (unsigned count : {1u, 3u, 128u}) {
        const double step = 6. / count;
        glm::dvec2 bend{};
        for (unsigned j = 0; j < count; ++j)
            bend += refractiveStep(gradient, (j + .5) * step, 6., step);
        require(glm::length(bend - 3. * gradient) < 1.e-14, "Deflection changed with sample count");
    }
    require(refractiveStep(gradient, 6., 6., .3) == glm::dvec2(0.), "Receiver self-refraction");
    require(refractionWeight(2., 2., .1) == 1. && refractionWeight(2., 0., .1) == 0. &&
                refractionWeight(0., 2., .1) == 0. && refractionWeight(2., 1.8, .1) == 0. &&
                refractionWeight(2., 2.2, .1) == 0. &&
                std::abs(refractionWeight(2., 1.925, .1) - .5) < 1.e-12,
            "Warp admitted a silhouette or lost a matching surface");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    rejects([&] { henyeyGreenstein(1., 1.); });
    rejects([&] { henyeyGreenstein(1.1, 0.); });
    rejects([&] { singleScatter(beam, -.1, 2., .5, 0., .3); });
    rejects([&] { singleScatter(beam, 0., 2., 1.1, 0., .3); });
    rejects([&] { singleScatter(beam, 0., nan, .5, 0., .3); });
    rejects([&] { singleScatter(-beam, 0., dye, .4); });
    rejects([&] { refractiveStep({0., nan}, 1., 2., .1); });
    rejects([&] { refractiveStep(gradient, 3., 2., .1); });
    rejects([&] { refractiveStep(gradient, 0., 0., .1); });
    rejects([&] { refractionWeight(1., 1., 0.); });
    rejects([&] { refractionWeight(nan, 1., .1); });
    std::cout << "Phase, single scattering, refractive ramp and depth guards passed\n";
}
