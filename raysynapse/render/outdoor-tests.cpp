#include "outdoor.hpp"
#include <stdexcept>
#include <iomanip>
#include <iostream>
#include <string_view>
using namespace raysynapse::render;
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--sweep") {
        // Column-major host matrices for the independent hardware check.
        std::cout << std::setprecision(9);
        for (int i = -8; i <= 8; ++i) {
            const auto v = glm::normalize(glm::vec3{.35f * i, 1.f, .23f});
            const auto shadow = directionalCascade({}, v, 6.f, 512, 32.f);
            for (auto c = 0; c < 4; ++c)
                for (auto r = 0; r < 4; ++r)
                    std::cout << shadow.matrix[c][r] << ' ';
            std::cout << v.x << ' ' << v.y << ' ' << v.z << ' ' << shadow.texel << '\n';
        }
        return 0;
    }
    auto require = [](bool pass) {
        if (!pass)
            throw std::runtime_error("Outdoor reference failed");
    };
    auto light = glm::normalize(glm::vec3{-.6f, .55f, -.5f});
    glm::vec3 centre{11, 1.65f, -2};
    const auto a = directionalCascade(centre, light, 24.f, 2048, 2048.f);
    const auto front = a.matrix * glm::vec4(centre + light * 25.f, 1.f);
    const auto back = a.matrix * glm::vec4(centre - light * 25.f, 1.f);
    require(front.z < back.z && glm::length(glm::vec2(front - back)) < 1e-5f);
    const auto shift = directionalCascade(centre + glm::vec3{21, 6, -5}, light, 24.f, 2048, 2048.f);
    const auto moved = shift.matrix * glm::vec4(centre + light * 25.f, 1);
    const auto displacement = glm::vec2(moved - front) * 1024.f;
    require(glm::length(displacement - glm::round(displacement)) < .001f);
    for (float y : {.01f, .25f, .9f, 1.f}) {
        const auto d = glm::vec3{std::sqrt(1 - y * y), y, 0.f};
        const auto sun = solarTransmittance(y);
        require(sun.r >= sun.g && sun.g >= sun.b && sun.r <= 1 && sun.b >= 0);
        const auto vertical = directionalCascade({}, d, 8.f, 1024, 100.f);
        require(std::isfinite(vertical.matrix[0][0]));
    }
    const auto noon = solarTransmittance(1.f);
    const auto low = solarTransmittance(.1f);
    require(low.r / low.b > noon.r / noon.b && low.g < noon.g);
    require(solarTransmittance(-.01f) == glm::vec3(0));
    try {
        (void)directionalCascade({}, {}, 1, 512, 100);
        require(false);
    } catch (const std::invalid_argument&) {
    }
}
