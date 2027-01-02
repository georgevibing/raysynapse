// SPDX-License-Identifier: MIT
#include "../../passes/particles.hpp"
#include "recorded.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu;
using test::Recorded;
namespace fx = raysynapse::device::particles;
using Batch = passes::particles::Batch<Recorded>;
using Work = Recorded::Recorder::Work;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void reject(std::string_view reason, auto test) {
    try {
        test();
    } catch (const std::invalid_argument& issue) {
        require(std::string_view(issue.what()).contains(reason), issue.what());
        return;
    }
    throw std::runtime_error("Expected a refusal: " + std::string(reason));
}

using Flow = fx::FlowField<int>; // The number of a buffer.
using Input = fx::BatchInput<int>;
constexpr fx::Triangle FLOOR{{-1, 0, -1}, {1, 0, -1}, {0, 0, 1}};
constexpr float DT = .125f;

struct Host {
    explicit Host(const passes::particles::Pool& pool)
        : batch(gpu, pool, [&](const rhi::KernelDesc& desc) { return gpu.kernel(desc); }) {}
    Recorded gpu;
    Batch batch;

    // As both adapters: one list, which counts once it was sent.
    std::vector<Work> send(auto&& record, bool lost = false) {
        Recorded::Recorder recorder(gpu);
        record(recorder);
        recorder.done();
        if (lost)
            gpu.abandon();
        else
            gpu.next(), batch.submitted();
        return std::move(recorder.work);
    }
    std::vector<Work> run(const Input& input = {}, bool lost = false) {
        if (!batch.prepare(input, [](const Flow&) { return 8u; }))
            return {};
        return send([&](auto& recorder) {
            batch.record(gpu, recorder, input.flow ? std::optional(Recorded::Source{.id = input.flow->buffer}) : std::nullopt);
            require(gpu.world->items.at(batch.counts.id).parts[0].state == rhi::State::arguments, "The draw cannot take its arguments");
        }, lost);
    }
    void load(std::span<const fx::Particle> records, bool lost = false) {
        require(batch.prepare(records), "Records had no slots");
        loaded = send([&](auto& recorder) { batch.load(gpu, recorder, records); }, lost);
    }
    std::vector<Work> loaded;
};
auto named(const std::vector<Work>& work, std::string_view kernel) {
    std::vector<const Work*> found;
    for (const auto& one : work)
        if (one.kernel == kernel)
            found.push_back(&one);
    return found;
}
fx::Frame constants(const Work& work) { return work.block<fx::Frame>(); }

// The programs, groups and constants of the schedule that particle-tests.cpp checks.
void order() {
    for (const bool contacts : {false, true})
        for (unsigned steps = 0; steps <= fx::MAX_STEPS; ++steps) {
            Host host({129, DT, 1, contacts, false});
            if (contacts)
                host.batch.interact(std::span(&FLOOR, 1), {}, .5f);
            require(host.run({.steps = 0}).empty() && !host.batch.ready(), "A pause before the first tick drew particles");
            host.run({.steps = 2});
            const auto waits = host.gpu.waits, made = int(host.gpu.alive());
            const auto work = host.run({.steps = steps});
            auto at = work.begin();
            const auto shape = host.batch.interacting() ? fx::Vec4{129, 1, 0, 1} : fx::Vec4{};
            fx::scheduleBatch(129, steps, contacts, [&](fx::BatchDispatch op) {
                require(at != work.end(), "A dispatch is missing");
                const auto frame = constants(*at);
                require(at->kernel == (op.interaction ? fx::interactionEntry : fx::entries[unsigned(op.command.pass)]) &&
                            at->groups == rhi::Groups{op.command.groups}, "Another program or number of groups");
                require(frame.control[0] == float(2 + op.step) * DT && (!contacts || frame.reserved[0] == shape), "Another tick or receiver");
                if (op.command.pass != fx::Kernel::indirect)
                    require(frame.stage[0] == float(op.command.digit), "Another digit");
                ++at;
            });
            require(at == work.end() && host.batch.tick() == 2 + steps && host.batch.ready(), "More work, or a wrong clock");
            require(host.gpu.waits == waits && host.gpu.alive() == made, "A steady batch waits or makes something");
        }
}

