// SPDX-License-Identifier: MIT
// Developer check. Run from the repository root, adding --write to refresh
// the two self-contained WebGPU modules after a schedule change, and the
// digests of what the particle code packs. The test of the browser module
// packs the same inputs, so keep the two generators below in step with it.
#include "../../raysynapse/device/particle-curve.hpp"
#include "../../raysynapse/device/particle-interactions.hpp"
#include "../../raysynapse/device/visibility.hpp"
#include <cstring>
#include <format>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>

namespace {
namespace particle = raysynapse::device::particles;
namespace visibility = raysynapse::gpu::visibility;

template<class Names>
void kernels(std::ostream& out, const Names& names) {
    out << "const kernels = [";
    for (size_t i = 0; i < names.size(); ++i)
        out << (i ? ", '" : "'") << names[i] << "'";
    out << "];\n";
}

// Two blocks distinguish per-block work from a single dispatch group. The
// order passes use snapshot offsets relative to the final simulation step.
std::string particles() {
    std::ostringstream out;
    kernels(out, particle::entries);
    out << "const interactionEntry = '" << particle::interactionEntry << "';\n"
        << "const frameBytes = " << sizeof(particle::Frame) << ", maxSteps = " << particle::MAX_STEPS
        << ", maxTicks = " << particle::MAX_TICKS << ", digits = " << particle::DIGITS << ", maxCount = " << particle::MAX_COUNT
        << ", block = " << particle::BLOCK << ";\n";
    constexpr unsigned count = particle::BLOCK + 1;
    const auto first = [](unsigned steps, bool contact) {
        size_t kernel = 0;
        particle::scheduleBatch(count, steps, contact, [&](particle::BatchDispatch op) {
            if (op.upload && !op.snapshot)
                kernel = op.interaction ? particle::entries.size() : unsigned(op.command.pass);
        });
        return kernel;
    };
    out << "// Paused and running. Minimum tick, consume motion, ordinary and interaction kernels.\n"
        << "const updates = [\n";
    for (unsigned steps = 0; steps <= 1; ++steps) {
        const auto update = particle::batchUpdate(count, 0, steps);
        out << "  [" << !update.tick << ", " << update.consumeMotion << ", " << first(steps, false)
            << ", " << first(steps, true) << "],\n";
    }
    out << "];\n"
        << "// Kernel, snapshot offset, single workgroup (otherwise one per block).\n"
        << "const orderPasses = [\n";
    unsigned column = 0;
    particle::scheduleBatch(count, 1, false, [&](particle::BatchDispatch op) {
        if (op.upload && !op.snapshot)
            return;
        out << (column ? " " : "  ") << "[" << unsigned(op.command.pass) << ", " << op.snapshot << ", "
            << (op.command.groups == 1) << "],";
        if (++column == 3) {
            out << '\n';
            column = 0;
        }
    });
    if (column)
        out << '\n';
    out << "];\n";
    return out.str();
}

std::string visibilityPasses() {
    std::ostringstream out;
    kernels(out, visibility::entries);
    out << "const blockLimit = " << visibility::MAX_BLOCKS << ", drawLimit = " << visibility::MAX_DRAWS
        << ", blockWords = " << visibility::WORDS << ", blockLanes = " << visibility::LANES << ";\n"
        << "// Kernel, one group per draw (otherwise one per active block).\n"
        << "const passes = [";
    bool first = true;
    visibility::schedule(2, 1, [&](visibility::Kernel op, unsigned groups) {
        out << (first ? "[" : ", [") << unsigned(op) << ", " << (groups == 1) << "]";
        first = false;
    });
    out << "];\n";
    return out.str();
}

// FNV-1a over the bytes that go to the graphics card.
template<class T>
std::string digest(std::span<const T> values) {
    std::uint32_t hash = 2166136261u;
    for (const auto byte : std::as_bytes(values))
        hash = (hash ^ std::to_integer<std::uint32_t>(byte)) * 16777619u;
    return std::format("{} bytes {:08x}", values.size_bytes(), hash);
}

// Sixteenths, so that every compiler reads the same numbers and adds them alike.
struct Numbers {
    std::uint32_t state;
    float next(int most) {
        state = state * 1103515245u + 12345u;
        return float(int(state >> 16) % (32 * most + 1) - 16 * most) / 16;
    }
    std::array<float, 3> point(int most) {
        const auto x = next(most), y = next(most);
        return {x, y, next(most)};
    }
    std::array<float, 3> width(int most) {
        auto p = point(most);
        for (auto& x : p)
            x = std::abs(x);
        return p;
    }
    std::vector<particle::Triangle> mesh(unsigned count) {
        std::vector<particle::Triangle> result(count);
        for (auto& [a, b, c] : result)
            a = point(40), b = point(40), c = point(40);
        return result;
    }
};

struct Flow {
    std::array<unsigned, 3> grid{3, 4, 5};
    std::array<float, 3> origin{.1f, .2f, .3f};
    float spacing = .7f;
};
struct Input {
    unsigned steps, seed, vertices;
    std::optional<unsigned> active;
    float rate;
    particle::PointSource source;
    particle::Motion motion;
    bool floorContact;
    std::optional<Flow> flow;
    std::array<float, 3> eye, forward;
    float nearDepth, farDepth;
};

particle::Vec4 four(std::array<float, 3> v, float w) {
    return {v[0], v[1], v[2], w};
}

// A pool of 1000 slots after one tick, with a moving receiver in every second case.
std::vector<particle::Frame> frames(unsigned test) {
    constexpr std::array<std::array<float, 3>, 3> views{{{2, 3, 6}, {-1, 2, -2}, {0, 0, 4}}};
    constexpr float dt = 1.f / 60;
    Numbers n{test + 1};
    particle::InteractionPlan plan;
    const bool contact = test % 2;
    if (contact)
        plan = particle::InteractionPlan::make(1000, n.mesh(test % 4 == 1 ? 4 : 200), {}, .3f);
    Input in{};
    in.steps = test % 9, in.seed = 7 * test, in.vertices = 3 + test, in.active = 900 + test, in.rate = .7f;
    in.source.centreRadius = four(n.point(5), .013f);
    in.source.spreadLifetime = four(n.width(2), 1.7f);
    in.source.launchDrag = four(n.point(9), .33f);
    in.source.velocityVariation = four(n.width(1), 0);
    in.source.style = four(n.point(1), .9f);
    in.motion.acceleration = n.point(20);
    if (test & 4)
        in.motion.windVelocity = n.point(3);
    if ((in.floorContact = test % 3 == 0))
        in.motion.floorHeight = n.next(2);
    in.motion.restitution = .45f, in.motion.flowGain = .6f;
    in.eye = n.point(30), in.forward = views[test % views.size()];
    in.nearDepth = .1f, in.farDepth = test & 2 ? 0 : 50.1f;
    if (test & 8)
        in.flow = Flow{};
    auto frame = particle::batchFrame(in, particle::BatchState{1000, 1, dt, contact, plan.shape, plan.friction, plan.nodes},
                                      [](const Flow&) { return 60u; });
    std::vector<particle::Frame> all;
    particle::scheduleBatch(1000, in.steps, contact, [&](particle::BatchDispatch op) {
        if (!op.upload)
            return;
        particle::setSnapshot(frame, op, 1, dt, contact, true);
        all.push_back(frame);
    });
    return all;
}

std::string packed() {
    std::ostringstream out;
    const auto line = [&](std::string_view name, unsigned test, const std::string& bytes) {
        out << (out.tellp() ? ",\n" : "{\n") << "  \"" << name << ' ' << test << "\": \"" << bytes << '"';
    };
    // On both sides of the smallest mesh with a tree.
    for (const unsigned count : {1u, 128u, 129u, 1000u}) {
        Numbers n{count};
        const std::array chain{particle::Child{.trigger = particle::Trigger::impact, .count = 3, .seed = 9, .velocity = {.1f, 2, .3f},
                                               .variation = {.5f, .1f, 0}, .radius = .07f, .lifetime = .9f, .style = {.1f, .2f, .3f, 1},
                                               .minImpactSpeed = .4f},
                               particle::Child{.trigger = particle::Trigger::death, .count = 2}};
        auto plan = particle::InteractionPlan::make(1000, n.mesh(count), chain, .3f);
        line("plan", count, digest(std::span<const particle::Vec4>(plan.records)));
        const auto before = n.mesh(count), after = n.mesh(count);
        plan.updatePoses(before, after);
        line("poses", count, digest(std::span<const particle::Vec4>(plan.records).subspan(particle::InteractionPlan::firstTriangle)));
    }
    for (unsigned test = 0; test < 18; ++test)
        line("frames", test, digest(std::span<const particle::Frame>(frames(test))));
    using Key = raysynapse::render::fx::LifetimeKey;
    const std::array keys{Key{.1f, .3f, {.1f, .2f, .3f, .4f}}, Key{.7f, 2, {1, 5, 9, 1}}};
    for (unsigned count = 0; count <= keys.size(); ++count) {
        const auto curve = particle::packParticleCurve(std::span(keys).first(count));
        line("curve", count, digest(std::span(&curve, 1)));
    }
    out << "\n}\n";
    return out.str();
}

// The whole file belongs to this program.
void record(const std::string& path, const std::string& text, bool write) {
    std::ifstream input(path);
    if (input && std::string(std::istreambuf_iterator<char>{input}, {}) == text)
        return;
    if (!write)
        throw std::runtime_error("Stale digests in " + path + ". Rerun with --write and change the browser module as well");
    input.close();
    std::ofstream output(path, std::ios::binary);
    output << text;
    output.close();
    if (!output)
        throw std::runtime_error("Could not update " + path);
}

void verify(const std::string& module, const std::string& table, bool write) {
    const auto path = "raysynapse/device/webgpu/" + module + ".mjs";
    std::ifstream input(path);
    if (!input)
        throw std::runtime_error("Run from the renderer root. Missing " + path);
    std::string source(std::istreambuf_iterator<char>{input}, {});
    input.close();
    constexpr std::string_view begin = "// Generated by tools/particle-batch/schedules.cpp\n";
    const auto marker = source.find(begin);
    const auto end = source.find("// End generated schedule\n");
    if (marker == std::string::npos || end == std::string::npos || end < marker + begin.size())
        throw std::runtime_error("Missing dispatch table boundaries in " + path);
    const auto start = marker + begin.size();
    if (source.compare(start, end - start, table) == 0)
        return;
    if (!write)
        throw std::runtime_error("Stale schedule in " + path + ". Rerun with --write");
    source.replace(start, end - start, table);
    std::ofstream output(path, std::ios::binary);
    output << source;
    output.close();
    if (!output)
        throw std::runtime_error("Could not update " + path);
}
} // namespace

int main(int argc, char** argv) try {
    const bool write = argc == 2 && std::string_view(argv[1]) == "--write";
    if (argc != 1 && !write)
        throw std::invalid_argument("Usage: schedules [--write]");
    verify("particles", particles(), write);
    verify("visibility", visibilityPasses(), write);
    record("tools/particle-batch/packed.json", packed(), write);
    std::cout << "WebGPU particle and visibility tables match their native schedules, and the digests what C++ packs.\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
