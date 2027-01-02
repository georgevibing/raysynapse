// SPDX-License-Identifier: MIT
#include "../../particles.hpp"
#include "../../visibility.hpp"
#include <iostream>
#include <optional>

namespace {
namespace fx = raysynapse::device::particles;
namespace vis = raysynapse::gpu::visibility;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Call> void reject(Call call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Expected a particle or visibility refusal");
}

void batch(unsigned steps, bool interactions) {
    using enum fx::Kernel;
    constexpr std::array radix{histogram, prefix, scatter};
    const auto count = steps ? steps : 1;
    unsigned n = 0, uploads = 0;
    std::array<fx::Frame, 15> snapshots{};
    fx::scheduleBatch(129, steps, interactions, [&](fx::BatchDispatch op) {
        const bool update = n < count;
        const auto sorted = update ? 0 : n - count;
        const auto digit = sorted < 24 ? sorted / 3 : 0;
        const auto pass = update ? (steps ? step : keys) : sorted == 24 ? indirect : radix[sorted % 3];
        const auto tick = update && steps ? n + 1 : steps;
        const auto groups = (pass == prefix || pass == indirect) ? 1u : 2u;
        require(op.command.pass == pass && op.command.groups == groups && op.command.digit == digit,
                "Unexpected particle dispatch");
        require(op.interaction == (interactions && pass == step), "Only simulation consumes interactions");
        require(op.snapshot == (update ? n : count - 1 + digit) && op.step == tick, "Wrong constant slot");
        auto& frame = snapshots.at(op.snapshot);
        if (op.upload) {
            require(op.snapshot == uploads++, "Overwritten constant slot");
            fx::setSnapshot(frame, op, 6, .125f, true, true);
        }
        require(frame.control[0] == float(6 + tick) / 8 && frame.stage[0] == float(digit),
                "A pass read the wrong clock or radix digit");
        if (update)
            require(frame.reserved[1][3] == (tick == 1 ? 2 : 1), "Pending pose consumed out of order");
        ++n;
    });
    require(n == count + 25 && uploads == count + 7, "Wrong particle pass or upload count");
}

void schedules() {
    unsigned tick = 0;
    bool sorted = false, pending = true;
    require(!fx::batchUpdate(0, 0, 2).tick && !fx::batchUpdate(3, 0, 0).tick, "Idle pool advanced");
    const auto first = fx::batchUpdate(3, tick, 8);
    require(first.tick == 8 && first.consumeMotion, "Missing planned motion");
    first.accepted(tick, pending, sorted);
    require(tick == 8 && sorted && !pending, "Accepted batch missed its clock or motion");
    pending = true;
    sorted = false;
    fx::batchUpdate(3, tick, 0).accepted(tick, pending, sorted);
    require(tick == 8 && sorted && pending, "Rekey consumed a collider pose");
    require(fx::batchUpdate(1, fx::MAX_TICKS - 1, 1).tick == fx::MAX_TICKS, "Last legal tick refused");
    reject([&] { fx::batchUpdate(1, fx::MAX_TICKS, 1); });
    reject([&] { fx::batchUpdate(0, 0, 9); });
    for (unsigned steps = 0; steps <= 8; ++steps) {
        batch(steps, false);
        batch(steps, true);
    }
    unsigned calls = 0;
    const auto count = [&](auto) { ++calls; };
    fx::scheduleBatch(0, 1, false, count);
    reject([&] { fx::scheduleBatch(129, 9, false, count); });
    reject([&] { fx::scheduleBatch(65537, 1, true, count); });
    fx::schedule(129, false, false, count);
    require(!calls, "Rejected or idle batch dispatched");
    // A caller of the low-level sorted schedule can still clear an indirect
    // count for an empty pool. A resident batch skips that submission entirely.
    fx::schedule(0, true, true, [&](fx::Dispatch op) {
        require(op.pass == fx::Kernel::indirect && op.groups == 1, "Empty low-level sort");
        ++calls;
    });
    fx::schedule(65536, true, false, [&](fx::Dispatch op) {
        require(op.pass == fx::Kernel::step && op.groups == 512, "Unsorted update");
        ++calls;
    });
    require(calls == 2, "Unexpected low-level dispatch count");
    const auto sizes = fx::layout(129, true);
    require(sizes.groups == 2 && sizes.keyBytes == 2320 && sizes.particleBytes == 8256 &&
                sizes.argumentBytes == 16, "Partial block storage");
}

struct Field {
    std::array<unsigned, 3> grid{2, 2, 2};
    std::array<float, 3> origin{1, 2, 3};
    float spacing = .5f;
};

struct Input {
    unsigned steps = 1, seed = 42, vertices = 6;
    std::optional<unsigned> active = 63;
    float rate = 4, nearDepth = .125f, farDepth = 100;
    fx::PointSource source;
    fx::Motion motion;
    bool floorContact = true;
    std::optional<Field> flow{Field{}};
    std::array<float, 3> eye{1, 2, 4}, forward{0, 0, 2};
};

void packing() {
    static_assert(sizeof(fx::Frame) == 320 && offsetof(fx::Frame, stage) == 304);
    fx::BatchState state{129, 1, .125f, true, {63, 2, 0, 0}, .5f, 9};
    Input input;
    input.motion.windVelocity = {3, 5, 7};
    unsigned cells = 8;
    const auto pack = [&] { return fx::batchFrame(input, state, [&](const Field&) { return cells; }); };
    const auto frame = pack();
    require(frame.grid == fx::Vec4{2, 2, 2, .5f} && frame.origin == fx::Vec4{1, 2, 3, .125f} &&
                frame.setup == fx::Vec4{129, 63, 0, 9} && frame.control == fx::Vec4{1.f / 60, 4, 3, 42} &&
                frame.view == fx::Vec4{0, 0, 1, 4} && frame.stage == fx::Vec4{0, .125f, 100, 6},
            "Particle flow, camera or controls packed incorrectly");
    require(frame.reserved[0] == state.shape && frame.reserved[1] == fx::Vec4{.5f, 1, 9, 0},
            "Interactions lost receiver information");
    cells = 7;
    reject(pack);
    cells = 8;
    input.flow->origin[0] = std::numeric_limits<float>::infinity();
    reject(pack);
    input.flow->origin[0] = 0;
    input.flow->spacing = 0;
    reject(pack);
    input.flow.reset();
    input.eye[1] = std::numeric_limits<float>::quiet_NaN();
    reject(pack);
    input.eye[1] = 0;
    input.forward = {};
    reject(pack);
    input.forward[0] = 1;
    state.interacting = false;
    state.tick = 1u << 22;
    reject(pack);
    input.steps = 0;
    require(pack().setup == fx::Vec4{129, 63, 0, 12}, "Camera-only update must still pack the floor");

    std::array<fx::Particle, 2> records{};
    records[0].positionAge[3] = records[1].positionAge[3] = -1;
    fx::validateRecords(records, 2);
    reject([&] { fx::validateRecords(records, 1); });
    records[0].positionAge[3] = 0;
    reject([&] { fx::validateRecords(records, 2); });
}

void visibility() {
    using enum vis::Kernel;
    constexpr std::array passes{classify, prefix, scatter};
    unsigned n = 0;
    for (unsigned blocks : {2u, 0u, 32768u}) {
        vis::schedule(blocks, 3, [&](vis::Kernel pass, unsigned groups) {
            require(pass == (blocks ? passes.at(n) : prefix) && groups == (pass == prefix ? 3 : blocks),
                    "Visibility order or bounds");
            ++n;
        });
        require(n == (blocks ? 3u : 1u), "Missing visibility pass");
        n = 0;
    }
    const auto count = [&](auto, auto) { ++n; };
    reject([&] { vis::schedule(32769, 3, count); });
    reject([&] { vis::schedule(1, 0, count); });
    reject([&] { vis::schedule(1, 4097, count); });
    require(!n, "Invalid visibility work dispatched");
}
} // namespace

int main() try {
    schedules();
    packing();
    visibility();
    std::cout << "Particle and visibility schedules passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