void flows() {
    Host host({64, DT, 1, false, false});
    const auto reads = [](const std::vector<Work>& work, int id) {
        return std::ranges::all_of(work, [&](const Work& one) { return one.kernel == "zero" || std::ranges::contains(one.reads, id); });
    };
    Input input{.flow = Flow{-1, {2, 2, 2}, {}, 1}};
    for (int i = 0; i < 4; ++i)
        for (const int flow : {-1, -2}) {
            input.flow->buffer = flow;
            require(reads(host.run(input), flow), "The programs read another flow");
        }
    require(!reads(host.run(), -2), "A run without a flow still reads one");
    const auto tick = host.batch.tick();
    input.flow->grid[2] = 3; // Twelve cells of eight.
    reject("flow", [&] { host.run(input); });
    reject("steps", [&] { host.run({.steps = 9}); });
    require(host.batch.tick() == tick && host.batch.ready() && !host.run().empty(), "A refused input changed the batch");

    // A run writes into the pool, so none of its buffers can be the flow.
    const Host contacts({64, DT, 1, true, false});
    const auto& own = contacts.batch;
    for (const int id : {own.particles.id, own.keys.id, own.counts.id, own.hits.id, own.rules.id})
        reject("alias", [&] { own.refuseOwn([&](const Recorded::Buffer& buffer) { return buffer.id == id; }); });
    own.refuseOwn([](const Recorded::Buffer& buffer) { return buffer.id == -1; });
}

// What a host edits goes with the next list, once.
void edits() {
    Host host({130, DT, 2, true, true});
    reject("install the triangle mesh first", [&] { host.batch.move({}, {}); });
    reject("Increase maxTriangles", [&] { host.batch.interact(std::array{FLOOR, FLOOR, FLOOR}, {}, 0); });
    {
        auto mesh = std::vector{FLOOR}; // Gone before the list.
        host.batch.interact(mesh, {}, .5f);
        mesh[0] = {};
    }
    const auto rules = [](const std::vector<Work>& work) { return named(work, "load"); };
    const auto mark = [](const std::vector<Work>& work, std::size_t step) { return constants(*named(work, fx::interactionEntry).at(step)).reserved[1][3]; };
    constexpr std::uint64_t first = fx::InteractionPlan::firstTriangle * sizeof(fx::Vec4);

    auto work = host.run({}, true);
    require(rules(work).size() == 1 && !host.batch.tick() && !host.batch.ready(), "A lost list counted");
    work = host.run();
    const auto known = fx::InteractionPlan::make(130, std::span(&FLOOR, 1), {}, .5f);
    const auto bytes = std::as_bytes(std::span(known.records));
    require(rules(work).size() == 1 && rules(work)[0]->pieces.size() == 1 && rules(work)[0]->pieces[0].at == 0 &&
                std::ranges::equal(rules(work)[0]->pieces[0].bytes, bytes), "The rules of a lost list did not go again");
    require(rules(host.run()).empty(), "The rules went twice");

    auto moved = FLOOR;
    moved.a[1] = moved.b[1] = moved.c[1] = 1;
    host.batch.move(std::span(&FLOOR, 1), std::span(&moved, 1));
    work = host.run({.steps = 0});
    require(rules(work).size() == 1 && rules(work)[0]->pieces[0].at == first, "A pose sends more than itself");
    work = host.run({.steps = 2}, true);
    require(rules(work).empty() && mark(work, 0) == 2 && mark(work, 1) == 1, "The first step after a pause moves");
    work = host.run({.steps = 2});
    require(mark(work, 0) == 2 && mark(work, 1) == 1, "A lost list took the move with it");
    require(mark(host.run(), 0) == 1, "One pair moved twice");

    // New rules after a pose, and the other way round, before any list.
    host.batch.interact(std::span(&FLOOR, 1), {}, 0);
    host.batch.move(std::span(&FLOOR, 1), std::span(&moved, 1));
    require(!host.batch.tick() && rules(host.run()).at(0)->pieces[0].at == 0, "A pose kept the new rules back");
    host.batch.move(std::span(&FLOOR, 1), std::span(&moved, 1));
    host.batch.reset();
    work = host.run();
    require(rules(work).at(0)->pieces[0].at == first && mark(work, 0) == 1, "A reset must drop the move and still send its last pose");

    host.batch.interact({}, {}, 0);
    work = host.run();
    require(rules(work).empty() && named(work, fx::interactionEntry).empty() && !host.batch.interacting() && host.batch.roots() == 130,
            "Contacts went on without rules");

    Host still({130, DT, 1, false, false});
    reject("particleInteract", [&] { still.batch.interact(std::span(&FLOOR, 1), {}, 0); });
    reject("Particle step", [] { Host({1, 0, 1, false, false}); });
    reject("Moving contacts require", [] { Host({1, DT, 1, false, true}); });
}

