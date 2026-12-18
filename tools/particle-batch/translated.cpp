// Slang 2026.24 CPU translation of the actual hot kernel. Keep generated files local.
#include <engine/device/particle-interactions.hpp>
#include "receiver.hpp"
#include <bit>
#include <iostream>
#include <vector>
#include "interaction-cpu.hpp"

namespace px = engine::device::particles;
using History = Vector<std::uint32_t, 4>;
using Cell = Vector<float, 4>;
using Key = Vector<std::uint32_t, 2>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

struct Study {
    px::InteractionPlan plan;
    std::vector<Particle_0> slots;
    std::vector<Key> keys;
    std::vector<History> history;
    unsigned clock = 1;

    Study(unsigned count, std::span<const px::Triangle> mesh, std::span<const px::Child> chain = {})
        : plan(px::InteractionPlan::make(count, mesh, chain, .5f)), slots(count), keys(count),
          history(count) {
        for (auto& p : slots)
            p.positionAge_0.w = -1;
    }
    void run() {
        auto n = static_cast<unsigned>(slots.size());
        px::Frame f;
        px::configure(f, n, n);
        f.origin[3] = .125f;
        f.control[0] = ++clock * .125f;
        f.options[3] = .5f;
        f.reserved[0] = plan.shape;
        f.reserved[1][0] = plan.friction;
        f.reserved[1][2] = float(plan.nodes);
        auto params = std::bit_cast<ParticleParams_0>(f);
        std::vector<Cell> rules;
        rules.reserve(plan.records.size());
        for (const auto& record : plan.records)
            rules.push_back(std::bit_cast<Cell>(record));
        GlobalParams_0 map{&params,
                           {},
                           {slots.data(), n},
                           {keys.data(), n},
                           {},
                           {rules.data(), rules.size()},
                           {history.data(), n}};
        ComputeVaryingInput groups{{0, 0, 0}, {(n + 127) / 128, 1, 1}};
        particleInteract(&groups, nullptr, &map);
    }
};

// Independent vertical ray through horizontal square interiors. Every projected
// sample is farther than the radius from a cell boundary and diagonal.
double brute(std::span<const px::Triangle> mesh, double x, double z) {
    double best = -.5;
    for (const auto& t : mesh) {
        auto side = [&](const auto& a, const auto& b) {
            return (b[0] - a[0]) * (z - a[2]) - (b[2] - a[2]) * (x - a[0]);
        };
        if (side(t.a, t.b) >= 0 && side(t.b, t.c) >= 0 && side(t.c, t.a) >= 0) {
            double contact = t.a[1] + .125;
            best = (std::max)(best, contact + .5 * (contact + .5));
        }
    }
    return best;
}

void dense() {
    Study corner(2, fixture::corner(), fixture::child);
    corner.slots[0] = std::bit_cast<Particle_0>(fixture::source);
    corner.run();
    require(corner.slots[1].positionAge_0.x == .125f && corner.slots[1].positionAge_0.y == .0625f,
            "Threaded equal-time contact priority");
    auto mesh = fixture::receiver();
    auto particles = fixture::drops();
    Study study(unsigned(particles.size()), mesh);
    auto& plan = study.plan;
    require(plan.nodes == 16383 && plan.records.size() == px::InteractionPlan::recordLimit(32768),
            "Node budget");
    for (unsigned i = 0; i < particles.size(); ++i)
        study.slots[i] = std::bit_cast<Particle_0>(particles[i]);
    study.run();
    for (unsigned i = 0; i < particles.size(); ++i) {
        auto& p = particles[i].positionAge;
        require(study.slots[i].positionAge_0.y == brute(mesh, p[0], p[2]), "Dense independent reference");
    }
    // Oblique motion and glancing edge cases. Compare the threaded walk to a
    // linear search on the original input with exactly the same narrow phase.
    for (unsigned count : {129u, 510u, 513u, 2047u}) {
        const auto part = std::span(mesh).first(count);
        Study tree(1024, part);
        for (unsigned i = 0; i < tree.slots.size(); ++i) {
            auto& p = tree.slots[i];
            p.positionAge_0 = {float((2129 * i) % 8192) / 64, 1, float((61 * i) % 512) / 64, 0};
            p.priorSize_0.w = .03125f * float(1 + i % 5);
            p.velocityLife_0 = {float(int(i % 13) - 6), -10, float(int(i % 7) - 3), 1};
        }
        Study linear = tree;
        linear.plan.nodes = 0;
        unsigned k = px::InteractionPlan::firstTriangle;
        for (const auto& tri : part)
            for (const auto& p : {tri.a, tri.b, tri.c})
                linear.plan.records[k++] = {p[0], p[1], p[2], 0};
        tree.run();
        linear.run();
        for (unsigned i = 0; i < tree.slots.size(); ++i) {
            auto a = std::bit_cast<px::Particle>(tree.slots[i]);
            auto b = std::bit_cast<px::Particle>(linear.slots[i]);
            require(a.positionAge == b.positionAge && a.velocityLife == b.velocityLife &&
                        tree.history[i].y == linear.history[i].y,
                    "Traversal differs from direct sweep");
        }
    }
    std::cout << "257 independent 32768-triangle drops and 4096 linear sweep comparisons passed\n";
}

