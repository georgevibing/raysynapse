#include <raysynapse/render/emission.hpp>
#include <iostream>

int main() {
    using namespace raysynapse::render::volume;
    const glm::dvec3 light{.8, .4, .1};
    const auto clear = integrate(light, 0, 3.);
    if (clear.radiance != light * 3. || clear.transmission != 1.)
        return 1;
    auto behind = frontToBack(integrate({}, 1000, 2.), clear);
    if (behind.radiance != glm::dvec3(0.) || behind.transmission != 0.)
        return 2;
    for (double extinction : {0., 1.e-16, .00001, .01, 1., 30., 1.e4}) {
        auto expected = integrate(light, extinction, 1.);
        Segment actual;
        for (int i = 0; i < 128; ++i)
            actual = frontToBack(actual, integrate(light, extinction, 1. / 128));
        if (glm::length(expected.radiance - actual.radiance) > 1.e-12 ||
            std::abs(expected.transmission - actual.transmission) > 1.e-12)
            return 3;
    }
    try {
        (void)integrate(light, -1, 0);
        return 4;
    } catch (const std::invalid_argument&) {
    }
    std::cout << "Clear emission, occlusion and mixed slabs pass\n";
}
