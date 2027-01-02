// SPDX-License-Identifier: MIT
#include "../../passes/rays.hpp"
#include "../../transport.hpp"
#include <cmath>
#include <glm/ext/matrix_transform.hpp>
#include <iostream>
#include <string_view>

namespace {
using namespace raysynapse::gpu;
namespace rays = passes::rays;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Error, class F>
void refuse(F fn, std::string_view expected = {}) {
    try {
        fn();
    } catch (const Error& e) {
        require(expected.empty() || e.what() == expected, "Ray work refused for the wrong reason");
        return;
    }
    throw std::runtime_error("Invalid ray work accepted");
}

void transport() {
    using enum rays::Route;
    for (bool supported : {false, true}) {
        require(rays::select(Tracing::raster, supported) == raster, "Raster changed on capable hardware");
        require(rays::select(Tracing::automatic, supported) == (supported ? queries : raster), "Automatic route");
        require(rays::select(Tracing::required, supported) == (supported ? queries : refused), "Required route");
    }
    for (const char* reason : {"Missing query programs", "Adapter lacks inline queries"}) {
        require(!rays::transport(Tracing::automatic, reason), "Automatic route ignored missing queries");
        refuse<std::runtime_error>([&] { (void)rays::transport(Tracing::required, reason); }, reason);
        require(!rays::transport(Tracing::automatic, reason) && rays::transport(Tracing::required, nullptr),
                "Required refusal prevented fallback or recovery");
    }

    Quality q{.tracing = Tracing::required, .photometric = true};
    refuse<std::invalid_argument>([&] { rays::browser(q.tracing); }, "Inline ray queries are unavailable on WebGPU");
    require(!q.shadowPages, "Rejected request changed the camera");
    q.tracing = Tracing::automatic;
    rays::browser(q.tracing);
    detail::resolveShadowFallback(q, false);
    require(q.shadowPages == 48 && q.pageSize == 256, "Automatic browser fallback lost local-light pages");
    Quality motion{.tracing = Tracing::automatic, .photometric = true, .differentialMotion = true};
    rays::browser(motion.tracing);
    detail::resolveShadowFallback(motion, false);
    require(!motion.shadowPages, "Motion-only fallback reserved shadow pages");
}

// A scene of a million triangles loads while another process uses most of the video memory, on every native API.
void memory() {
    constexpr std::uint64_t GB = 1ull << 30, triangles = 1'000'000;
    const auto need = rays::coming(triangles, triangles);
    require(need == 64 * triangles + 160 * rays::triangleBudget && !rays::coming(0, 0), "Bytes of missing trees");
    require(rays::Card{.free = 2 * need}.room(need) && !rays::Card{.free = 2 * need - 1}.room(need), "Trees take at most half of what is free");
    require(!rays::Card{.free = 0}.room(need) && rays::Card{.free = 0}.room(0), "A full card has no room for new trees");
    // 11 of 12 GB are in use. What the whole card has does not count when the driver says what is free.
    require(!rays::Card{.free = GB / 4, .all = 12 * GB}.room(need) && rays::Card{.free = GB, .all = GB / 8}.room(need),
            "The free memory decides, and not the size of the card");
    // Histories and mirrors can leave less than half. A scene that fits in the rest fits to the end as well.
    require(rays::Card{.free = 4 * need, .spare = need}.room(need) && !rays::Card{.free = 4 * need, .spare = need - 1}.room(need),
            "Trees took the memory of other optional parts");
    for (std::uint64_t left = 5 * triangles, spare = rays::coming(left, left); left; left -= rays::triangleBudget, spare -= 64 * rays::triangleBudget)
        require(rays::Card{.free = 12 * GB, .spare = spare}.room(rays::coming(left, left)), "A scene beside other parts stopped in the middle of its trees");
    // A driver that reports no budget.
    require(rays::Card{.all = 2 * need}.room(need) && !rays::Card{.all = 2 * need, .held = 1}.room(need) &&
                !rays::Card{.all = 2 * need, .held = 3 * need}.room(0), "Otherwise half of the card is for all trees together");
    require(rays::Card{}.room(UINT64_MAX), "Without any answer the allocation itself has to tell");

    // What fits at first fits to the end, also where a finished triangle keeps twice as much.
    for (std::uint64_t kept : {64, 128}) {
        std::uint64_t left = 5 * triangles, free = 2 * rays::coming(left, left);
        for (; left; left -= rays::triangleBudget) {
            require(rays::Card{.free = free}.room(rays::coming(left, left)), "A scene stopped in the middle of its trees");
            free -= (std::min)(free, kept * rays::triangleBudget);
        }
    }
}

void hierarchy() {
    require(rays::admit(0, 700'000) && !rays::admit(700'000, 1) &&
                rays::admit(250'000, 250'000) && !rays::admit(250'000, 250'001), "Incremental work bound");
    const std::vector<std::uint64_t> old{7, 9}, moved{7, 10}, none{};
    require(!rays::rebuild(false, old, old) && rays::rebuild(true, old, old), "Refit needs top-level build");
    require(rays::rebuild(false, moved, old) && rays::rebuild(false, none, old) &&
                !rays::rebuild(false, none, none), "Instance changes or empty scene");
    refuse<std::invalid_argument>([] { (void)rays::Scratch(0); });
    refuse<std::invalid_argument>([] { (void)rays::Scratch(33); });
    rays::Scratch space(256);
    require(space.place(13) == 0 && space.place(70) == 256 && space.peak() == 326, "Concurrent builds overlap");
    require(space.place(128, true) == 0 && space.peak() == 326, "Top-level scratch peak");
    refuse<std::logic_error>([&] { (void)space.place(12); });
    rays::Scratch large(64);
    require(large.place(12) == 0 && !large.place(UINT64_MAX) && large.peak() == 12, "Scratch overflow mutated plan");
    require(large.place(1024, true) == 0 && large.peak() == 1024, "Larger top-level peak");
}

void builds() {
    using rays::Builds;
    using rays::Dependency;
    using rays::Reader;

    glm::mat4 world(1);
    world[3] = {42, 3, -7, 1};
    world[1][2] = .25f;
    float matrix[3][4]{};
    const bool changed = rays::transform(matrix, world);
    require(changed && matrix[0][3] == 42 && matrix[1][3] == 3 && matrix[2][3] == -7 &&
                matrix[2][1] == .25f && matrix[1][2] == 0, "Ray instance translation or transpose");
    require(rays::transform(matrix, world, changed) && !rays::transform(matrix, world),
            "An upload retry must retain its pending change until accepted");
    require(rays::transform(matrix, glm::mat4(1)) && matrix[0][3] == 0 && matrix[2][2] == 1,
            "Hidden instance did not reset its transform");

    require(rays::bind(0x1001, 127, 64, 64) == 0x1040, "Absolute scratch alignment");
    refuse<std::invalid_argument>([] { (void)rays::bind(0x1001, 126, 64, 64); });
    refuse<std::invalid_argument>([] { (void)rays::bind(0x1000, 64, 0, 16); });
    refuse<std::invalid_argument>([] { (void)rays::bind(UINT64_MAX - 8, 64, 1, 16); });
    refuse<std::invalid_argument>([] { (void)rays::bind(0, 64, 32, 16); });
    refuse<std::invalid_argument>([] { (void)rays::bind(16, 64, 32, 12); });
    refuse<std::invalid_argument>([] { (void)Builds(2, true, Reader::none); });
    refuse<std::invalid_argument>([] { (void)Builds(2, true, Reader(255)); });
    if constexpr (sizeof(std::size_t) > 4)
        refuse<std::invalid_argument>([] { (void)Builds(std::size_t(UINT32_MAX) + 1, false, Reader::compute); });

    enum Event { prior, meshes, join, scene, visible };
    std::vector<Event> log;
    const auto run = [&](const Builds& batch, Reader expected, bool interrupt = false) {
        log.clear();
        const auto order = [&](Dependency step, Reader reader) {
            require(reader == expected, "Wrong query stage");
            switch (step) {
            case Dependency::previousUse: log.push_back(prior); break;
            case Dependency::meshesToScene: log.push_back(join); break;
            case Dependency::sceneToQueries: log.push_back(visible); break;
            }
        };
        batch.record(order, [&](unsigned count) {
            require(count == 2, "Top level included in concurrent mesh batch");
            log.push_back(meshes);
        }, [&] {
            if (interrupt)
                throw std::runtime_error("Abandoned TLAS");
            log.push_back(scene);
        });
    };
    const Builds warm(2, false, Reader::none);
    run(warm, Reader::none);
    require(warm.pending() && warm.size() == 2 && !warm.rebuildsScene() && log == std::vector{prior, meshes},
            "Incremental work exposed incomplete trees");
    for (auto reader : {Reader::compute, Reader::fragment, Reader::anyShader}) {
        run(Builds(0, false, reader), reader);
        require(log.empty(), "Unchanged queryable hierarchy emitted writes");
        run(Builds(0, true, reader), reader);
        require(log == std::vector{prior, scene, visible}, "Instance-only change");
        const Builds refit(2, false, reader);
        require(refit.size() == 3 && refit.rebuildsScene(), "Refit needs one top-level build");
        log.clear();
        refuse<std::runtime_error>([&] {
            refit.record([](Dependency, Reader) { throw std::runtime_error("Previous use still pending"); },
                         [&](unsigned) { log.push_back(meshes); }, [&] { log.push_back(scene); });
        });
        require(log.empty(), "Refusal before recording emitted partial work");
        refuse<std::runtime_error>([&] { run(refit, reader, true); });
        require(log == std::vector{prior, meshes, join}, "Abandoned scene became queryable");
        run(refit, reader);
        require(log == std::vector{prior, meshes, join, scene, visible}, "Refit retry omitted a dependency");
    }
}

void shadows() {
    const auto off = rays::shadows(false, "not reserved", false, 0);
    require(!off.drawn && off.reason.empty() && !rays::contact(false, off), "Off result");
    const auto unavailable = rays::shadows(true, "Adapter lacks inline queries", true, 3);
    require(!unavailable.drawn && !unavailable.lamps && unavailable.reason == "Adapter lacks inline queries" &&
                rays::contact(true, unavailable), "Missing queries must leave contact shadows active");
    const auto pending = rays::shadows(true, rays::building, true, 0);
    require(!pending.drawn && pending.reason == rays::building && rays::contact(true, pending), "Pending tree fallback");
    const auto hidden = rays::shadows(true, {}, false, 0);
    require(!hidden.drawn && hidden.reason == rays::noLight && rays::contact(true, hidden),
            "No visible lamp must leave the contact pass available");
    for (auto active : {rays::shadows(true, {}, true, 0), rays::shadows(true, {}, false, 3)})
        require(active.drawn && active.reason.empty() && !rays::contact(true, active), "Two writers to packed masks");

    constexpr auto pixels = 257 * 129;
    for (auto samples : {1u, 4u}) {
        const auto batch = rays::layout(257, 129, samples, 2048, 12 * pixels);
        require(batch && batch->coverage == rhi::ByteRange{2048, 8 * pixels} && batch->scratch == 12 * pixels,
                "Shadow sample allocation");
        const auto end = batch->coverage.offset + batch->coverage.size;
        batch->check(samples, batch->scratch, end);
        refuse<std::invalid_argument>([&] { batch->check(samples, batch->scratch - 1, end); });
        refuse<std::invalid_argument>([&] { batch->check(samples, batch->scratch, end - 1); });
        refuse<std::invalid_argument>([&] { batch->check(samples == 1 ? 4 : 1, batch->scratch, end); });
        for (auto cuts : {false, true}) {
            const std::array<std::string_view, 4> names{
                samples == 4 ? "ray-depth4" : "ray-depth",
                cuts ? "ray-first-cut" : "ray-first", cuts ? "ray-edge-cut" : "ray-edge", "ray-smooth"};
            unsigned count = 0;
            batch->record(cuts, [&](rays::Step step, rhi::Extent groups) {
                require(groups == rhi::Extent{33, 17} && count < names.size(), "Expected ceil-divided render extent");
                require(rays::program(step.kernel, batch->samples, step.cutouts) == names[count],
                        "Wrong program, order or occurrence");
                require(step.final() == (count == 3), "Visibility before query filtering finished");
                ++count;
            });
            require(count == names.size(), "Missing shadow work");
        }
    }
    require(!rays::layout(0, 1, 1, 0, UINT64_MAX) && !rays::layout(8, 8, 2, 0, UINT64_MAX) &&
                !rays::layout(8, 8, 1, 1, UINT64_MAX) && !rays::layout(UINT32_MAX, 8, 1, 0, UINT64_MAX),
            "Invalid extent, format or placement");
    require(!rays::layout(257, 129, 1, 0, 12 * pixels - 1) &&
                !rays::layout(257, 129, 1, 4 * pixels + 4, 12 * pixels) &&
                !rays::layout(257, 129, 1, UINT64_MAX - 3, UINT64_MAX), "Unaddressable work or light tail");
}

void casters() {
    using rays::Holder;
    raysynapse::render::Material material;
    raysynapse::render::Instance placed;
    placed.world = glm::mat4(1), placed.base = glm::vec4(1), placed.surface = {};
    const auto is = [&](Holder holder, bool cut, bool mirrored, rays::CasterFacts facts = {}) {
        const auto c = rays::caster(material, placed, facts);
        return c.holder == holder && c.cut == cut && c.mirrored == mirrored;
    };
    require(is(Holder::rays, false, false), "A solid stock caster left the rays");
    // A draw without volume has no inverse. Its shadow stays in the maps on every API.
    placed.world[1] = {};
    require(is(Holder::maps, false, false), "Rays took a flat transform");
    for (float bad : {INFINITY, NAN}) {
        placed.world = glm::mat4(1), placed.world[0][0] = bad;
        require(is(Holder::maps, false, false), "Rays took a transform that is not finite");
    }
    placed.world = glm::scale(glm::mat4(1), glm::vec3(-1, 1, 1));
    require(is(Holder::rays, false, true), "A mirrored caster kept the order of its corners");
    placed.world = glm::mat4(1);
    require(is(Holder::rays, false, false), "A repaired transform stayed in the maps");

    material.cutoff = placed.surface.w = .5f;
    require(is(Holder::rays, true, false), "A cutout lost its alpha test");
    placed.base.a = .5f;
    require(is(Holder::rays, true, false), "A cutout that can still pass was dropped");
    placed.base.a = .25f;
    require(is(Holder::none, false, false) && is(Holder::none, false, false, {.streamed = true}), "A cutout that nobody sees casts");
    placed.world[1] = {};
    require(is(Holder::none, false, false), "A flat cutout that nobody sees woke the maps");
    placed.world = glm::mat4(1), placed.base.a = 1;
    material.cutoff = placed.surface.w = 0;

    material.lobes.transmission = 1;
    require(is(Holder::none, false, false, {.lobes = true}) && is(Holder::rays, false, false), "Clear glass casts");
    placed.surface.y = 1;
    require(is(Holder::rays, false, false, {.lobes = true}), "Metal lost its shadow to transmission");
    placed.surface.y = 0;
    material.shader = 0; // A host shader shades its own glass.
    require(is(Holder::rays, false, false, {.lobes = true, .solid = true}), "A solid host shader left the rays");
    require(is(Holder::maps, false, false), "Rays drew a host shader that moves or cuts its surface");
    material.cutoff = placed.surface.w = .5f, placed.base.a = .25f;
    require(is(Holder::maps, false, false, {.solid = true}), "Rays judged the holes of a host shader");
    material = {}, placed.base.a = 1, placed.surface.w = 0;
    require(is(Holder::maps, false, false, {.streamed = true}), "Rays took a mesh that is still coming in");
}
} // namespace