int main() try {
    dense();
    std::array<px::Triangle, 2> mesh{px::Triangle{{-2, 0, -1}, {2, 0, -1}, {0, 0, 3}},
                                     px::Triangle{{-2, -.25f, -1}, {2, -.25f, -1}, {0, -.25f, 3}}};
    std::array<px::Child, 2> chain{
        px::Child{.trigger = px::Trigger::impact,
                  .count = 2,
                  .seed = 11,
                  .velocity = {0, 2, 0},
                  .variation = {.5f, 0, 0},
                  .radius = .0625f,
                  .lifetime = .125f,
                  .minImpactSpeed = .35f},
        px::Child{.trigger = px::Trigger::death, .count = 1, .radius = .03125f, .lifetime = .5f}};
    Study study(65536, mesh, chain);
    const auto roots = unsigned(study.plan.shape[0]);
    for (unsigned i = 0; i < roots; ++i) {
        auto& p = study.slots[i];
        p.positionAge_0 = {i % 2 ? 4.f : 0.f, 1, 1, 0};
        p.velocityLife_0 = {0, -16, 0, 1};
        p.priorSize_0.w = .125f;
    }
    study.run();
    for (unsigned i = 0; i < roots; ++i) {
        bool hit = i % 2 == 0;
        require(study.slots[i].positionAge_0.y == (hit ? .6875f : -1.f), "Face sweep");
        require(study.history[i].y == unsigned(hit), "Contact counter");
        for (unsigned j : {1u, 2u}) {
            const auto& p = study.slots[j * roots + i];
            require(p.positionAge_0.w == (hit ? 0.f : -1.f), "Impact child");
            if (hit)
                require(p.positionAge_0.y == .0625f, "Impact placement");
        }
    }
    study.run();
    for (unsigned i = 0; i < roots; ++i) {
        bool hit = i % 2 == 0;
        for (unsigned j : {3u, 4u}) {
            const auto& p = study.slots[j * roots + i];
            require(p.positionAge_0.w == (hit ? 0.f : -1.f), "Death generation");
            if (hit)
                require(p.positionAge_0.y == .3125f, "Death placement");
        }
    }
    require(study.slots.back().positionAge_0.w < 0, "Unused tail");
    Study cap(2, std::array{px::Triangle{{0, 0, 0}, {2, 0, 0}, {0, 0, 2}}});
    for (unsigned i = 0; i < 2; i++) {
        cap.slots[i].positionAge_0 = {-.0625f, 1, i == 0 ? .5f : -.0625f, 0};
        cap.slots[i].velocityLife_0 = {0, -16, 0, 1};
        cap.slots[i].priorSize_0.w = .125f;
    }
    cap.run();
    require(cap.slots[0].velocityLife_0.x < 0 && cap.slots[1].velocityLife_0.x < 0 &&
                cap.slots[1].velocityLife_0.z < 0,
            "Edge or vertex");
    Study tiny(2, std::array{px::Triangle{{0, 0, 0}, {2, 0, 0}, {0, 0, 2}}});
    for (unsigned i = 0; i < 2; ++i) {
        tiny.slots[i].positionAge_0 = {-.00006f, 5, i ? -.00004f : .5f, 0};
        tiny.slots[i].velocityLife_0 = {0, -80, 0, 1};
        tiny.slots[i].priorSize_0 = {0, 0, 0, .0001f};
    }
    tiny.run();
    require(tiny.slots[0].velocityLife_0.x < 0 && tiny.slots[1].velocityLife_0.z < 0, "Thin edge and cap");
    std::cout << roots << " root families, impact and death generations, edge and vertex passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
