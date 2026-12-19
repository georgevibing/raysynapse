#include "shadow-pages.hpp"
#include <chrono>
#include <iostream>
#include <string_view>

namespace {
using namespace engine::render::shadows;
using engine::render::FrameView;
using engine::render::Instance;
using engine::render::Perspective;
using engine::render::Scene;
using engine::render::lights::Light;
using glm::vec3;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class Op> void rejects(Op action) {
    try {
        action();
        throw std::runtime_error("Invalid shadow input accepted");
    } catch (const std::invalid_argument&) {
    }
}

struct Fixture {
    Scene scene;
    std::vector<Instance> instances;
    std::vector<State> states;
    std::array<Light, 2> sources{
        Light{.position = {0, 0, 1.3f}, .intensity = vec3(3), .outer = .6f, .inner = .35f},
        Light{.position = {1, -.5f, 2}, .intensity = vec3(5)}};
    Options options{.lights = {0, 1}, .directional = true, .point = true};
    uint32_t count = 75, size = 128;
    vec3 sun{0, 0, 1}, point{-.2f, .4f, 1}, focus{};
    float extent = 4;
    FrameView view;
    Set set;

    void add(vec3 lo, vec3 hi, bool caster = true) {
        auto id = uint32_t(instances.size());
        scene.draws.push_back({id, 0, id * 36, 36, lo, hi});
        auto& i = instances.emplace_back();
        i.world = glm::mat4(1);
        i.base = glm::vec4(1);
        i.surface = glm::vec4(0);
        states.push_back({true, caster});
    }
    Fixture() {
        scene.materials.emplace_back();
        add({-1.8f, -1, 0}, {1.8f, 1, 0}, false);
        add(vec3(-.12f), vec3(.12f));
        instances.back().world[3].z = .4f;
        Perspective lens{{0, 0, 3}, {0, 0, -1}, glm::radians(40.f), 16.f / 9, .01f, 50};
        view.viewProjection = lens.projection() * lens.view();
    }

