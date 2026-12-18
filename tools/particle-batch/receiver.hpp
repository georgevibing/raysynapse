#pragma once

#include <engine/device/particle-interactions.hpp>
#include <vector>

namespace fixture {
namespace px = engine::device::particles;

inline float height(unsigned x, unsigned z) {
    return float((17 * x + 13 * z) % 5) * .0625f;
}

// Equal-time contacts. The median split puts the wall before the floor,
// reversing their initial order. Child placement reveals which hit won.
inline std::vector<px::Triangle> corner() {
    std::vector<px::Triangle> mesh{{{-4, 0, -4}, {12, 0, -4}, {-4, 0, 12}},
                                   {{0, -4, -4}, {0, 12, -4}, {0, -4, 12}}};
    for (unsigned i = 0; i < 128; ++i) {
        float x = i % 2 ? 100.f : -100.f;
        mesh.push_back({{x, 0, 0}, {x + 1, 0, 0}, {x, 0, 1}});
    }
    return mesh;
}
inline const px::Particle source{{1, 1, 1, 0}, {-16, -16, 0, 1}, {1, 1, 1, .125f}, {}};
inline const std::array child{px::Child{.trigger = px::Trigger::impact, .radius = .0625f}};

// Deliberately shuffled elevations. Both halves cover a square metre, and
// positions are binary fractions so vertical interior hits have exact answers.
inline std::vector<px::Triangle> receiver() {
    std::vector<px::Triangle> mesh;
    mesh.reserve(32768);
    for (unsigned z = 0; z < 128; ++z)
        for (unsigned x = 0; x < 128; ++x) {
            float a = float(x), b = float(z), y = height(x, z);
            mesh.push_back({{a, y, b}, {a + 1, y, b}, {a, y, b + 1}});
            mesh.push_back({{a + 1, y, b}, {a + 1, y, b + 1}, {a, y, b + 1}});
        }
    return mesh;
}

inline std::vector<px::Particle> drops() {
    std::vector<px::Particle> particles(257);
    for (unsigned i = 0; i < 257; ++i) {
        float x = i == 256 ? -1.f : float((53 * i + 7) % 128) + .25f;
        float z = float((97 * i + 13 * (i / 128) + 23) % 128) + .5f;
        particles[i] = {{x, 1.5f, z, 0}, {0, -16, 0, 1}, {x, 1.5f, z, .125f}, {}};
    }
    return particles;
}
} // namespace fixture
