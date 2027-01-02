#include "photometry.hpp"
#include <iostream>

namespace {
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("Photometry control failed");
}
void rejects(auto operation) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid photometric input accepted");
}
} // namespace

int main() try {
    using namespace raysynapse::render::photometry;
    Camera camera{.aperture = 8, .seconds = 1. / 128};
    require(std::abs(camera.ev100() - 13.) < 1e-10);
    const auto base = camera.exposure();
    require(std::abs(base * 1.2 * 8192 - 1) < 1e-6);
    camera.seconds /= 2;
    require(camera.exposure() == base / 2);
    camera.iso *= 2;
    require(camera.exposure() == base);
    camera.compensation = 1.;
    require(camera.exposure() == base * 2);
    camera.aperture *= 2;
    require(camera.exposure() == base / 2);
    require(std::abs(pointCandela(400 * std::numbers::pi_v<float>) - 100.f) < 1e-5f);
    const glm::vec3 weights(.2126f, .7152f, .0722f);
    for (auto rgb : {glm::vec3(1), glm::vec3(.5f, 1, .2f), glm::vec3(0, 0, 1)})
        require(std::abs(glm::dot(weights, tint(800, rgb)) - 800) < .001f);
    for (float inner : {0.f, .2f, .7f}) {
        const float outer = .8f;
        const double cd = spotCandela(1200, inner, outer);
        // Integrate in angle rather than reusing the cosine-space solution.
        double flux = 0;
        constexpr double step = std::numbers::pi / 65536;
        for (double theta = step / 2; theta < outer; theta += step) {
            double ramp = std::min(1., (std::cos(theta) - std::cos(double(outer))) /
                                           (std::cos(double(inner)) - std::cos(double(outer))));
            flux += cd * ramp * ramp * 2 * std::numbers::pi * std::sin(theta) * step;
        }
        require(std::abs(flux - 1200) < .001);
    }
    rejects([] { (void)Camera{.seconds = 0}.exposure(); });
    rejects([] { (void)Camera{.iso = -1}.exposure(); });
    rejects([] { (void)Camera{.compensation = 2000}.exposure(); });
    rejects([] { (void)Camera{.aperture = NAN}.ev100(); });
    rejects([] { tint(1, glm::vec3(0)); });
    rejects([] { tint(1, glm::vec3(-1, 1, 1)); });
    rejects([] { pointCandela(INFINITY); });
    rejects([] { spotCandela(0, .3f, .3f); });
    rejects([] { spotCandela(1, 0, std::numeric_limits<float>::epsilon()); });
    std::cout << "EV, tint and solid angle controls passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