    Stats build() {
        set.build(count, size, options, scene, instances, states, sources, sun, point, focus, extent, view);
        const auto info = set.stats();
        require(info.updates + info.hits == info.pages && info.pages + info.fallbacks == info.requests &&
                    info.pages <= count && info.bytes == set.words().size_bytes() && info.bytes <= MAX_BYTES,
                "Invalid shadow statistics");
        std::array<bool, 256> used{};
        const auto table = set.words();
        unsigned pages = 0;
        auto consume = [&](uint32_t n) {
            require(n && n <= count && !used[n - 1], "Missing, out-of-bounds or aliased page");
            used[n - 1] = true;
            ++pages;
        };
        auto check = [&](uint32_t entry, bool enabled) {
            auto base = table[entry];
            require((base != 0) == enabled, "Wrong source enabled");
            if (!enabled)
                return;
            require(table[base + 3] == uint32_t(entry == 4 && options.refineDirectional),
                    "Receiver interpolation changed with pressure or cache state");
            for (unsigned i = 0; i < table[base + 1]; ++i) {
                unsigned face = base + 4 + i * table[7];
                require(face + table[7] <= table.size(), "Invalid source packing");
                consume(table[face + 16]);
                for (unsigned j = 20; j < table[7]; ++j)
                    if (table[face + j])
                        consume(table[face + j]);
            }
        };
        check(4, options.directional);
        check(5, options.point);
        for (unsigned i = 0; i < sources.size(); ++i)
            check(8 + i, std::find(options.lights.begin(), options.lights.end(), i) != options.lights.end());
        require(pages == info.pages, "Unreachable page");
        for (auto& update : set.updates()) {
            require(update.slot < count && used[update.slot], "Duplicate or unassigned page update");
            used[update.slot] = false;
        }
        return info;
    }
};

void negatives() {
    auto invalid = [](auto change) {
        Fixture f;
        f.build();
        change(f);
        rejects([&] { f.build(); });
        require(f.set.words().empty() && f.set.updates().empty(), "Stale cache after failed build");
    };
    invalid([](auto& f) { f.count = 0; });
    invalid([](auto& f) { f.size = 64; });
    invalid([](auto& f) { f.size = 512; });
    invalid([](auto& f) { f.count = 14; });
    invalid([](auto& f) {
        f.count = 74;
        f.options.allPages = true;
    });
    invalid([](auto& f) { f.options.lights = {0, 0}; });
    invalid([](auto& f) { f.options.lights = {2}; });
    invalid([](auto& f) { f.options.lights = {UINT32_MAX}; });
    invalid([](auto& f) { f.options.directionalDivisions[0] = 3; });
    invalid([](auto& f) { f.options.directionalDivisions[1] = 16; });
    invalid([](auto& f) { f.options.localDivisions = {1}; });
    invalid([](auto& f) { f.options.localDivisions = {1, 2, 4}; });
    invalid([](auto& f) { f.options.localDivisions = {0, 3}; });
    invalid([](auto& f) { f.options.localDivisions = {16, 1}; });
    invalid([](auto& f) {
        f.options.allPages = true;
        f.options.localDivisions = {0, 8};
    });
    invalid([](auto& f) { f.options.divisions = 3; });
    invalid([](auto& f) { f.options.divisions = 16; });
    invalid([](auto& f) { f.options.pointRadius = -1; });
    invalid([](auto& f) { f.options.bias = -.01f; });
    invalid([](auto& f) { f.options.cascades = 0; });
    invalid([](auto& f) { f.options.cascades = 6; });
    invalid([](auto& f) { f.extent = 0; });
    invalid([](auto& f) { f.sun = {}; });
    invalid([](auto& f) { f.point.x = INFINITY; });
    invalid([](auto& f) { f.sources[0].range = -1; });
    invalid([](auto& f) { f.sources[0].radius = 0; });
    invalid([](auto& f) { f.scene.draws[0].material = 42; });
    invalid([](auto& f) { f.scene.draws[1].maximum.x = -2; });
    invalid([](auto& f) { f.states[0].padding = -1; });
    invalid([](auto& f) { f.instances.pop_back(); });
    invalid([](auto& f) { f.states.pop_back(); });
    invalid([](auto& f) { f.instances[1].world[0].z = NAN; });
    invalid([](auto& f) { f.view.viewProjection[0].z = NAN; });
}

void limits() {
    for (auto size : {128u, 256u, 512u}) {
        auto count = capacity(size);
        require(residentBytes(count, size) < (64u << 20), "Excess shadow resource budget");
        rejects([&] { validate(count + 1, size, {}); });
        Fixture f;
        f.size = size;
        f.count = count;
        f.options.divisions = 8;
        require(f.build().fallbacks > 0, "Pressure trial did not saturate");
        require(!f.build().updates, "Static pressure thrashes");
        f.options.divisions = 1;
        require(f.build().pages == 15, "Wrong number of root faces");
        f.sources[0].outer = 1.1f;
        require(f.build().pages == 20, "Wide spotlight requires cube projection");
        f.options = {};
        require(!f.build().pages, "Disabled sources remained resident");
    }
    Fixture f;
    f.count = 15;
    auto first = f.build();
    require(first.updates == 15 && first.fallbacks > 0, "Minimum residency failed");
    f.options.divisions = 1;
    require(f.build().hits == 15, "Quality change dropped valid roots");
    f.sources[1].position.x += .125f;
    require(f.build().updates == 6, "Moved point light did not refresh its six faces");
    f.sources[1].intensity *= 2;
    require(f.build().updates == 0, "Intensity-only change invalidated visibility");
    f.set.reset();
    require(f.build().updates == 15, "Reset failed to repopulate all roots");
    f.size = 512;
    require(f.build().updates == 15, "New page size retained old atlas");
}

void invalidation() {
    Fixture f;
    f.options.allPages = true;
    require(f.build().updates == 75 && !f.build().updates, "Warm cache failed");
    auto changed = [&] {
        auto stat = f.build();
        require(stat.invalidations && stat.hits && !f.build().updates,
                "Incomplete or excessive invalidation");
    };
    auto& inst = f.instances[1];
    inst.base.a = .4f;
    changed();
    inst.surface.w = .5f;
    changed();
    inst.world[0].x = -1;
    changed();
    ++f.states[1].revision;
    changed();
    f.scene.materials[0].albedo = 0;
    changed();
    f.scene.materials[0].doubleSided = true;
    changed();
    f.scene.draws[1].firstIndex += 3;
    changed();
    f.states[1].castsShadow = false;
    require(f.build().updates > 0, "Removed blocker stayed in atlas");
    for (const auto& page : f.set.updates())
        require(page.draws.empty(), "Emptied page not cleared");
    f.states[1].castsShadow = true;
    changed();
    f.states[1].dynamic = true;
    require(f.build().updates == 75 && f.build().updates == 75, "Dynamic caster cached or culled");
    f.states[1].dynamic = false;
    require(f.build().updates == 75 && !f.build().updates, "Anim-to-static transition stale");
    f.scene.deform.firstDraw = 1;
    require(f.build().updates == 75 && f.build().updates == 75, "Skinned caster cached");
    f.options.cache = false;
    require(f.build().updates == 75, "Full redraw reference incomplete");
}

void mixedResolution() {
    Fixture f;
    f.size = 256;
    f.count = 224;
    f.options.cascades = 3;
    f.options.allPages = true;
    f.options.directionalDivisions = {8, 8, 4};
    const auto full = f.build();
    require(full.pages == 212 && !full.fallbacks, "Local grids inherited the largest cascade");
    const auto table = f.set.words();
    const auto start = table[4] + 4;
    require(table[start + 19] == 8 && table[start + 2 * table[7] + 19] == 4 && table[table[5] + 4 + 19] == 2,
            "Incorrect per-face receiver scale");
    f.options.directionalDivisions[0] = 1;
    require(f.build().evictions == 64, "Fine depth survived demotion");
    f.options.directionalDivisions[0] = 8;
    require(f.build().updates == 64, "Fine depth failed to refresh after demotion");
}

void localResolution() {
    Fixture f;
    f.options.allPages = true;
    f.count = 224;
    require(f.build().updates == 75, "Default page count changed");
    const auto original = std::vector<uint32_t>(f.set.words().begin(), f.set.words().end());
    f.options.localDivisions = {0, 0};
    require(f.build().hits == 75 && std::ranges::equal(original, f.set.words()),
            "Zero local overrides changed the default packet");

    // Reverse the selection order. The first override belongs to the cube,
    // the second to the spotlight. Legacy point and sun stay independent.
    f.options.lights = {1, 0};
    f.options.divisions = 1;
    f.options.directionalDivisions = {4, 1};
    f.options.localDivisions = {2, 8};
    auto verify = [&](uint32_t spot, uint32_t cube, uint32_t largest) {
        const auto table = f.set.words();
        require(table[1] == largest && table[7] == 20 + largest * largest, "Wrong mixed face stride");
        auto faceScale = [&](unsigned entry, unsigned face) {
            return table[table[entry] + 4 + face * table[7] + 19];
        };
        require(faceScale(4, 0) == 4 && faceScale(4, 1) == 1 && faceScale(8, 0) == spot,
                "Local selection changed cascade or spot subdivision");
        for (unsigned i = 0; i < 6; ++i)
            require(faceScale(9, i) == cube && faceScale(5, i) == 1, "Wrong local or legacy cube grid");
        require(table[table[9] + 2] == cube, "Cube guard ignores resident subdivision");
    };
    const auto mixed = f.build();
    require(mixed.pages == 119 && mixed.hits == 39 && mixed.updates == 80, "Wrong mixed cache reuse");
    verify(8, 2, 8);
    f.options.localDivisions = {2, 0};
    auto demoted = f.build();
    require(demoted.evictions == 64 && !demoted.updates, "Demotion did not retain unaffected pages");
    verify(1, 2, 4);
    f.options.localDivisions = {4, 0};
    auto promoted = f.build();
    require(promoted.evictions == 24 && promoted.hits == 31 && promoted.updates == 96,
            "Changing a local grid failed to redraw the six affected faces");
    verify(1, 4, 4);
    f.options.localDivisions = {4, 8};
    require(f.build().updates == 64 && !f.build().updates, "Re-promoted spot reused discarded depth");
    verify(8, 4, 8);

    f.options.allPages = false;
    f.count = 15;
    auto pressure = f.build();
    const auto table = f.set.words();
    require(pressure.fallbacks && pressure.pages == f.count && table[table[9] + 2] == 1,
            "Fully demoted local cube lost its root-only transition");
}

// Long receiver along a diagonal light. Its world AABB demands at least
// five columns. Its projection onto the sun is narrower than one cell.
void orientedDemand() {
    for (auto size : {128u, 256u, 512u}) {
        Fixture f;
        f.size = size;
        f.count = 5;
        f.options = {.lights = {}, .directional = true, .divisions = 8, .cascades = 1};
        f.sun = {1, 0, 1};
        f.states[0].visible = false;
        auto& d = f.scene.draws[1];
        d.maximum = {2.5f, .0005f, .0005f};
        d.minimum = -d.maximum;
        auto& world = f.instances[1].world;
        const auto axis = glm::normalize(vec3(1, 0, -1));
        world[0] = glm::vec4(glm::normalize(f.sun), 0);
        world[1].y = 1.25f;
        world[2] = glm::vec4(2.f * axis, 0);
        const auto place = [&](float offset) { world[3] = glm::vec4(axis * offset - vec3(0, offset, 0), 1); };
        auto expect = [&](uint64_t wanted) {
            const auto stats = f.build();
            const auto w = f.set.words();
            uint64_t active = 0;
            for (unsigned j = 0; j < 64; ++j)
                if (w[w[4] + 4 + 20 + j])
                    active |= 1ull << j;
            require(!stats.fallbacks && active == wanted, "Incorrect oriented page coverage");
        };
        constexpr uint64_t center = 1ull << 36, corner = 0x303ull << 27;
        place(.51f);
        auto expectBroad = [&] {
            const auto stats = f.build();
            require(stats.requests == 6 && stats.pages == 5 && stats.fallbacks == 1,
                    "Broad receiver demand changed");
        };
        require(!f.options.refineDirectional, "Directional refinement must be opt-in");
        expectBroad();
        f.options.refineDirectional = true;
        expect(center);
        require(!f.build().updates, "Refinement thrashed static slots");
        world[0].w = .125f;
        expectBroad();
        world[0].w = 0;
        expect(center);
        f.options.refineDirectional = false;
        expectBroad();
        f.options.refineDirectional = true;
        expect(center);

        if (size == 256) {
            // Cross the pressure threshold on an unchanged receiver. Dropping
            // broad requests must never erase the cached overlap counts.
            f.count = 6;
            auto check = [&](unsigned count, unsigned hits) {
                const auto stats = f.build();
                require(stats.requests == count && stats.pages == count && stats.hits == hits,
                        "Incorrect pressure transition");
                require(f.build().hits == count, "Warm pressure transition failed");
            };
            check(6, 0);
            f.options.lights = {0};
            f.options.localDivisions = {1};
            check(3, 2);
            f.options.lights.clear();
            f.options.localDivisions.clear();
            check(6, 2);
            f.count = 5;
            expect(center);
        }
        // Identical world bounds, now perpendicular to the light.
        world[0].z *= -1;
        world[2].z *= -1;
        require(f.build().fallbacks, "Receiver orientation stale under unchanged world bounds");
        world[0].z *= -1;
        world[2].z *= -1;
        expect(center);

        // Keep both edge neighbours and the diagonal through the entire
        // four-texel guard, including the shader's two-texel blend band.
        const float texel = 1.02f / (size - 2 * GUARD);
        for (auto offset : {.25f, 1.9f, 3.9f}) {
            place(offset * texel);
            expect(corner);
        }
        place(6.f * texel);
        expect(center);
        // The world-space padding expands the diagonal axis by sqrt(2).
        f.states[1].padding = 1.6f * texel;
        expect(3ull << 35);
        f.states[1].padding = 2.2f * texel;
        expect(corner);
        f.states[1].padding = 0;
        expect(center);
        f.states[1].dynamic = true;
        require(f.build().requests == 65, "Refined an unbounded receiver");
        f.states[1].dynamic = false;
        expect(center);
        f.options.allPages = true;
        rejects([&] { f.build(); });
        f.options.allPages = false;
        expect(center);
    }
}

void offscreen() {
    Fixture f;
    f.options = {.lights = {}, .directional = true, .divisions = 1};
    f.instances[1].world[3].z = 3.5f; // Behind the eye and between the sun and receiver.
    require(f.build().draws == 2 && !f.build().updates, "Lost off-screen caster");
    f.focus.x = .00001f;
    require(!f.build().updates, "Subtexel XY shift changed snapped clipmaps");
    f.focus.y = .07f;
    require(f.build().updates == 2, "Clipmaps ignored a whole texel shift");
    f.options.divisions = 2;
    auto a = f.build();
    f.view.viewProjection[3].x = 100;
    auto b = f.build();
    require(a.pages > 2 && b.pages == 2 && b.evictions == a.pages - b.pages && !b.updates,
            "Invisible receivers still demanded detail or missing root");
    f.instances[1].world[3].x = .3f;
    require(f.build().updates == 2, "Moved off-screen caster ignored");
    f.view.viewProjection[3].x = 0;
    require(f.build().updates == a.pages - b.pages, "Cut back to original camera reused evicted pages");
}

struct Image {
    glm::mat4 matrix{1}, world{1};
    std::vector<unsigned> draws;
    float alpha{}, cutoff{};
    uint64_t revision{};
    bool operator==(const Image&) const = default;
};

// Compare the retained atlas contents after every frame against an independent
// Set with forced full redraw. No hashing of potentially stale state.
void motion() {
    Fixture f;
    Fixture control;
    f.count = control.count = 36;
    control.options.cache = false;
    std::array<Image, 36> cache;
    auto image = [&](const Update& update) {
        Image current{.matrix = update.matrix, .draws = update.draws};
        if (!update.draws.empty()) {
            auto& inst = f.instances[1];
            current.world = inst.world;
            current.alpha = inst.base.a;
            current.cutoff = inst.surface.w;
            current.revision = f.states[1].revision;
        }
        return current;
    };
    unsigned comparisons = 0, updates = 0, evictions = 0, misses = 0;
    for (unsigned frame = 0; frame < 360; ++frame) {
        const auto t = float(frame < 180 ? frame : 359 - frame);
        auto& inst = f.instances[1];
        inst.world[3].x = std::sin(t * .031f) * 2;
        inst.world[3].y = std::cos(t * .039f);
        inst.world[0].x = (frame / 32) % 2 ? 1.f : -1.f;
        inst.surface.w = float((frame / 3) % 5) * .2f;
        inst.base.a = frame % 11 ? .21f : 1.f;
        f.states[1].visible = (frame / 8) % 4 != 0;
        f.states[1].revision = frame / 7;
        f.sun.y = .1f * float((frame / 24) % 4);
        f.view.viewProjection[3].x = (frame / 32) % 3 == 1 ? 100.f : 0.f;
        control.view = f.view;
        control.sun = f.sun;
        control.instances = f.instances;
        control.states = f.states;
        auto stat = f.build();
        control.build();
        require(std::ranges::equal(f.set.words(), control.set.words()), "Cache changed page selection");
        for (auto& page : f.set.updates())
            cache[page.slot] = image(page);
        for (auto& page : control.set.updates()) {
            require(cache[page.slot] == image(page), "Stale page survived motion");
            ++comparisons;
        }
        updates += stat.updates;
        evictions += stat.evictions;
        misses += stat.fallbacks;
    }
    require(evictions && misses && updates < comparisons, "Motion controls failed to exercise residency");
    std::cout << comparisons << " current pages, " << updates << " updates, " << evictions << " evictions, "
              << misses << " detail fallbacks\n";
}

// Several cameras render one after another into the same pool. Each can hide
// different casters and look elsewhere. After every build the retained pages
// must equal a full redraw made for that camera alone.
void sharedViews() {
    for (uint32_t divisions : {1u, 2u}) {
        Fixture live;
        live.add({-.2f, -.2f, .7f}, {.2f, .2f, .8f});
        live.options.divisions = divisions;
        // Room for every request. Under pressure the choice of detail pages
        // depends on residency, so independent sets can differ without error.
        live.count = 75;
        Fixture fresh = live;
        using Content = std::pair<glm::mat4, std::vector<std::pair<unsigned, glm::mat4>>>;
        std::array<Content, 75> atlas, control;
        const auto contents = [&](const Update& page) {
            Content result{page.matrix, {}};
            for (auto id : page.draws)
                result.second.emplace_back(id, live.instances[id].world);
            return result;
        };
        unsigned hits = 0, updates = 0, compared = 0;
        for (unsigned frame = 0; frame < 120; ++frame) {
            if (frame >= 60)
                live.instances[1].world[3].x = std::sin(float(frame) * .13f);
            for (unsigned view = 0; view < 3; ++view) {
                // Shared props, a body hidden from its own camera, then a cutaway.
                live.states[1].visible = view != 2;
                live.states[2].visible = view != 0;
                live.view.viewProjection = fresh.view.viewProjection;
                live.view.viewProjection[3].x += float(view) * .4f;
                const auto stat = live.build();
                fresh.set.reset();
                fresh.set.build(live.count, live.size, live.options, live.scene, live.instances, live.states,
                                live.sources, live.sun, live.point, live.focus, live.extent, live.view);
                for (const auto& page : live.set.updates())
                    atlas[page.slot] = contents(page);
                for (const auto& page : fresh.set.updates())
                    control[page.slot] = contents(page);
                // Follow the same receiver address through both tables.
                const auto table = live.set.words(), expected = fresh.set.words();
                require(!stat.fallbacks && table.size() == expected.size(), "Shared view changed the table");
                for (const uint32_t entry : {4u, 5u, 8u, 9u}) {
                    const auto base = expected[entry];
                    require(base && table[entry] == base, "Shared view moved a source");
                    for (uint32_t face = base + 4; face < base + 4 + expected[base + 1] * expected[7];
                         face += expected[7])
                        for (uint32_t at = face + 16; at < face + expected[7];
                             at = at == face + 16 ? face + 20 : at + 1) {
                            require(!table[at] == !expected[at], "Shared view changed page selection");
                            if (!table[at])
                                continue;
                            require(atlas[table[at] - 1] == control[expected[at] - 1],
                                    "A view sampled another camera's shadow casters");
                            ++compared;
                        }
                }
                hits += stat.hits;
                updates += stat.updates;
            }
        }
        require(hits && updates, "Shared views never exercised both reuse and redraw");
        std::cout << "shared views, " << divisions << " divisions, " << hits << " hits, " << updates
                  << " updates, " << compared << " pages compared\n";
    }
}

// With cache=false both coverage counts and depth lists are rebuilt in full.
// Change one or two of the 64 receivers per frame to stress incremental marks.
void movingCoverage(bool local, bool refine) {
    Fixture live;
    live.options.refineDirectional = refine;
    live.count = 43;
    for (unsigned i = 2; i < 64; ++i) {
        live.add(vec3(-.028f), vec3(.028f));
        live.instances.back().world[3] = {float(i % 11) * .31f - 1.6f, float(i / 11) * .29f - .93f,
                                          float(i % 3) * .17f, 1};
    }
    Fixture fresh = live;
    std::array<std::vector<unsigned>, 43> draws;
    unsigned checked = 0;
    for (unsigned tick = 0; tick < 360; ++tick) {
        auto id = 2 + (tick * 17) % 62;
        auto& transform = live.instances[id].world;
        transform[3].x = std::sin(float(tick) * .19f) * 1.6f;
        transform[3].z = tick % 5 == 1 ? 4.f : float(tick % 8) * .04f;
        live.states[id].visible = tick % 13 != 0;
        live.states[id].castsShadow = tick % 7 != 2;
        live.states[id].padding = tick % 3 == 0 ? .041f : 0.f;
        live.states[id].dynamic = tick % 73 == 0;
        live.options.divisions = 1u << ((tick / 41) % 4);
        live.options.directionalDivisions = {1u << ((tick / 13) % 4), 1u << ((tick / 23) % 4)};
        live.options.allPages = live.options.divisions == 1 && live.options.directionalDivisions[0] == 1 &&
                                live.options.directionalDivisions[1] == 1 && tick % 2 != 0;
        if (local && !live.options.allPages)
            live.options.localDivisions = {1u << ((tick / 11) % 4), tick % 5 ? 1u << ((tick / 17) % 4) : 0u};
        else
            live.options.localDivisions.clear();
        if (tick % 31 == 0)
            std::swap(live.options.lights[0], live.options.lights[1]);
        if (tick % 47 == 0)
            live.sources[0].position.x += .1f;
        fresh.instances = live.instances;
        fresh.states = live.states;
        fresh.options = live.options;
        fresh.options.cache = false;
        fresh.sources = live.sources;
        live.build();
        fresh.build();
        require(std::ranges::equal(live.set.words(), fresh.set.words()),
                "Incremental receiver marks diverged");
        for (auto& page : live.set.updates())
            draws[page.slot] = page.draws;
        for (auto& page : fresh.set.updates()) {
            require(draws[page.slot] == page.draws, "Changed caster inclusion list was stale");
            ++checked;
        }
    }
    std::cout << checked << " incremental coverage comparisons\n";
}

// Profile scheduler time alone. No draw submission, texture upload or GPU work.
void profile(bool pressure, bool refine) {
    using Clock = std::chrono::steady_clock;
    std::cout << "count variant trial p50_us p95_us p99_us max_us pages hits updates draws bytes\n";
    for (unsigned draws : {2u, 64u, 512u, 4096u}) {
        for (unsigned trial = 0; trial < 3; ++trial)
            for (unsigned seq = 0; seq < 3; ++seq) {
                unsigned variant = (trial + seq) % 3;
                Fixture f;
                f.options.cache = variant != 0;
                f.options.allPages = variant == 0 && !pressure;
                f.options.refineDirectional = refine;
                if (pressure) {
                    f.options.directionalDivisions = {8, 8, 1};
                    f.count = 56;
                }
                for (unsigned i = 2; i < draws; ++i) {
                    f.add(vec3(-.015f), vec3(.015f));
                    f.instances.back().world[3] =
                        glm::vec4(float(i % 53) * .071f - 1.81f, float((i / 53) % 31) * .061f - .91f,
                                  float(i % 11) * .044f + .07f, 1);
                }
                std::array<double, 120> times;
                for (unsigned i = 0; i < times.size() + 20; ++i) {
                    if (variant != 1)
                        f.instances[1].world[3].x = std::sin(float(i) * .07f);
                    auto start = Clock::now();
                    f.set.build(f.count, f.size, f.options, f.scene, f.instances, f.states, f.sources, f.sun,
                                f.point, f.focus, f.extent, f.view);
                    auto end = Clock::now();
                    if (i >= 20)
                        times[i - 20] = std::chrono::duration<double, std::micro>(end - start).count();
                }
                std::ranges::sort(times);
                auto& s = f.set.stats();
                std::cout << draws << ' ' << variant << ' ' << trial << ' ' << times[59] << ' ' << times[113]
                          << ' ' << times[118] << ' ' << times.back() << ' ' << s.pages << ' ' << s.hits
                          << ' ' << s.updates << ' ' << s.draws << ' ' << s.bytes << '\n';
            }
    }
}
} // namespace

int main(int argc, char** argv) try {
    const auto mode = argc == 2 ? std::string_view(argv[1]) : std::string_view{};
    if (mode == "--profile" || mode == "--profile-pressure" || mode == "--profile-refined") {
        profile(mode != "--profile", mode == "--profile-refined");
        return 0;
    }
    negatives();
    limits();
    invalidation();
    mixedResolution();
    localResolution();
    orientedDemand();
    offscreen();
    motion();
    sharedViews();
    for (bool refine : {false, true}) {
        movingCoverage(false, refine);
        movingCoverage(true, refine);
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
