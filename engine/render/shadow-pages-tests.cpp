#include "shadow-pages.hpp"
#include <chrono>
#include <iostream>
#include <map>
#include <random>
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
    uint32_t viewId = 0;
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
        set.build(count, size, options, scene, instances, states, sources, sun, point, focus, extent, view, nullptr,
                  viewId);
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
                unsigned face = base + detail::SOURCE + i * table[7];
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
    f.scene.materials[0].lobes.transmission = 1; // The shadow of clear glass goes, and comes back when it turns to metal.
    changed();
    inst.surface.y = 1;
    changed();
    f.scene.draws[1].firstIndex += 3;
    changed();
    // A host shader may cut its coverage from its light, and never from the layers and marks beside it.
    f.scene.materials[0].shader = 0;
    changed();
    inst.emissive.x = 2;
    changed();
    inst.emissive.w = 65537;
    require(!f.build().updates, "A mark that no shadow reads drew one");
    f.scene.materials[0].shader = -1;
    changed();
    f.states[1].indexCount = 3; // A simpler version that starts at the scene's first index.
    changed();
    f.states[1].firstIndex = 3;
    changed();
    // A device may ask for a page again, once.
    f.set.redraw(7);
    f.set.redraw(1000);
    require(f.build().updates == 1 && f.set.updates().front().slot == 7 && !f.build().updates, "A page asked for did not draw once");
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
    const auto start = table[4] + detail::SOURCE;
    require(table[start + 19] == 8 && table[start + 2 * table[7] + 19] == 4 && table[table[5] + detail::SOURCE + 19] == 2,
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
            return table[table[entry] + detail::SOURCE + face * table[7] + 19];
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
                if (w[w[4] + detail::SOURCE + 20 + j])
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
// With `windowed` the first camera is the window and the others are render targets.
void sharedViews(bool windowed) {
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
                live.viewId = windowed ? view : 0;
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
                    for (uint32_t face = base + detail::SOURCE; face < base + detail::SOURCE + expected[base + 1] * expected[7];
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
        std::cout << (windowed ? "window and targets, " : "shared views, ") << divisions << " divisions, " << hits << " hits, " << updates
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
// Camera-fitted sun cascades: a 400 m ground, a post in view and a tower behind the camera.
struct Fitted {
    Scene scene;
    std::vector<Instance> instances;
    std::vector<State> states;
    Options options{.directional = true, .divisions = 1, .cascades = 4, .sunDistance = 150};
    uint32_t count = 14, size = 1024;
    vec3 sun = glm::normalize(vec3(.3f, .5736f, .76f)); // 35 degrees above the horizon.
    Perspective camera{{3, 1.7f, 5}, glm::normalize(vec3(.2f, -.08f, -1)), .9f, 16.f / 9, .1f, 400};
    FrameView view;
    Set set;
    Readers readers = Readers::anywhere;
    uint32_t viewId = 0;

    unsigned add(vec3 lo, vec3 hi) {
        auto id = uint32_t(instances.size());
        scene.draws.push_back({id, 0, id * 36, 36, lo, hi});
        auto& i = instances.emplace_back();
        i.world = glm::mat4(1);
        i.base = glm::vec4(1);
        states.push_back({true, true});
        return id;
    }
    Fitted() {
        scene.materials.emplace_back();
        add({-200, -.1f, -200}, {200, 0, 200});
        add({2.5f, 0, -4}, {3.5f, 4, -3});
    }
    std::span<const uint32_t> build() {
        view.viewProjection = camera.projection() * camera.view();
        set.build(count, size, options, scene, instances, states, {}, sun, {}, {}, 1, view, &camera, viewId, readers);
        return set.words();
    }
    glm::mat4 face(uint32_t i) {
        const auto table = set.words();
        glm::mat4 m;
        std::memcpy(&m, table.data() + table[4] + detail::SOURCE + i * table[7], sizeof m);
        return m;
    }
    // Corners of the view between two depths along forward.
    std::array<vec3, 8> corners(float from, float to) const {
        const auto side = glm::normalize(glm::cross(camera.forward, camera.up));
        const auto up = glm::cross(side, camera.forward);
        const auto half = camera.halfExtent();
        std::array<vec3, 8> out;
        for (int i = 0; i < 8; ++i) {
            const float depth = i < 4 ? from : to, scale = camera.orthographic() ? 1 : depth;
            out[size_t(i)] = camera.eye + camera.forward * depth +
                             side * (half.x * scale * (i & 1 ? 1.f : -1.f)) +
                             up * (half.y * scale * (i & 2 ? 1.f : -1.f));
        }
        return out;
    }
};

// Render targets drawn beside the window, with another camera, other casters and other sources, cost
// the window no page: it hits and redraws exactly what it does alone.
void windowBesideTargets() {
    // Lights and a sun map of fixed size.
    for (const bool shadowed : {true, false}) {
        Fixture both;
        both.add({-.2f, -.2f, .7f}, {.2f, .2f, .8f});
        both.count = 150;
        Fixture alone = both;
        const auto wanted = both.options;
        const auto lens = both.view.viewProjection;
        for (unsigned frame = 0; frame < 40; ++frame) {
            // The target shows what the window hides, which moves, and a view without shadows asks for none.
            both.viewId = 1;
            both.states[1].visible = false, both.states[2].visible = true;
            both.instances[2].world[3].x = std::sin(float(frame) * .3f);
            both.view.viewProjection = lens;
            both.view.viewProjection[3].x += .4f;
            if (!shadowed)
                both.options = {};
            both.build();
            both.viewId = 0;
            both.options = wanted;
            both.view.viewProjection = lens;
            for (auto* f : {&both, &alone}) {
                f->states[1].visible = true, f->states[2].visible = false;
                f->instances[1].world[3].x = frame < 20 ? 0.f : std::sin(float(frame) * .13f);
            }
            const auto a = both.build(), b = alone.build();
            require(a.pages == b.pages && a.hits == b.hits && a.updates == b.updates && a.draws == b.draws &&
                        a.invalidations == b.invalidations && a.fallbacks == b.fallbacks,
                    "A render target changed what the window's shadow pages cost");
            require(frame == 0 || frame >= 20 || !a.updates, "A still window redrew a page");
        }
    }
    // Cascades that follow each camera, in a pool with room for both.
    Fitted both;
    both.add({-1, 0, -8}, {1, 2, -7});
    both.count = 8;
    Fitted alone = both;
    const auto still = both.camera;
    for (unsigned frame = 0; frame < 40; ++frame) {
        both.viewId = 2;
        both.camera = still;
        both.camera.eye.x += .3f * float(frame);
        both.states[1].visible = false, both.states[2].visible = true;
        both.instances[2].world[3].x = std::sin(float(frame) * .3f);
        both.build();
        both.viewId = 0;
        for (auto* f : {&both, &alone}) {
            f->camera = still;
            f->states[1].visible = true, f->states[2].visible = false;
            f->build();
        }
        const auto &a = both.set.stats(), &b = alone.set.stats();
        require(a.pages == b.pages && a.hits == b.hits && a.updates == b.updates && a.draws == b.draws,
                "A render target changed what the window's cascades cost");
        require(frame == 0 || !a.updates, "A still window redrew a cascade");
    }
}

// A view without shadows between others. It reads the table that a build without sources wrote, looks at no
// caster and costs the other views no page. What moved meanwhile is still found.
void restingViews() {
    for (const bool window : {false, true}) {
        Fixture f, fresh;
        f.count = fresh.count = 150;
        fresh.options.cache = false;
        f.viewId = fresh.viewId = window ? 0 : 1;
        f.build();
        std::map<uint32_t, glm::vec4> drawn; // Where the caster stood when each page was drawn.
        for (const auto& page : f.set.updates())
            drawn[page.slot] = f.instances[1].world[3];
        for (unsigned frame = 0; frame < 60; ++frame) {
            const bool moves = frame % 3 == 1;
            // It passes through places where nobody looks.
            for (unsigned step = 0; step < 3; ++step) {
                const float was = f.instances[1].world[3].x;
                f.instances[1].world[3].x += moves ? .11f : .5f;
                f.set.rest(f.count, f.size, f.sources);
                require(f.set.updates().empty() && !f.set.stats().pages && !f.set.stats().evictions, "A view without shadows asks for pages");
                Set empty;
                empty.build(f.count, f.size, {}, f.scene, f.instances, f.states, f.sources, f.sun, f.point, f.focus, f.extent, f.view, nullptr, f.viewId);
                require(std::ranges::equal(empty.words(), f.set.words()), "A view without shadows reads another table");
                if (!moves)
                    f.instances[1].world[3].x = was;
            }
            const auto cost = f.build();
            fresh.instances = f.instances;
            fresh.build();
            require(moves ? cost.updates > 0 : !cost.updates, moves ? "What moved during a rest was not found" : "A rest cost a page");
            for (const auto& page : f.set.updates())
                drawn[page.slot] = f.instances[1].world[3];
            // Page by page the same casters as in a full redraw, where they are now.
            require(std::ranges::equal(f.set.words(), fresh.set.words()), "A rest changed which pages are chosen");
            for (const auto& page : fresh.set.updates())
                require(page.draws.empty() || drawn.at(page.slot) == f.instances[1].world[3], "A page is stale after a rest");
        }
    }
    // The first view of all may be one.
    Fixture f;
    f.set.rest(f.count, f.size, f.sources);
    require(f.build().updates > 0, "Nothing was drawn after a rest");
    f.sources[0].range = -1;
    rejects([&] { f.set.rest(f.count, f.size, f.sources); });
}

void requireNamed(auto action, std::string_view setting) {
    try {
        action();
    } catch (const std::invalid_argument& e) {
        require(std::string_view(e.what()).find(setting) != std::string_view::npos,
                "Fitted cascade error does not name its setting");
        return;
    }
    throw std::runtime_error("Invalid fitted cascade input accepted");
}

void fittedSplits() {
    for (uint32_t n = 1; n <= MAX_FITTED; ++n) {
        const auto split = sunSplits(n, .1f, 150, .75f);
        require(split[n - 1] == 150, "The last cascade must end at sunDistance");
        for (uint32_t i = 0; i < n; ++i) {
            const float t = float(i + 1) / float(n);
            const float uniform = .1f + 149.9f * t, log = .1f * std::pow(1500.f, t);
            require(std::abs(split[i] - (.75f * log + .25f * uniform)) <= 1.e-3f * split[i], "Wrong practical split");
            require(split[i] > (i ? split[i - 1] : .1f), "Splits must increase");
        }
        const auto even = sunSplits(n, 1, 101, 0), geometric = sunSplits(n, 1, 100, 1);
        for (uint32_t i = 0; i + 1 < n; ++i) {
            require(std::abs(even[i] - (1 + 100.f * float(i + 1) / float(n))) < 1.e-3f, "Wrong uniform split");
            require(std::abs(geometric[i] - std::pow(100.f, float(i + 1) / float(n))) < 1.e-3f, "Wrong log split");
        }
    }
    require(sunSplits(1, .1f, 80, .5f)[0] == 80, "One cascade spans the whole distance");
}

void fittedCoverage() {
    for (bool parallel : {false, true})
        for (uint32_t n = 1; n <= MAX_FITTED; ++n)
            for (float yaw : {0.f, .7f, 2.3f, -1.4f}) {
                Fitted f;
                f.options.cascades = n;
                if (parallel)
                    f.camera.orthoHeight = 30;
                f.camera.forward = glm::normalize(vec3(std::sin(yaw), -.15f, -std::cos(yaw)));
                const auto table = f.build();
                const auto base = table[4];
                require(table[base + 4] == 1 && std::bit_cast<float>(table[base + 6]) == 150 &&
                            std::bit_cast<float>(table[base + 5]) == 150 * (1 - FADE),
                        "Missing fitted fade words");
                // A parallel view is as wide at every depth: one cascade covers it.
                const uint32_t faces = parallel ? 1 : n;
                require(table[base + 1] == faces, "Wrong fitted cascade count");
                const auto ends = sunSplits(faces, f.camera.nearClip, 150, f.options.sunSplit);
                float from = f.camera.nearClip;
                for (uint32_t i = 0; i < faces; ++i) {
                    const auto m = f.face(i);
                    for (const auto& corner : f.corners(from, ends[i])) {
                        const auto clip = m * glm::vec4(corner, 1);
                        require(std::abs(clip.x) <= 1 && std::abs(clip.y) <= 1 && clip.z >= 0 && clip.z <= 1,
                                "A slice corner lies outside its cascade");
                    }
                    from = ends[i];
                }
                // The plane measures view depth.
                glm::vec4 plane;
                std::memcpy(&plane, table.data() + base + 8, sizeof plane);
                const auto p = f.camera.eye + f.camera.forward * 42.f + vec3(0, 3, 0) - f.camera.up * 3.f;
                require(std::abs(glm::dot(vec3(plane), p) + plane.w - 42) < 1.e-3f, "Wrong view-depth plane");
            }
}

void fittedSnapping() {
    Fitted f;
    f.build();
    std::array<glm::mat4, 4> before;
    for (uint32_t i = 0; i < 4; ++i)
        before[i] = f.face(i);
    const auto interior = float(f.size - 2 * GUARD);
    const vec3 probe(7, 0, -11);
    // Turn, then move: the extent stays and the origin moves in whole texels only.
    for (int step = 1; step <= 60; ++step) {
        const float yaw = .02f * float(step);
        f.camera.forward = glm::normalize(vec3(std::sin(yaw) + .2f, -.08f, -std::cos(yaw)));
        f.camera.eye += vec3(.013f, 0, -.021f);
        f.build();
        for (uint32_t i = 0; i < 4; ++i) {
            const auto m = f.face(i);
            require(m[0][0] == before[i][0][0] && m[1][1] == before[i][1][1] && m[2][0] == before[i][2][0],
                    "Cascade extent changed with camera orientation");
            const auto shift = glm::vec2(m * glm::vec4(probe, 1)) - glm::vec2(before[i] * glm::vec4(probe, 1));
            const auto texels = shift * (interior * .5f);
            require(glm::all(glm::lessThan(glm::abs(texels - glm::round(texels)), glm::vec2(2.e-3f))),
                    "Cascade origin moved by part of a texel");
            // Depth moves in whole texels too while its range holds.
            const vec3 zRow(m[0][2], m[1][2], m[2][2]);
            if (zRow == vec3(before[i][0][2], before[i][1][2], before[i][2][2])) {
                const float range = 1 / glm::length(zRow), step = 2 / glm::length(vec3(m[0][0], m[1][0], m[2][0])) / interior;
                const float z = ((m * glm::vec4(probe, 1)).z - (before[i] * glm::vec4(probe, 1)).z) * range / step;
                require(std::abs(z - std::round(z)) < 2.e-2f, "Cascade depth moved by part of a texel");
            }
            before[i] = m;
        }
    }
    // A camera that does not move keeps the same pages.
    const auto again = f.set.stats();
    f.build();
    require(!f.set.stats().updates && f.set.stats().hits == again.pages, "A still camera redrew its cascades");
}

void fittedReach() {
    // Sun low behind the camera: a tower behind it shadows the ground in view.
    Fitted f;
    f.sun = glm::normalize(vec3(0, .5736f, .8192f));
    f.camera = {{0, 1.7f, 0}, glm::normalize(vec3(0, -.1f, -1)), .9f, 16.f / 9, .1f, 400};
    const auto tower = f.add({-1, 0, 8}, {1, 20, 10});
    f.build();
    // Its shadow tip reaches 20 / tan(35 degrees) = 28.6 m toward -z from z = 8, inside the view.
    const vec3 top(0, 20, 9);
    bool drawn = false;
    for (const auto& update : f.set.updates())
        drawn |= std::ranges::find(update.draws, tower) != update.draws.end();
    require(drawn, "A caster behind the camera was left out");
    const auto ends = sunSplits(4, .1f, 150, f.options.sunSplit);
    for (uint32_t i = 0; i < 4; ++i) {
        const auto clip = f.face(i) * glm::vec4(top, 1);
        if (std::abs(clip.x) <= 1 && std::abs(clip.y) <= 1)
            require(clip.z >= 0 && clip.z <= 1, "A caster in the column is outside the cascade depth");
    }
    (void)ends;
}

void fittedErrors() {
    const auto with = [](auto change) {
        return [change] {
            Fitted f;
            change(f);
            f.build();
        };
    };
    requireNamed(with([](Fitted& f) { f.options.cascades = 0; }), "cascades");
    requireNamed(with([](Fitted& f) { f.options.cascades = 5; }), "cascades");
    requireNamed(with([](Fitted& f) { f.options.sunDistance = .1f; }), "sunDistance");
    requireNamed(with([](Fitted& f) { f.options.sunDistance = .05f; }), "sunDistance");
    requireNamed(with([](Fitted& f) { f.options.sunDistance = -3; }), "sunDistance");
    requireNamed(with([](Fitted& f) { f.options.sunDistance = NAN; }), "sunDistance");
    requireNamed(with([](Fitted& f) { f.options.sunDistance = INFINITY; }), "sunDistance");
    requireNamed(with([](Fitted& f) { f.options.sunSplit = NAN; }), "sunSplit");
    requireNamed(with([](Fitted& f) { f.options.sunSplit = 1.5f; }), "sunSplit");
    requireNamed(with([](Fitted& f) { f.options.directional = false; }), "directional");
    requireNamed(with([](Fitted& f) { f.options.refineDirectional = true; }), "refineDirectional");
    requireNamed([] { (void)sunSplits(0, .1f, 10, .5f); }, "cascades");
    requireNamed([] { (void)sunSplits(5, .1f, 10, .5f); }, "cascades");
    requireNamed([] { (void)sunSplits(2, 10, 10, .5f); }, "sunDistance");
    rejects([] {
        Fitted f;
        f.view.viewProjection = f.camera.projection() * f.camera.view();
        f.set.build(f.count, f.size, f.options, f.scene, f.instances, f.states, {}, f.sun, {}, {}, 1, f.view);
    });
    // Too few pages for four roots: named when it is first known and again at the frame.
    requireNamed(with([](Fitted& f) { f.count = 3; }), "Quality::shadowPages (3)");
    requireNamed([] { (void)requirePages(3, Options::sun(4, 150), {}); }, "4 sun cascades");
    {
        const Light spot{.position = {0, 5, 0}, .range = 10, .intensity = vec3(10), .direction = {0, -1, 0},
                                 .outer = .5f, .inner = .3f};
        auto options = Options::sun(3, 80);
        options.lights = {0};
        requireNamed([&] { (void)requirePages(3, options, std::span(&spot, 1)); }, "1 for light 0");
        require(requirePages(4, options, std::span(&spot, 1)) == 4, "A spot and three cascades need four pages");
    }
    // A near plane beyond the distance names both.
    requireNamed(with([](Fitted& f) { f.options.sunDistance = 1; f.camera.nearClip = 2; }), "near plane");
    // The helper asks for whole cascade pages only.
    {
        Fitted g;
        g.options = Options::sun(4, 150);
        const auto table = g.build();
        require(table[1] == 1 && g.set.stats().pages == 4, "Options::sun created fine pages");
    }
    // A failed build leaves no stale table, then the next valid build recovers.
    Fitted f;
    f.build();
    f.options.sunDistance = NAN;
    rejects([&] { f.build(); });
    require(f.set.words().empty(), "Stale table after a failed fitted build");
    f.options.sunDistance = 150;
    require(!f.build().empty() && f.set.stats().updates == 4, "Fitted cascades did not recover");
    // The nested cascades leave the fitted words zero.
    f.options.sunDistance = 0;
    const auto table = f.build();
    for (uint32_t w = 4; w < detail::SOURCE; ++w)
        require(!table[table[4] + w], "Nested cascades wrote fitted words");
    // A 1024 pool holds 14 pages within the budget.
    require(capacity(1024) == 14 && residentBytes(14, 1024) < (64u << 20), "Wrong 1024 page capacity");
    rejects([] { validate(15, 1024, {}); });
}
// The shader's choice for one point: the first cascade that holds it in xy and depth, and
// the blend toward the next inside the outer 15% (shadow-pages.slang, pageVisibility).
struct Pick {
    int index;
    float blend;
};
Pick pick(Fitted& f, vec3 p, uint32_t faces) {
    float blend = 0;
    int previous = -1;
    for (uint32_t i = 0; i < faces; ++i) {
        const auto clip = f.face(i) * glm::vec4(p, 1);
        const float edge = std::max({std::abs(clip.x), std::abs(clip.y), std::abs(2 * clip.z / clip.w - 1)});
        if (edge > 1 && blend > 0)
            return {previous, 0};
        if (edge > 1)
            continue;
        if (blend > 0)
            return {previous, blend};
        if (edge <= .85f || i + 1 == faces)
            return {int(i), 0};
        previous = int(i);
        blend = glm::smoothstep(.85f, 1.f, edge);
    }
    return {-1, 0};
}

// A 480 m ground, posts and a long beam under a 35 degree sun, as kit-check draws them.
Fitted reachScene() {
    Fitted f;
    f.scene = {};
    f.instances.clear();
    f.states.clear();
    f.scene.materials.emplace_back();
    f.add({-240, -.01f, -240}, {240, 0, 240});
    const float post[]{2, 10, 40, 120}, bearing[]{35, -15, 8, -4};
    for (int i = 0; i < 4; ++i) {
        const float b = glm::radians(bearing[i]);
        const vec3 c(post[i] * std::sin(b), 0, -post[i] * std::cos(b));
        f.add(c - vec3(1, 0, 1), c + vec3(1, 10, 1));
    }
    f.add({5, 6, 4.5f}, {165, 7, 7.5f});
    f.sun = glm::normalize(vec3(.52652f, .57358f, .62748f));
    f.options = Options::sun(4, 160);
    return f;
}

void fittedSeams() {
    // From eye height in every direction, ground points pass from one cascade to the next
    // only through a blend band, never by a hard switch, toward and away from the sun.
    for (int heading = 0; heading < 360; heading += 45) {
        auto f = reachScene();
        const float yaw = glm::radians(float(heading)), down = glm::radians(10.f);
        f.camera = {{0, 1.7f, 0}, vec3(std::sin(yaw) * std::cos(down), -std::sin(down), -std::cos(yaw) * std::cos(down)),
                    .9f, 16.f / 9, .1f, 500};
        f.build();
        int hard = 0, depth = 0;
        for (int ray = -20; ray <= 20; ++ray) {
            const float b = yaw + float(ray) * .035f;
            Pick last{-2, 0};
            for (float d = .5f; d < 150; d += .05f) {
                const vec3 p(d * std::sin(b), 0, -d * std::cos(b));
                const auto now = pick(f, p, 4);
                if (last.index >= 0 && now.index >= 0 && now.index != last.index && !last.blend && !now.blend)
                    ++hard;
                last = now;
                // The depth range holds every receiver in the square, clear of the depth band.
                for (uint32_t i = 0; i < 4; ++i) {
                    const auto clip = f.face(i) * glm::vec4(p, 1);
                    if (std::max(std::abs(clip.x), std::abs(clip.y)) <= 1 && std::abs(2 * clip.z - 1) > .85f)
                        ++depth;
                }
            }
        }
        if (hard || depth)
            throw std::runtime_error("At heading " + std::to_string(heading) + ", " + std::to_string(hard) +
                                     " hard cascade switches and " + std::to_string(depth) +
                                     " ground points near a cascade's depth limit");
    }
}

void fittedCost() {
    const auto look = [](vec3 eye, float yaw) {
        return Perspective{eye, glm::normalize(vec3(std::sin(yaw), -.15f, -std::cos(yaw))), .9f, 16.f / 9, .1f, 400};
    };
    const auto frame = [](Fitted& f, const Perspective& camera, uint32_t id) {
        f.camera = camera;
        f.view.viewProjection = camera.projection() * camera.view();
        f.set.build(f.count, f.size, f.options, f.scene, f.instances, f.states, {}, f.sun, {}, {}, 1, f.view,
                    &f.camera, id);
        return f.set.stats();
    };
    // (a) One still view with still casters draws nothing after its first frame.
    {
        auto f = reachScene();
        frame(f, look({0, 1.7f, 0}, 0), 0);
        const auto still = frame(f, look({0, 1.7f, 0}, 0), 0);
        require(still.updates == 0 && still.hits == 4, "(a) A still view redrew its cascades");
    }
    // (b) Two still views keep their own pages in a pool of eight.
    {
        auto f = reachScene();
        f.count = 8;
        const auto a = look({0, 1.7f, 0}, 0), b = look({30, 5, 10}, 1);
        require(frame(f, a, 0).updates == 4 && frame(f, b, 1).updates == 4, "(b) First frames must draw");
        for (int i = 0; i < 3; ++i)
            require(frame(f, a, 0).updates == 0 && frame(f, b, 1).updates == 0, "(b) Two still views redrew");
        // In a pool of four they take turns and redraw.
        auto g = reachScene();
        g.count = 4;
        frame(g, a, 0), frame(g, b, 1);
        require(frame(g, a, 0).updates == 4, "(b) A pool of four cannot hold two views");
    }
    // (c) An animated caster redraws only the cascades its padded bounds reach. Each coarser
    // cascade holds the region of the finer ones near the camera, so one caster 130 m ahead
    // reaches the last cascade alone, and one 3 m ahead reaches all of them.
    // (d) Outside every cascade it redraws none.
    for (const auto& [at, expected] : {std::pair(vec3(0, 0, -130), 1u), std::pair(vec3(0, 0, -3), 4u),
                                       std::pair(vec3(230, 0, 230), 0u)}) {
        auto f = reachScene();
        const auto actor = f.add(at - vec3(.2f, 0, .2f), at + vec3(.2f, .8f, .2f));
        f.states[actor].dynamic = true;
        const auto camera = look({0, 1.7f, 0}, 0);
        frame(f, camera, 0);
        const auto still = frame(f, camera, 0);
        uint32_t reach = 0, drawn = 0;
        for (uint32_t i = 0; i < 4; ++i) {
            const engine::render::Frustum page(detail::crop(f.face(i), f.size, 1, 0, 0));
            reach += detail::reaches(page, engine::render::Bounds{at + vec3(0, .4f, 0), vec3(.2f, .4f, .2f)}, true, true);
        }
        for (const auto& update : f.set.updates())
            drawn += std::ranges::count(update.draws, actor);
        const auto counts = " (" + std::to_string(still.updates) + " updates, reaches " + std::to_string(reach) + ")";
        require(still.updates == expected && reach == expected && drawn == expected,
                ("(c, d) An animated caster redrew cascades it cannot reach" + counts).c_str());
    }
}

// What each page of the pool holds after every update so far.
struct Atlas {
    std::map<uint32_t, std::vector<unsigned>> pages, second;
    void take(const Fitted& f) {
        for (const auto& update : f.set.updates()) {
            auto& page = pages[update.slot];
            if (update.clears())
                page = update.draws;
            if (update.saves())
                second[update.slot] = page;
            else if (update.still == Still::load)
                page = second.at(update.slot);
            page.insert(page.end(), update.movers.begin(), update.movers.end());
        }
    }
    bool holds(Fitted& f, uint32_t cascade, unsigned id) {
        const auto table = f.set.words();
        const auto slot = table[table[4] + detail::SOURCE + cascade * table[7] + 16];
        require(slot != 0, "A cascade has no page");
        const auto& draws = pages.at(slot - 1);
        return std::ranges::find(draws, id) != draws.end();
    }
};

// Readers::surfaces and Readers::view leave a caster out only where no point they read could
// show its shadow. Checked against the shader's choice of cascade at random points, with the
// pages as the pool holds them while the camera moves, stops, creeps and jumps.
void fittedReaders() {
    std::mt19937 random(7);
    const auto any = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(random); };
    uint64_t looked = 0, shaded = 0, drawn = 0, whole = 0;
    for (const auto readers : {Readers::surfaces, Readers::view})
        for (int trial = 0; trial < 16; ++trial) {
            Fitted f;
            f.readers = readers;
            f.set = Set(trial >= 8); // The second half keeps what stands still apart.
            f.options.cascades = trial % 4 + 1;
            f.options.sunDistance = trial % 2 ? 60.f : 150.f;
            f.size = trial % 3 ? 1024 : 256;
            if (trial == 5)
                f.camera.orthoHeight = 40;
            // Every third trial looks down from a height, where the ground limits what counts.
            const float pitch = trial % 3 ? .12f : .9f;
            if (trial % 3 == 0)
                f.camera.eye.y = 14;
            f.sun = glm::normalize(vec3(any(-1, 1), any(.15f, 1), any(-1, 1)));
            std::vector<unsigned> movers;
            for (int i = 0; i < 220; ++i) {
                // Small ones as well, high and low. A large box hides a limit that is a little wrong.
                const bool small = i % 2 != 0;
                const vec3 at(any(-90, 90), i % 9 && !small ? 0.f : any(0, 25), any(-90, 90));
                const vec3 half = vec3(any(.1f, 2), any(.1f, 5), any(.1f, 2)) * (small ? .1f : 1.f);
                const auto id = f.add(at - vec3(half.x, 0, half.z), at + vec3(half.x, 2 * half.y, half.z));
                f.states[id].castsShadow = i % 17 != 0;
                if (i % 20 == 0) {
                    f.states[id].dynamic = i % 40 == 0;
                    f.states[id].moves = i % 60 != 0; // Some move without saying so.
                    movers.push_back(id);
                }
            }
            Fitted all = f;
            all.readers = Readers::anywhere;
            Atlas atlas, complete;
            float yaw = any(0, 6);
            for (int step = 0; step < 90; ++step) {
                // Turn, stand still, creep by less than a texel, walk, jump.
                const int act = step / 15;
                yaw += act == 0 ? .03f : act == 2 ? .0004f : act == 4 && step % 5 == 0 ? 1.3f : 0.f;
                f.camera.forward = glm::normalize(vec3(std::sin(yaw), any(-.001f, .001f) * float(act == 0) - pitch, -std::cos(yaw)));
                if (act == 3)
                    f.camera.eye += f.camera.forward * vec3(.12f, 0, .12f);
                if (act != 1 || step % 2)
                    for (const auto id : movers)
                        f.instances[id].world[3] += glm::vec4(any(-.2f, .2f), 0, any(-.2f, .2f), 0);
                if (step == 70)
                    f.states[movers[0]].castsShadow = !f.states[movers[0]].castsShadow;
                all.camera = f.camera;
                all.instances = f.instances;
                all.states = f.states;
                f.build();
                all.build();
                atlas.take(f), complete.take(all);
                require(std::ranges::equal(f.set.words(), all.set.words()), "Leaving casters out moved a cascade");
                drawn += f.set.stats().draws;
                whole += all.set.stats().draws;
                const auto faces = f.set.words()[f.set.words()[4] + 1];
                const auto ground = [&](vec3 p) { return readers == Readers::view || p.y >= -.1f; };
                const auto side = glm::normalize(glm::cross(f.camera.forward, f.camera.up)), up = glm::cross(side, f.camera.forward);
                const auto lens = f.camera.halfExtent();
                for (int sample = 0; sample < 240; ++sample) {
                    // Half of the points lie on the ground or on a box, where the surfaces are.
                    const float depth = f.camera.nearClip + (f.options.sunDistance - f.camera.nearClip) * std::pow(any(0, 1), 2.f);
                    const float scale = f.camera.orthographic() ? 1 : depth;
                    // A third of them at the edge of the picture, where a view that is too narrow shows.
                    glm::vec2 at(any(-1, 1), any(-1, 1));
                    if (sample % 3 == 0)
                        at[sample % 2] = std::copysign(1.f, at[sample % 2]);
                    vec3 p = f.camera.eye + f.camera.forward * depth + side * (at.x * lens.x * scale) + up * (at.y * lens.y * scale);
                    if (sample % 2 && p.y < 0 && !f.camera.orthographic())
                        p = f.camera.eye + (p - f.camera.eye) * (f.camera.eye.y / (f.camera.eye.y - p.y));
                    if (!ground(p))
                        continue;
                    const auto chosen = pick(f, p, faces);
                    if (chosen.index < 0)
                        continue;
                    for (int i = chosen.index; i <= chosen.index + int(chosen.blend > 0); ++i) {
                        // The filter reads up to GUARD texels to each side of the ray to the sun.
                        const float width = 2 / glm::length(vec3(glm::transpose(f.face(uint32_t(i)))[0]));
                        const float reach = std::sqrt(2.f) * float(GUARD) * width / float(f.size - 2 * GUARD);
                        for (unsigned id = 0; id < f.instances.size(); ++id) {
                            if (!f.states[id].castsShadow)
                                continue;
                            const auto& d = f.scene.draws[id];
                            const vec3 at = p - vec3(f.instances[id].world[3]);
                            const vec3 one = (d.minimum - reach - at) / f.sun, two = (d.maximum + reach - at) / f.sun;
                            const vec3 enter = glm::min(one, two), leave = glm::max(one, two);
                            ++looked;
                            if (std::max({enter.x, enter.y, enter.z, 0.f}) > std::min({leave.x, leave.y, leave.z}))
                                continue;
                            ++shaded;
                            // Beyond the edge of the map a whole page has no caster either.
                            require(atlas.holds(f, uint32_t(i), id) || !complete.holds(all, uint32_t(i), id),
                                    "A cascade lost a caster whose shadow is in view");
                        }
                    }
                }
            }
        }
    require(shaded > 10000, "The reader test met too few shadows");
    require(drawn < whole * 3 / 4, "Readers::surfaces and Readers::view hardly leave anything out");
    std::cout << shaded << " shadows of " << looked << " lookups kept, " << drawn << " casters drawn instead of " << whole << '\n';
}

void fittedReaderCache() {
    const auto still = Perspective{{0, 1.7f, 0}, glm::normalize(vec3(0, -.15f, -1)), .9f, 16.f / 9, .1f, 400};
    // (a) A still view fills its pages once, with every caster, and draws nothing more.
    {
        auto f = reachScene(), all = reachScene();
        f.camera = all.camera = still;
        f.readers = Readers::surfaces;
        f.build(), all.build();
        require(f.set.stats().draws == all.set.stats().draws && !f.set.stats().skipped, "(a) A first page must be whole");
        f.build();
        require(!f.set.stats().updates, "(a) A still view redrew its cascades");
    }
    // (b) A character beside the player leaves the far cascades alone after a few frames.
    {
        auto f = reachScene();
        f.camera = still;
        f.readers = Readers::surfaces;
        const auto actor = f.add({-.3f, 0, -3.3f}, {.3f, 1.8f, -2.7f});
        f.states[actor].dynamic = true;
        for (int i = 0; i < 6; ++i)
            f.build();
        require(f.set.stats().updates > 0 && f.set.stats().updates < 4, "(b) A character still redraws every cascade");
        // A pipeline that starts to read the pages elsewhere gets whole pages at once.
        f.readers = Readers::anywhere;
        f.build();
        Atlas atlas;
        atlas.take(f);
        for (uint32_t i = 0; i < 4; ++i)
            if (atlas.pages.size() == 4)
                require(atlas.holds(f, i, actor), "(b) A page for all readers lacks a caster");
        require(atlas.pages.size() == 4, "(b) A page was kept without all its casters");
    }
    // (c) Two views never share a page, whichever casters each one needs.
    {
        auto f = reachScene();
        f.readers = Readers::surfaces;
        f.count = 8;
        auto other = still;
        other.forward = glm::normalize(vec3(0, -.15f, 1));
        std::map<uint32_t, uint32_t> owners;
        for (int i = 0; i < 24; ++i) {
            f.viewId = uint32_t(i & 1);
            f.camera = i & 1 ? other : still;
            f.camera.eye.x += .1f * float(i / 2);
            f.build();
            for (const auto& update : f.set.updates()) {
                const auto [at, fresh] = owners.try_emplace(update.slot, f.viewId);
                require(fresh || at->second == f.viewId, "(c) A view drew into a page of another");
            }
        }
        require(f.set.stats().skipped > 0, "(c) Views that take turns leave nothing out");
    }
}

// What each page and its second layer hold after the steps of every update, with the pose that each
// caster had when it was drawn. As a backend keeps them.
struct Layers {
    using Drawn = std::map<unsigned, glm::mat4>;
    struct Page {
        glm::mat4 matrix{0};
        Drawn page, second;
        std::vector<unsigned> moving; // In `page`.
    };
    std::map<uint32_t, Page> pages;
    void take(const Set& set, const std::vector<Instance>& instances) {
        for (const auto& update : set.updates()) {
            auto& at = pages[update.slot];
            const auto draw = [&](const std::vector<unsigned>& ids) {
                for (const auto id : ids)
                    require(at.page.emplace(id, instances[id].world).second, "A caster was drawn twice into one page");
            };
            if (update.clears())
                at.matrix = update.matrix, at.page.clear(), at.moving.clear(), draw(update.draws);
            else
                require(update.draws.empty() && at.matrix == update.matrix, "A kept page changed its projection");
            if (update.saves())
                require(at.moving.empty(), "Something that moves went into the still layer"), at.second = at.page;
            else if (update.still == Still::load)
                at.page = at.second, at.moving.clear();
            draw(update.movers);
            at.moving.insert(at.moving.end(), update.movers.begin(), update.movers.end());
        }
    }
};

// With what stands still kept apart each page holds the same casters, each in its latest pose, as a page
// that is drawn new for this view alone. It never costs more draws than a Set that keeps nothing apart.
// Each page draws the simplest version whose error stays below the limit in its own texels.
void ownDetail() {
    static constexpr std::array<engine::render::MeshLevel, 3> levels{{{1000, 18, .004f}, {2000, 9, .03f}, {3000, 3, .2f}}};
    Fitted f;
    f.scene.indices.resize(4000);
    const auto far = f.add({-3, 0, -60}, {-1, 3, -58});
    const auto detailed = [&](unsigned id, float texels, uint32_t shift = 0) {
        f.states[id].levels = levels;
        f.states[id].levelShift = shift;
        f.states[id].levelError = texels;
    };
    detailed(1, .5f);
    detailed(far, .5f, 100);
    f.build();
    require(f.set.updates().size() == 4, "Expected four new cascades");
    std::array<uint32_t, 2> before{UINT32_MAX, UINT32_MAX};
    unsigned seen = 0, simpler = 0;
    for (uint32_t i = 0; i < 4; ++i) {
        const auto& page = f.set.updates()[i];
        const float texel = 2 / (glm::length(glm::vec3(glm::transpose(page.matrix)[0])) * float(f.size));
        require(!page.ranges.empty(), "A page with detailed casters names their triangles");
        for (const auto id : page.draws) {
            const auto& range = page.ranges[id];
            require(range.material == f.scene.draws[id].material && range.minimum == f.scene.draws[id].minimum,
                    "A page changed more than the triangles");
            if (id == 0) {
                require(range.firstIndex == 0 && range.indexCount == 36, "A plain caster changed");
                continue;
            }
            auto want = f.scene.draws[id].indexCount, first = f.scene.draws[id].firstIndex;
            for (const auto& level : levels)
                if (level.error <= .5f * texel)
                    want = level.indexCount, first = level.firstIndex + (id == far ? 100 : 0);
            require(range.indexCount == want && range.firstIndex == first, "Wrong version for the size of a texel");
            auto& last = before[id == far];
            require(want <= last, "A coarser cascade drew a finer version");
            last = want;
            ++seen;
            simpler += want != 36;
        }
    }
    require(seen >= 4 && simpler >= 2, "The test did not reach a simpler version");
    f.build();
    require(f.set.updates().empty(), "Unchanged versions redrew a page");
    // The camera's own choice says nothing about a page.
    f.states[1].firstIndex = 1000;
    f.states[1].indexCount = 18;
    f.build();
    require(f.set.updates().empty(), "The camera's choice redrew a sun page");
    // Another limit does, and so does a larger copy.
    f.states[1].levelError = 0;
    f.build();
    require(!f.set.updates().empty(), "A new limit kept the old shadow");
    for (const auto& page : f.set.updates())
        for (const auto id : page.draws)
            if (id == 1)
                require(page.ranges[1].indexCount == 36, "Without an allowed error every triangle draws");
    // A lamp's page measures at the caster's nearest point.
    Fixture lamp;
    lamp.scene.indices.resize(4000);
    lamp.options = {.lights = {0}, .directional = false, .point = false};
    lamp.options.allPages = true;
    const auto range = [&](float height) {
        lamp.set.reset();
        lamp.instances[1].world[3].z = height;
        lamp.states[1].levels = levels;
        lamp.states[1].levelError = 1;
        lamp.build();
        for (const auto& page : lamp.set.updates())
            for (const auto id : page.draws)
                if (id == 1)
                    return page.ranges[1].indexCount;
        throw std::runtime_error("The lamp lost its caster");
    };
    require(range(1.2f) == 36, "A caster around the lamp keeps every triangle");
    require(range(-1.f) < 36, "A caster far from the lamp draws a simpler version");
    f.scene.indices.resize(3000);
    f.states[1].levelError = .5f;
    rejects([&] { f.build(); });
    // Without versions a page names nothing and the camera's choice stays in force.
    Fitted plain;
    plain.build();
    for (const auto& page : plain.set.updates())
        require(page.ranges.empty(), "A plain scene copied its draws");
}

void stillLayers() {
    std::mt19937 random(11);
    const auto any = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(random); };
    uint64_t compared = 0, kept = 0, apart = 0, together = 0;
    for (int trial = 0; trial < 12; ++trial) {
        // A change of State::moves draws a page in full, which a plain set does not.
        const bool fitted = trial % 3 == 0, toggled = trial % 4 == 3;
        Fixture near;
        Fitted far;
        auto& instances = fitted ? far.instances : near.instances;
        auto& states = fitted ? far.states : near.states;
        const float room = fitted ? 30.f : 1.5f, scale = fitted ? 1.f : .06f;
        near.options.divisions = trial % 2 ? 2 : 1;
        far.count = 8;
        const auto add = [&] {
            const vec3 at(any(-room, room), any(-room, room), fitted ? any(-60, 0) : any(.1f, .9f)), half(scale);
            fitted ? void(far.add(at - half, at + half)) : near.add(at - half, at + half);
        };
        for (int i = 0; i < 40; ++i)
            add();
        const auto first = instances.size() - 6;
        for (auto i = first; i < instances.size(); ++i)
            (i % 2 ? states[i].dynamic : states[i].moves) = true;
        Set live(true), plain;
        Layers layers;
        for (int frame = 0; frame < 160; ++frame) {
            const bool calm = frame % 40 < 20; // Only what may move does.
            for (auto i = first; i < first + 6; ++i)
                if (frame % 7)
                    instances[i].world[3] += glm::vec4(vec3(any(-.1f, .1f), any(-.1f, .1f), 0) * room * .2f, 0);
            if (!calm) {
                const auto id = size_t(any(1, float(instances.size()) - .01f));
                const float what = any(0, 6);
                if (what < 1)
                    instances[id].world[3].x += any(-.2f, .2f) * room;
                else if (what < 2 && toggled)
                    states[id].moves = !states[id].moves;
                else if (what < 3)
                    states[id].visible = !states[id].visible;
                else if (what < 4)
                    ++states[id].revision;
                else if (what < 4.5f)
                    add();
                else if (what < 5)
                    near.sun.y = far.sun.y = any(.1f, .5f);
            }
            // Two cameras take turns. Each keeps its own fitted cascades in the pool.
            const auto view = uint32_t(fitted ? frame % 2 : 0);
            auto camera = far.camera;
            camera.eye.x += 4 * float(view);
            far.view.viewProjection = camera.projection() * camera.view();
            const auto build = [&](Set& set) {
                fitted ? set.build(far.count, far.size, far.options, far.scene, instances, states, {}, far.sun, {}, {}, 1,
                                   far.view, &camera, view)
                       : set.build(near.count, near.size, near.options, near.scene, instances, states, near.sources, near.sun,
                                   near.point, near.focus, near.extent, near.view);
            };
            Set fresh(true);
            build(live), build(plain), build(fresh);
            Layers whole;
            layers.take(live, instances), whole.take(fresh, instances);
            const auto stats = live.stats();
            require(stats.updates == live.updates().size() && stats.updates + stats.hits == stats.pages, "Wrong still layer statistics");
            require(toggled || stats.draws <= plain.stats().draws, "Keeping what stands still apart drew more");
            require(!plain.stats().kept && std::ranges::none_of(plain.updates(), [](const Update& u) { return u.still != Still::none; }),
                    "A plain set asked for a second layer");
            kept += stats.kept, apart += stats.draws, together += plain.stats().draws;
            // Follow the same address through both tables.
            const auto table = live.words(), expected = fresh.words();
            require(table.size() == expected.size(), "Keeping what stands still apart changed the table");
            for (size_t entry = 4; entry < detail::HEADER + expected[6]; ++entry) {
                const auto base = expected[entry];
                if (entry == 6 || entry == 7 || !base)
                    continue;
                for (uint32_t i = 0; i < expected[base + 1]; ++i) {
                    const auto face = base + detail::SOURCE + i * expected[7];
                    for (uint32_t at = face + 16; at < face + expected[7]; at = at == face + 16 ? face + detail::FACE : at + 1) {
                        require(!table[at] == !expected[at], "Keeping what stands still apart changed the choice of pages");
                        if (!table[at])
                            continue;
                        const auto &held = layers.pages.at(table[at] - 1), &wanted = whole.pages.at(expected[at] - 1);
                        require(held.matrix == wanted.matrix && held.page == wanted.page, "A page holds an old pose or lost a caster");
                        ++compared;
                    }
                }
            }
            // Only what cannot reach a page is missing from it.
            for (const auto& update : fresh.updates()) {
                const engine::render::Frustum volume(update.matrix);
                for (unsigned id = 0; id < instances.size(); ++id) {
                    if (!states[id].visible || !states[id].castsShadow || whole.pages.at(update.slot).page.contains(id))
                        continue;
                    const auto& d = (fitted ? far.scene : near.scene).draws[id];
                    const auto box = engine::render::worldBounds(d.minimum, d.maximum, instances[id].world);
                    require(!volume.intersects({box.center, box.half * (states[id].dynamic ? 1.9f : 1.f)}),
                            "A page lacks a caster that reaches it");
                }
            }
        }
    }
    require(kept > 1000 && apart * 3 < together * 2, "The still layer was hardly used");
    std::cout << compared << " pages compared, " << kept << " kept what stands still, " << apart << " casters drawn instead of "
              << together << '\n';
}

// One body that moves costs the same in a small and in a large place.
void stillCost() {
    std::array<uint32_t, 2> cost{};
    for (int large = 0; large < 2; ++large) {
        Fitted f;
        f.set = Set(true);
        for (int i = 0; i < (large ? 2000 : 20); ++i) {
            const vec3 at(float(i % 50) - 25, 0, -float(i / 50) - 5);
            f.add(at - vec3(.3f, 0, .3f), at + vec3(.3f, 2, .3f));
        }
        const auto body = f.add({2, 0, -8}, {3, 2, -7});
        f.states[body].moves = true;
        f.build(), f.build();
        require(!f.set.stats().updates, "A body at rest redrew its pages");
        for (int frame = 0; frame < 5; ++frame) {
            f.instances[body].world[3].x += .05f;
            f.build();
            cost[size_t(large)] = f.set.stats().draws;
            require(frame ? f.set.stats().kept == f.set.stats().updates : !f.set.stats().kept, "A page did not keep what stands still");
        }
        // It leaves. The pages go back to what stands still, without a draw.
        f.instances[body].world[3].x += 5000;
        f.build();
        require(f.set.stats().updates && !f.set.stats().draws, "A body that left still costs a draw");
        f.build();
        require(!f.set.stats().updates, "An empty layer is copied again");
        // What stands still changes: one full draw, and then again only the body.
        f.instances[body].world[3].x -= 5000;
        f.build();
        f.instances[2].world[3].y += .5f;
        f.build();
        require(!f.set.stats().kept && f.set.stats().draws > f.set.stats().updates, "A changed place kept its old depth");
    }
    require(cost[0] && cost[0] == cost[1], "The place around a body changes what it costs");
}
// Options::sunReach: two more maps around the camera, for what stands still beyond the cascades.
void wideReach() {
    const auto look = [](vec3 eye, float yaw) {
        return Perspective{eye, glm::normalize(vec3(std::sin(yaw), -.15f, -std::cos(yaw))), .9f, 16.f / 9, .1f, 1000};
    };
    const auto frame = [](Fitted& f, const Perspective& camera, Readers readers = Readers::surfaces) {
        f.camera = camera;
        f.view.viewProjection = camera.projection() * camera.view();
        f.set.build(f.count, f.size, f.options, f.scene, f.instances, f.states, {}, f.sun, {}, {}, 1, f.view, &f.camera, 0,
                    readers);
        return f.set.stats();
    };
    const auto page = [](Fitted& f, uint32_t cascade) {
        const auto table = f.set.words();
        return table[table[4] + detail::SOURCE + cascade * table[7] + 16] - 1;
    };
    // The update of a wide map in this frame, or null if it kept its depth.
    const auto drawn = [&](Fitted& f, uint32_t map = 5) -> const Update* {
        for (const auto& update : f.set.updates())
            if (update.slot == page(f, map))
                return &update;
        return nullptr;
    };
    const auto either = [&](Fitted& f) { return drawn(f, 4) ? drawn(f, 4) : drawn(f); };
    const auto wide = [] {
        auto f = reachScene();
        f.options.sunReach = 400;
        f.count = 6;
        return f;
    };
    const auto has = [](const Update* update, unsigned id) {
        return update && std::ranges::find(update->draws, id) != update->draws.end();
    };
    // The second covers `sunReach` metres around the camera in every direction, whatever the camera looks at. The
    // first lies as far between it and the cascades.
    for (float yaw : {0.f, 1.1f, 2.9f}) {
        auto f = wide();
        frame(f, look({13, 1.7f, -31}, yaw));
        const auto table = f.set.words();
        require(table[table[4] + 1] == 6 && table[table[4] + 4] == 3, "The wide maps are not marked");
        require(f.set.stats().pages == 6, "The wide maps need two pages");
        for (int i = 0; i < 64; ++i) {
            const float a = float(i) * .0981748f;
            for (const auto& [map, metres] : {std::pair(4u, std::sqrt(160.f * 400.f)), std::pair(5u, 400.f)}) {
                const auto clip = f.face(map) * glm::vec4(f.camera.eye + metres * vec3(std::sin(a), 0, std::cos(a)), 1);
                require(std::abs(clip.x) <= WIDE_FADE && std::abs(clip.y) <= WIDE_FADE && clip.z >= 0 && clip.z <= 1,
                        "A wide map does not reach as far as it says");
            }
        }
    }
    // Turning on the spot keeps it. It holds every caster, also those the camera does not see.
    {
        auto f = wide();
        // A valley away from the sun, in view only for a part of the turn. The map has to reach down there all the time.
        const auto valley = f.add({-530, -391, -634}, {-510, -390, -614});
        f.states[valley].castsShadow = false;
        frame(f, look({0, 1.7f, 0}, 0));
        const auto* first = drawn(f);
        require(first && first->draws.size() == f.instances.size() - 1, "The wide map left out a caster that stands still");
        for (int i = 1; i < 120; ++i) {
            const auto stats = frame(f, look({0, 1.7f, 0}, .1f * float(i)));
            require(!either(f), "Turning drew a wide map again");
            require(i < 2 || stats.updates > 0, "Turning did not move the cascades, so this shows nothing");
        }
    }
    // Walking moves it in large steps, and a camera that sways on the edge of a step does not.
    {
        auto f = wide();
        int updates = 0;
        for (int i = 0; i < 2000; ++i) { // 1 km at 5 m/s and 10 frames a second.
            frame(f, look({.5f * float(i), 1.7f, 0}, 0));
            updates += drawn(f) != nullptr;
            const auto ahead = f.face(5) * glm::vec4(f.camera.eye + vec3(400, 0, 0), 1);
            require(std::max(std::abs(ahead.x), std::abs(ahead.y)) <= WIDE_FADE, "Walking left the wide map behind");
        }
        require(updates > 1 && updates <= 40, ("Walking drew the wide map again " + std::to_string(updates) + " times").c_str());
        for (float at = 0; at < 60; at += .25f) {
            auto g = wide();
            frame(g, look({at, 1.7f, 0}, 0));
            for (int i = 0; i < 8; ++i) {
                frame(g, look({at + (i % 2 ? .4f : -.4f), 1.7f, 0}, 0));
                require(!either(g), "A camera that sways drew a wide map again");
            }
        }
    }
    // Something that moves is left out, near or far, and never draws it again. One step of something
    // that is not marked as moving does, once.
    for (const float at : {-3.f, -300.f}) {
        auto f = wide();
        const auto body = f.add({-.2f, 0, at}, {.2f, 1.8f, at + .4f}), car = f.add({4, 0, at}, {6, 1.5f, at + 4});
        const auto crate = f.add({8, 0, at}, {9, 1, at + 1});
        f.states[body].dynamic = f.states[car].moves = true;
        frame(f, look({0, 1.7f, 0}, 0));
        for (uint32_t map : {4u, 5u})
            require(!has(drawn(f, map), body) && !has(drawn(f, map), car) && has(drawn(f, map), crate),
                    "A wide map holds the wrong casters");
        for (int i = 0; i < 6; ++i) {
            f.instances[car].world[3].x += .3f;
            ++f.states[body].revision;
            frame(f, look({0, 1.7f, 0}, 0));
            require(!either(f), "Something that moves drew a wide map again");
        }
        f.instances[crate].world[3].x += .3f;
        frame(f, look({0, 1.7f, 0}, 0));
        require(has(drawn(f), crate), "A caster that was put elsewhere kept its old shadow");
        frame(f, look({0, 1.7f, 0}, 0));
        require(!drawn(f), "The wide map did not come to rest");
        // It starts to move: the map lets go of it. It comes to rest: the map takes it back.
        f.states[crate].moves = true;
        frame(f, look({0, 1.7f, 0}, 0));
        require(drawn(f) && !has(drawn(f), crate), "The wide map kept something that moves now");
        f.states[crate].moves = false;
        frame(f, look({0, 1.7f, 0}, 0));
        require(has(drawn(f), crate), "The wide map did not take back what rests");
    }
    // The cascades are the same with it and without it.
    {
        auto f = wide(), g = reachScene();
        g.count = 6;
        for (int i = 0; i < 20; ++i) {
            const auto camera = look({.7f * float(i), 1.7f, 0}, .05f * float(i));
            frame(f, camera), frame(g, camera);
            for (uint32_t c = 0; c < 4; ++c)
                require(f.face(c) == g.face(c), "The wide map changed a cascade");
            require(f.set.stats().skipped == g.set.stats().skipped, "The wide map changed which casters a cascade leaves out");
        }
        const auto table = g.set.words();
        require(table[table[4] + 1] == 4 && table[table[4] + 4] == 1, "Without a reach there is a wide map");
    }
    // Errors name the setting.
    const auto with = [&](auto change) {
        return [=] {
            auto f = wide();
            change(f);
            frame(f, look({0, 1.7f, 0}, 0));
        };
    };
    requireNamed(with([](Fitted& f) { f.options.sunReach = 100; }), "sunReach");
    requireNamed(with([](Fitted& f) { f.options.sunReach = -1; }), "sunReach");
    requireNamed(with([](Fitted& f) { f.options.sunReach = NAN; }), "sunReach");
    requireNamed(with([](Fitted& f) { f.options.sunReach = INFINITY; }), "sunReach");
    requireNamed(with([](Fitted& f) { f.options.sunDistance = 0; }), "sunReach");
    requireNamed(with([](Fitted& f) { f.count = 5; }), "2 wide sun maps");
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
    sharedViews(false);
    sharedViews(true);
    windowBesideTargets();
    restingViews();
    for (bool refine : {false, true}) {
        movingCoverage(false, refine);
        movingCoverage(true, refine);
    }
    fittedSplits();
    fittedCoverage();
    fittedSnapping();
    fittedReach();
    fittedErrors();
    fittedSeams();
    fittedCost();
    fittedReaders();
    fittedReaderCache();
    wideReach();
    ownDetail();
    stillLayers();
    stillCost();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