void records() {
    Host host({3, DT, 1, true, true});
    std::array<fx::Particle, 2> known{};
    for (auto& one : known)
        one.positionAge = {1, 2, 3, .5f}, one.velocityLife[3] = 2, one.priorSize[3] = .1f;
    reject("", [&] { host.load(std::vector<fx::Particle>(4)); });
    const auto check = [&](bool counters) {
        const auto pools = named(host.loaded, "load");
        require(pools.size() == (counters ? 2u : 1u) && pools[0]->pieces[0].bytes.size() == 3 * sizeof(fx::Particle), "Another upload");
        std::array<fx::Particle, 3> all;
        std::memcpy(all.data(), pools[0]->pieces[0].bytes.data(), sizeof(all));
        require(!std::memcmp(all.data(), known.data(), sizeof(known)) && all[2].positionAge == fx::Vec4{0, 0, 0, -1}, "Records or empty slots");
        if (counters)
            require(pools[1]->pieces[0].bytes == std::vector<std::byte>(3 * 32), "Old counters stay");
    };
    host.load(known, true);
    require(!host.batch.tick(), "Lost records counted");
    host.load(known);
    check(false);
    require(host.batch.tick() == 1 && !host.batch.ready(), "Records are tick 1, without an order");
    require(host.run({.steps = 0}).size() == 26 && host.batch.ready() && host.batch.tick() == 1, "A pause must sort them");
    host.load(known);
    require(!host.batch.ready(), "New records kept the order of the old ones");
    host.batch.interact(std::span(&FLOOR, 1), {}, 0);
    host.load(known);
    check(true);
    require(constants(*named(host.run(), fx::interactionEntry).at(0)).control[0] == 2 * DT, "The first step follows tick 1");
}

void memory() {
    Host empty({0, DT, 1, true, true});
    require(!empty.gpu.kernels && !empty.batch.prepare(std::span<const fx::Particle>{}) && empty.run().empty() && !empty.batch.tick(),
            "A pool without slots does something");
    // A constructor that finds no memory leaves none behind.
    for (int at = 1; at <= 6; ++at) {
        Recorded gpu;
        gpu.refuse = at;
        try {
            Batch batch(gpu, {64, DT, 1, true, true}, [&](const rhi::KernelDesc& desc) { return gpu.kernel(desc); });
            require(false, "Memory was not refused");
        } catch (const std::logic_error&) {
            throw;
        } catch (const std::exception&) {
        }
        require(!gpu.alive(), "A refused batch keeps memory");
    }
    Recorded gpu;
    {
        Batch batch(gpu, {64, DT, 1, true, true}, [&](const rhi::KernelDesc& desc) { return gpu.kernel(desc); });
        require(gpu.kernels == 7 && !gpu.places, "Six programs, one for contacts and no descriptors");
    }
    require(!gpu.alive(), "A batch keeps memory");
}
} // namespace

int main() try {
    order();
    flows();
    edits();
    records();
    memory();
    std::cout << "Particle batches passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
