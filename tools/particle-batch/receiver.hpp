#pragma once

#include <raysynapse/device/particle-interactions.hpp>
#include <vector>

namespace fixture {
namespace px = raysynapse::device::particles;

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

// All probes use dt=.125. The rotating face matches the two-joint
// skinned example. A material point on it has y=-1+t*(3+.5*z).
inline const std::array start{px::Triangle{{-2, -1, -2}, {2, -1, -2}, {0, -1, 2}}};
inline const std::array lift{px::Triangle{{-1.75f, 1, -2}, {2.25f, 1, -2}, {.25f, 1, 2}}};
inline const std::array bend{px::Triangle{{-2, 1, -2}, {2, 1, -2}, {0, 3, 2}}};
inline const std::array edgeA{px::Triangle{{0, -5, 0}, {2, -5, 0}, {0, -5, 2}}};
inline const std::array edgeB{px::Triangle{{0, 5, 0}, {2, 5, 0}, {.4f, 5, 2}}};
inline const std::array walls{px::Triangle{{-1, 0, -1}, {1, 0, -1}, {0, 0, 1}},
                              px::Triangle{{-1, 1, -1}, {1, 1, -1}, {0, 1, 1}}};
inline const std::array rising{walls[1], px::Triangle{{-1, 2, -1}, {1, 2, -1}, {0, 2, 1}}};
inline const std::array burst{
    px::Child{.trigger = px::Trigger::impact, .radius = .0625f, .minImpactSpeed = 15}};
inline px::Particle drop(float x, float y, float z, float radius = .125f, float vy = 0) {
    return {{x, y, z, 0}, {0, vy, 0, 1}, {x, y, z, radius}, {}};
}
inline const std::array rim{drop(1, 0, -.075f), drop(-.06f, 0, -.08f), drop(1, 0, -.126f)};

// The mesh is disjoint from the drop at both endpoints. The root box
// from the *last* pose alone would reject the true hit.
inline std::vector<px::Triangle> translated(float y) {
    std::vector<px::Triangle> mesh;
    for (unsigned i = 0; i < 257; ++i) {
        float x = float(4 * ((73 * i) % 257));
        mesh.push_back({{x, y, 0}, {x + 2, y, 0}, {x, y, 2}});
    }
    return mesh;
}

} // namespace fixture