// One reason for each need, from the first need to the last. A later one never hides an earlier one.
void reasons() {
    require(rays::obstacle({}).empty(), "A view with everything has a reason not to trace");
    struct Row {
        bool rays::Needs::* need;
        std::string_view reason;
    };
    const std::array rows{Row{&rays::Needs::device, rays::noDevice},   Row{&rays::Needs::pages, rays::noPages},
                          Row{&rays::Needs::program, rays::noProgram}, Row{&rays::Needs::light, rays::noLight},
                          Row{&rays::Needs::memory, rays::noMemory},   Row{&rays::Needs::binding, rays::noBinding},
                          Row{&rays::Needs::caster, rays::noCaster},   Row{&rays::Needs::built, rays::building}};
    for (std::size_t i = 0; i < rows.size(); ++i) {
        rays::Needs alone, rest;
        alone.*rows[i].need = false;
        for (std::size_t j = i; j < rows.size(); ++j)
            rest.*rows[j].need = false;
        require(!rows[i].reason.empty() && rays::obstacle(alone) == rows[i].reason, "A need has another reason");
        require(rays::obstacle(rest) == rows[i].reason, "A later need hides an earlier one");
        const auto shown = rays::shadows(true, rays::obstacle(alone), true, 2);
        require(!shown.drawn && shown.reason == rows[i].reason && rays::contact(true, shown), "Contact shadows stay without rays");
        for (std::size_t j = 0; j < i; ++j)
            require(rows[j].reason != rows[i].reason, "Two needs share a reason");
    }
    constexpr std::string_view native = "This device cannot index pictures";
    require(rays::obstacle({.caster = false, .limit = native}) == native, "A limit of the device was lost");
    require(rays::obstacle({.limit = native}).empty() && rays::obstacle({.memory = false, .caster = false, .limit = native}) == rays::noMemory,
            "A limit counts only where no other object casts");
}

int main() try {
    reasons();
    transport();
    memory();
    hierarchy();
    builds();
    shadows();
    casters();
    std::cout << "Ray route, hierarchy, fallback and native shadow dispatch checks passed\n";
} catch (const std::exception& e) {
    std::cerr << "Ray route test failed: " << e.what() << '\n';
    return 1;
}
