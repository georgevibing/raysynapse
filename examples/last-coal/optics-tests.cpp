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
        if (initial.right.w != 0.f || initial.up.w != 0.f)
            throw std::runtime_error("Optional optics were enabled at startup");
        for (unsigned flags : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 0u}) {
            shot.hearth = (flags & 4u) != 0;
            shot.scatter = (flags & 1u) != 0;
            shot.refraction = (flags & 2u) != 0;
            shot.update(1672, 941, false);
            auto expected = initial;
            if (mode == 0 && shot.hearth)
                expected.sim.options.x += 8.f + (shot.scatter ? 16.f : 0.f);
            expected.right.w = mode == 0 && shot.scatter ? 1.f : 0.f;
            expected.up.w = mode == 0 && shot.refraction ? 1.f : 0.f;
            if (std::memcmp(&expected, &shot.frame, sizeof(expected)) != 0)
                throw std::runtime_error("Optical controls changed unrelated uniforms");
        }
    }
    std::cout << "Independent optics switches, diagnostic isolation and exact reset passed\n";
}
