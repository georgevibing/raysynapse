// Slang 2026.24 CPU translation of the actual hot kernel. Keep generated files local.
#include <raysynapse/device/particle-interactions.hpp>
#include "receiver.hpp"
#include <bit>
#include <iostream>
#include <vector>
#include "interaction-cpu.hpp"

namespace px = raysynapse::device::particles;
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

    Study(unsigned count, std::span<const px::Triangle> mesh, std::span<const px::Child> chain = {},
          std::span<const px::Triangle> before = {})
        : plan(px::InteractionPlan::make(count, mesh, chain, .5f)), slots(count), keys(count),
          history(before.empty() ? count : 2 * count) {
        if (!before.empty())
            plan.updatePoses(before, mesh);
        for (auto& p : slots)
            p.positionAge_0.w = -1;
    }
    px::Vec4 report(unsigned i) const { return std::bit_cast<px::Vec4>(history.at(slots.size() + i)); }
    void run(float restitution = .5f) {
        auto n = static_cast<unsigned>(slots.size());
        px::Frame f;
        px::configure(f, n, n);
        f.origin[3] = .125f;
        f.control[0] = ++clock * .125f;
        f.options[3] = restitution;
        if (history.size() > n)
            f.reserved[1][3] = 2;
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
                           {history.data(), history.size()}};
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

// Start from an exact prescribed contact, then construct the incoming
// trajectory. The triangle's normal and both of its edges change during flight.
void shear() {
    const std::array finish{px::Triangle{{-1, 0, -1.5f}, {2.5f, 1, -1}, {.2f, .25f, 3}}};
    Study study(128, finish, {}, fixture::start);
    using XYZ = std::array<double, 3>;
    XYZ drift{};
    auto a = fixture::start[0], b = finish[0];
    for (unsigned i = 0; i < 128; ++i) {
        double t = (i + 1) / 129.;
        XYZ x{}, y{}, point{}, n{};
        for (int j = 0; j < 3; j++) {
            drift[j] = .25 * (b.a[j] - a.a[j]) + .375 * (b.b[j] - a.b[j]) + .375 * (b.c[j] - a.c[j]);
            auto A = std::lerp(double(a.a[j]), double(b.a[j]), t);
            auto B = std::lerp(double(a.b[j]), double(b.b[j]), t);
            auto C = std::lerp(double(a.c[j]), double(b.c[j]), t);
            x[j] = C - A;
            y[j] = B - A;
            point[j] = .25 * A + .375 * B + .375 * C;
        }
        for (int j = 0; j < 3; j++)
            n[j] = x[(j + 1) % 3] * y[(j + 2) % 3] - x[(j + 2) % 3] * y[(j + 1) % 3];
        double len = std::hypot(n[0], n[1], n[2]);
        auto p = fixture::drop(0, 0, 0, .001f);
        for (int j = 0; j < 3; ++j) {
            double move = drift[j] - 5 * n[j] / len;
            p.positionAge[j] = float(point[j] + .001 * n[j] / len - t * move);
            p.velocityLife[j] = float(8 * move);
        }
        study.slots[i] = std::bit_cast<Particle_0>(p);
    }
    study.run();
    for (unsigned i = 0; i < 128; ++i) {
        auto h = study.report(i);
        require(study.history[i].y == 1 && std::abs(h[0] - (i + 1) / 129.) < 1e-5, "Shearing face time");
        for (int j = 0; j < 3; ++j)
            require(std::abs(h[j + 1] - drift[j] * 8) < 1e-4, "Shearing contact velocity");
    }
}

void motion() {
    Study lift(2, fixture::lift, fixture::burst, fixture::start);
    lift.slots[0] = std::bit_cast<Particle_0>(fixture::drop(0, 0, 0));
    lift.run();
    require(lift.report(0) == px::Vec4{.4375f, 2, 16, 0} && lift.history[0].y == 1 &&
                lift.slots[0].positionAge_0.x == .0703125f && lift.slots[0].positionAge_0.y == 1.6875f &&
                lift.slots[0].velocityLife_0.x == 1 && lift.slots[0].velocityLife_0.y == 24 &&
                lift.slots[1].positionAge_0.x == .140625f && lift.slots[1].positionAge_0.y == 1.0625f,
            "Moving frame, friction or birth at final pose");

    Study bend(1, fixture::bend, {}, fixture::start);
    bend.slots[0] = std::bit_cast<Particle_0>(fixture::drop(0, 0, 0, .01f));
    bend.run();
    auto hit = bend.report(0);
    require(std::abs(hit[0] - .329955f) < 1e-5 && std::abs(hit[2] - 24.00651f) < 1e-4 &&
                bend.slots[0].velocityLife_0.z < 0,
            "Bent face");
    Study ambiguous(1, fixture::bend, {}, fixture::start);
    ambiguous.slots[0] = std::bit_cast<Particle_0>(fixture::drop(0, -1, 0));
    ambiguous.run();
    require(ambiguous.report(0)[0] == -2 && ambiguous.history[0].y == 0 &&
                ambiguous.slots[0].positionAge_0.y == -1,
            "Indeterminate contact invented a bounce");
    const auto saved = ambiguous.plan.records;
    auto bad = fixture::bend;
    bad[0].c = bad[0].b;
    bool rejected = false;
    try {
        ambiguous.plan.updatePoses(fixture::start, bad);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected && saved == ambiguous.plan.records, "Invalid pose replaced active receiver");
    Study rim(3, fixture::edgeB, {}, fixture::edgeA);
    for (unsigned i = 0; i < 3; i++)
        rim.slots[i] = std::bit_cast<Particle_0>(fixture::rim[i]);
    rim.run();
    require(std::abs(rim.report(0)[0] - .49f) < 1e-5 && std::abs(rim.report(1)[0] - .4925f) < 1e-5 &&
                rim.report(2)[0] == -1 && !rim.history[2].y,
            "Edge, corner, narrow miss");
    Study corridor(1, fixture::rising, {}, fixture::walls);
    corridor.slots[0] = std::bit_cast<Particle_0>(fixture::drop(0, .5f, 0, .1f, 20.8f));
    corridor.run(1);
    require(corridor.history[0].y == 2 && std::abs(corridor.report(0)[0] - .25f) < 1e-5 &&
                std::abs(corridor.slots[0].positionAge_0.y - 1.5f) < 1e-5,
            "Moving corridor");
    Study tree(257, fixture::translated(1), {}, fixture::translated(-1));
    for (unsigned i = 0; i < 257; i++)
        tree.slots[i] = std::bit_cast<Particle_0>(fixture::drop(float(i * 4) + .5f, 0, .5f));
    tree.run();
    for (unsigned i = 0; i < 257; i++)
        require(tree.history[i].y == 1 && tree.report(i) == px::Vec4{.4375f, 0, 16, 0},
                "Swept node bounds or pose correspondence");
    shear();
    std::cout << "Moving frame, births, two bounces, 257 swept leaves and 128 shearing hits passed\n";
}

int main() try {
    motion();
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
