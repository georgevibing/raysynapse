#include "scene.hpp"
#include <cstring>
#include <iostream>

int main() {
    // A paused A/B must only touch the requested controls. Exercise
    // ordinary and scripted camera updates and every diagnostic mode.
    for (unsigned mode = 0; mode <= 5; ++mode) {
        coal::Shot shot;
        shot.mode = mode;
        shot.take(310);
        shot.update(1672, 941, true);
        const auto initial = shot.frame;
        if (initial.right.w != 0.f || initial.up.w != 0.f || initial.forward.w != 0.f)
            throw std::runtime_error("Optional optics were enabled at startup");
        for (unsigned step = 1; step <= 16; ++step) {
            unsigned flags = step % 16;
            shot.water = (flags & 8u) != 0;
            shot.hearth = (flags & 4u) != 0;
            shot.scatter = (flags & 1u) != 0;
            shot.refraction = (flags & 2u) != 0;
            shot.update(1672, 941, false);
            auto expected = initial;
            if (mode == 0 && shot.hearth)
                expected.sim.options.x += 8.f + (shot.scatter ? 16.f : 0.f);
            expected.forward.w = mode == 0 && shot.water ? 1.f : 0.f;
            expected.right.w = mode == 0 && shot.scatter ? 1.f : 0.f;
            expected.up.w = mode == 0 && shot.refraction ? 1.f : 0.f;
            if (std::memcmp(&expected, &shot.frame, sizeof(expected)) != 0)
                throw std::runtime_error("Optical controls changed unrelated uniforms");
        }
    }
    coal::Shot shot;
    shot.shore = true;
    shot.entrance();
    shot.update(1672, 941, false);
    if (shot.target.y != .025f || shot.radius != 2.16f || shot.frame.forward.w != 0.f)
        throw std::runtime_error("Shore camera must not enable an effect");
    shot.zoom(.25f);
    if (std::abs(shot.target.y - .377f) > 1.e-6f)
        throw std::runtime_error("Zoom did not frame the wood");
    shot.zoom(4.f);
    if (std::abs(shot.target.y - .025f) > 1.e-6f)
        throw std::runtime_error("Zoom lost the reflection");
    auto replay = [&] {
        shot.restart();
        unsigned cuts = 0;
        float previous = 0;
        for (unsigned i = 1; i <= shot.leadIn + shot.filmTicks; ++i) {
            unsigned tick = i <= shot.leadIn ? 0 : i - shot.leadIn;
            shot.film(tick);
            shot.update(3840, 2160, true);
            if (!(glm::length(glm::vec3(shot.frame.eye)) < 3.f && shot.frame.eye.y > 0) ||
                shot.fuel != (tick < 930) || shot.elapsed != i)
                throw std::runtime_error("Invalid film state");
            if (tick && std::abs(shot.radius - previous) > .1f)
                ++cuts;
            previous = shot.radius;
        }
        if (cuts != 3 || shot.heat >= 20 || !shot.smoke)
            throw std::runtime_error("Unexpected film edit or burn");
        return shot.frame;
    };
    auto first = replay(), second = replay();
    if (std::memcmp(&first, &second, sizeof(first)))
        throw std::runtime_error("Film restart drift");
    std::cout << "Independent optics switches, diagnostic isolation and exact reset passed\n";
}
