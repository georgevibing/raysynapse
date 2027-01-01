// SPDX-License-Identifier: MIT
#pragma once

#include "../page-frame.hpp"
#include "../shelter.hpp"
#include "air-volume.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::gpu::passes::weather {

// Of the map of what keeps rain away. The program for a flash reads no picture.
inline constexpr std::array<rhi::Slot, 2> shelterSlots{{
    {.number = 3, .access = rhi::BindingAccess::sample, .place = 3, .texel = rhi::Texel::exact},
    {21, rhi::BindingAccess::storageReadWrite},
}};
inline constexpr std::array<rhi::Slot, 3> behindSlots{{
    {.number = 20, .access = rhi::BindingAccess::uniform, .place = 2, .block = true},
    {21, rhi::BindingAccess::storageWrite},
    {.number = 23, .access = rhi::BindingAccess::sample, .place = 10, .texel = rhi::Texel::exact},
}};
// What lights the drops, and with `distant` the shells around them. The first seven without shadow pages.
[[nodiscard]] constexpr std::array<rhi::Slot, 11> dropSlots(bool distant) {
    using enum rhi::BindingAccess;
    return {{
        {.number = 0, .access = uniform, .block = true}, // The camera of the scene.
        {.number = 3, .access = sample, .place = 4, .texel = rhi::Texel::exact},
        {.number = 5, .access = storageRead, .space = 1},
        {12, storageRead, 8},
        {.number = 20, .access = uniform, .place = 2, .block = true},
        {22, storageRead, 9},
        distant ? rhi::Slot{.number = 24, .access = store, .format = rhi::Format::rgba16f, .shape = rhi::Shape::layers} : rhi::Slot{21, storageWrite},
        {.number = 7, .access = storageRead, .place = 2, .space = 1},
        {.number = 8, .access = sample, .place = 3, .texel = rhi::Texel::depth, .shape = rhi::Shape::layers, .space = 1},
        {.number = 9, .access = sampler, .place = 1, .compare = true},
        {10, sampler, 2},
    }};
}
inline constexpr auto nearSlots = dropSlots(false), distantSlots = dropSlots(true);
inline constexpr std::array<rhi::Slot, 5> shownSlots{{
    {.number = 20, .access = rhi::BindingAccess::uniform, .place = 2, .block = true},
    {21, rhi::BindingAccess::storageRead, 9},
    {.number = 23, .access = rhi::BindingAccess::sample, .place = 10, .texel = rhi::Texel::exact},
    {.number = 24, .access = rhi::BindingAccess::sample, .place = 11, .shape = rhi::Shape::layers},
    {25, rhi::BindingAccess::sampler},
}};

// Rain, snow and shelter with Quality::weather only. Each view keeps a map of what stands above the ground around it, drawn
// from above like a shadow page. Its heights go into the air of the view, where every program of the camera reads them. See
// shaders/weather-rain.slang, detail::DropFrame and docs/rain-and-snow.md.
template<rhi::EffectDevice Gpu>
class Falling {
    using Source = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using Buffer = typename Gpu::Buffer;
    using Change = rhi::Change<Gpu>;
    using State = rhi::State;
    using Volume = AirVolume<Gpu>;

  public:
    // What a view lends for the light on its drops. The pages only when it has them.
    struct Loans {
        Source frame, lights, air; // The first one has the constants of the camera.
        Lent normals;
        Source pageTable;
        Lent pageDepth;
        std::optional<Lent> sky; // Its first bytes give the light from all around, which only the graphics card knows.
    };
    // What roof() did in this frame.
    struct Mapped {
        bool drawn = false, shaded = false;
        [[nodiscard]] bool any() const { return drawn || shaded; }
    };

    // `scenes`: one for each number of samples that a scene can have. `count`: views.
    void create(Gpu& gpu, std::span<const typename Gpu::SceneLayout> scenes, unsigned count, bool pages) {
        paged = pages;
        const auto lit = pages ? nearSlots.size() : 7;
        const auto close = std::span(nearSlots).first(lit), distant = std::span(distantSlots).first(lit);
        const auto program = [&](const char* file, const char* entry, const char* label, std::span<const rhi::Slot> slots) {
            return gpu.kernel({file, entry, label, slots, 0, rhi::Edge::clamp, rhi::Filter::nearest});
        };
        pack = program("weather-shelter", "csShelter", "Shelter", shelterSlots);
        squares = program("weather-squares", "csSquares", "Squares of shelter", shelterSlots);
        mask = program("weather-mask", "csMask", "Mask of shelter", shelterSlots);
        flash = program("weather-shade", "csShade", "Shade of lightning", shelterSlots);
        sample = program("weather-behind", "csBehind", "Light behind drops", behindSlots);
        fall = program(pages ? "weather-drops-pages" : "weather-drops", "csDrops", "Drops", close);
        glow = program(pages ? "weather-veil-pages" : "weather-veil", "csVeil", "Light of distant drops", distant);
        const auto over = [&](const char* vs, const char* ps, const char* vertex, const char* pixel, const char* label, bool strip) {
            return gpu.screen({.vertex = vs, .pixel = ps, .vertexEntry = vertex, .pixelEntry = pixel, .label = label, .slots = shownSlots,
                               .target = rhi::Format::rgba16f, .blend = rhi::Blend::layer, .later = true, .needed = true, .corners = true, .strip = strip});
        };
        paint = over("weather-drops-vs", "weather-drops-ps", "vsDrop", "psDrop", "Drops", true);
        veil = over("weather-veil-vs", "weather-veil-ps", "vsVeil", "psVeil", "Distant drops", false);
        for (const auto& scene : scenes)
            horizons.push_back({unsigned(scene.samples), gpu.backdrop(scene, {"weather-sky-vs", "weather-sky-ps", "vsFogSky", "psFogSky", "Weather before the sky", true}, nullptr)});
        roofTables.create(gpu, count, 1, shelterSlots, 0);
        behindTables.create(gpu, count, 2, behindSlots, 0);
        nearTables.create(gpu, count, 1, close, 0);
        distantTables.create(gpu, count, 1, distant, 0);
        shownTables.create(gpu, count, 2, shownSlots, 0);
        views.resize(count);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }
    [[nodiscard]] std::uint64_t memory() const { return bytes; }

    // Memory for the map of a view or for its drops. The steps below ask for it as well. An API that has to know before a frame
    // records anything asks first.
    void reserveRoof(Gpu& gpu, unsigned index) {
        auto& view = views.at(index);
        if (!above) {
            above = gpu.image({.size = {detail::shelterAcross, detail::shelterAcross}, .format = rhi::Format::depth, .label = "Shelter"});
            bytes += 4ull * detail::shelterAcross * detail::shelterAcross;
        }
        if (!view.heights) {
            view.page = gpu.block({sizeof(detail::PageFrame), "Shelter constants"});
            view.heights = gpu.buffer({.bytes = detail::shelterBytes, .label = "Shelter of a view", .zeroed = true});
            view.blank = true;
            bytes += detail::shelterBytes;
        }
    }
    void reserveDrops(Gpu& gpu, unsigned index) {
        auto& view = views.at(index);
        if (!shine) { // The last of them.
            constexpr std::uint64_t many = std::uint64_t(detail::dropBytes) * detail::dropCapacity, light = 16ull * detail::behindAcross * detail::behindDown;
            falling = gpu.buffer({.bytes = many, .label = "Drops", .corners = true});
            behind = gpu.buffer({light, "Light behind drops"});
            shine = gpu.image({.size = {detail::veilAcross, detail::veilDown}, .format = rhi::Format::rgba16f, .label = "Light of distant drops",
                               .shape = rhi::Shape::layers, .depth = detail::veilShells});
            bytes += many + light + 8ull * detail::veilAcross * detail::veilDown * detail::veilShells;
        }
        if (!view.drops)
            view.drops = gpu.block({.bytes = sizeof(detail::DropFrame), .label = "Drop constants", .corners = true});
    }

    // Draws the map of what keeps rain away when the plan of a view asks for it, and finds what keeps the light of a flash away
    // when the strike, the heights or the metre of the eye are new. `draws` gets the open marks and the constants of a shadow
    // page, and draws what is in the map with the programs of one. `motion` is that of detail::PageFrame.
    Mapped roof(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned index, const detail::ShelterPlan::View& plan, const detail::FlashHead& strike,
              glm::vec3 eye, glm::vec2 motion, const auto& draws) {
        auto& view = views.at(index);
        detail::ShadeHeld shade = view.shade;
        if (strike.base.w > 0)
            shade = {detail::shadeHead(plan.place, eye, strike.base, strike.foot), plan.generation};
        const Mapped now{view.generation != plan.generation, shade != view.shade};
        if (!now.any())
            return now;
        reserveRoof(gpu, index);
        const auto table = roofTables.bind(gpu, index, 0, pack, {}, std::array{gpu.source(*above), gpu.source(*view.heights)});
        if (now.drawn) {
            const detail::PageFrame frame{.matrix = detail::shelterMatrix(plan.place), .motion = {motion, 0, 0}};
            const auto page = gpu.write(*view.page, std::as_bytes(std::span(&frame, 1)), false);
            recorder.begin("Shelter");
            auto marks = recorder.mark(*above, {detail::shelterAcross, detail::shelterAcross});
            draws(marks, page);
            recorder.marked(*above);
            recorder.end();
        }
        if (std::exchange(view.blank, false))
            recorder.zero(*view.heights);
        const auto header = detail::shelterHeader(plan.place);
        const std::array heads{rhi::Piece<Gpu>{.bytes = std::as_bytes(std::span(header))},
                               rhi::Piece<Gpu>{.at = detail::shadeAt, .bytes = std::as_bytes(std::span(shade.header))}};
        recorder.load(gpu, *view.heights, std::span(heads).subspan(now.drawn ? 0 : 1, now.drawn && now.shaded ? 2 : 1));
        auto state = State::read;
        const auto step = [&](const typename Gpu::Kernel& program, glm::uvec3 n) {
            recorder.order(std::array{Change{.buffer = &*view.heights, .from = std::exchange(state, State::write), .to = State::write}});
            recorder.dispatch(program, roofTables.tables, table, {n.x, n.y, n.z});
        };
        if (now.drawn) {
            recorder.begin("Heights of shelter");
            for (const auto& [pass, groups] : shelter)
                step(pass == Roof::pack ? pack : pass == Roof::squares ? squares : mask, groups);
            recorder.end();
        }
        if (now.shaded) {
            recorder.begin("Shade of lightning");
            step(flash, {shadeGroups, 1, 1});
            recorder.end();
        }
        recorder.order(std::array{Change{.buffer = &*view.heights, .from = State::write, .to = State::read}});
        view.generation = plan.generation, view.shade = shade;
        return now;
    }

    // The part of the weather in the air of a view, between begin() and record() of that. `sky` starts with the light from
    // everywhere, which an open sky knows on the graphics card alone, or is null.
    void share(Gpu& gpu, Volume& air, unsigned index, const detail::AirTable& table, const detail::WeatherWork& now, const Source* sky, Mapped roof) {
        const auto& view = views.at(index);
        const Held next{air.moves(), index, view.generation};
        const auto to = uploads(table, tiled != air.moves(), held != next, roof.shaded);
        if (const auto& [from, at, size] = to.heights; size) {
            air.add(at, gpu.part(gpu.source(*view.heights), from, size), size);
            held = next;
        }
        if (to.ground) {
            air.add(to.ground, std::as_bytes(std::span(now.header)));
            if (to.tile) {
                air.add(to.ground + sizeof(now.header), std::as_bytes(std::span(detail::groundTile())));
                tiled = air.moves();
            }
        }
        if (to.medium) {
            const auto medium = std::as_bytes(std::span(&now.medium, 1));
            const std::size_t known = sky ? 12 : 0;
            if (known)
                air.add(to.medium, *sky, known);
            air.add(to.medium + known, medium.subspan(known));
        }
    }

    // Over the finished light of a view. `scene` is its picture with the distance of every pixel in w, and `turn` says which of
    // two that take turns.
    void drops(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned index, unsigned turn, const detail::DropPlan& plan, const Loans& loans,
               const Lent& scene, const typename Gpu::Target& target, rhi::Extent size) {
        const auto count = checkedDrops(plan.count, plan.drops);
        if (!count)
            return;
        reserveDrops(gpu, index);
        auto& block = *views[index].drops;
        const auto frame = gpu.write(block, std::as_bytes(std::span(&plan.frame, 1)), loans.sky.has_value());
        if (loans.sky)
            recorder.patch(block, offsetof(detail::DropFrame, around), *loans.sky, 0, sizeof(plan.frame.around));
        const auto light = gpu.source(behind), moved = gpu.source(falling), shells = gpu.source(*shine);
        std::array lit{loans.frame, loans.normals.source, loans.lights, loans.air, frame, light, moved, loans.pageTable, loans.pageDepth.source};
        const auto bound = std::span<const Source>(lit).first(paged ? lit.size() : 7);
        const auto close = nearTables.bind(gpu, index, 0, fall, {}, bound);
        lit[6] = shells;
        const auto distant = distantTables.bind(gpu, index, 0, glow, {}, bound);
        const auto seen = behindTables.bind(gpu, index, turn, sample, {}, std::array{frame, light, scene.source});
        const auto shown = shownTables.bind(gpu, index, turn, paint, {}, std::array{frame, moved, scene.source, shells});
        const std::array lends{&scene, &loans.normals, &loans.pageDepth};
        const auto borrowed = std::span<const Lent* const>(lends).first(paged ? 3 : 2);
        recorder.borrow(borrowed);
        recorder.begin("Move drops");
        const auto turned = [&](State from, State to) {
            return std::array{Change{.buffer = &falling, .from = from, .to = to}, Change{.image = &*shine, .from = from, .to = to},
                              Change{.buffer = &behind, .from = from, .to = to}};
        };
        recorder.order(turned(State::none, State::write));
        move(count,
             [&](glm::uvec3 n) {
                 recorder.dispatch(sample, behindTables.tables, seen, {n.x, n.y, n.z});
                 recorder.order(std::span<const Change>(turned(State::write, State::read)).last(1));
             },
             [&](glm::uvec3 n) { recorder.dispatch(fall, nearTables.tables, close, {n.x, n.y, n.z}); },
             [&](glm::uvec3 n) { recorder.dispatch(glow, distantTables.tables, distant, {n.x, n.y, n.z}); });
        recorder.order(std::span<const Change>(turned(State::write, State::read)).first(2));
        recorder.end();
        recorder.begin("Drops");
        recorder.open(target, size);
        const rhi::Area all{0, 0, size.width, size.height};
        overlay(count, [&] { recorder.draw(veil, shownTables.tables, shown, rhi::Vertices{}, all); },
                [&](unsigned many) { recorder.draw(paint, shownTables.tables, shown, {4, many}, all); });
        recorder.close(target);
        recorder.end();
        recorder.give(borrowed);
    }

    // The weather in front of the sky, where nothing wrote depth. The fog has the same for what its froxels hold.
    void background(typename Gpu::Scene&& scene, unsigned samples, bool reversed) const {
        const auto found = std::ranges::find(horizons, samples, &Horizon::samples);
        if (found == horizons.end())
            throw std::logic_error("The weather has no program for a scene with this many samples");
        scene.draw(found->program, reversed);
    }
    // Only while no submitted work can read the buffers of the view.
    void release(unsigned index) {
        auto& view = views.at(index);
        if (view.heights)
            bytes -= detail::shelterBytes;
        view = {};
        held = {};
        roofTables.release(index), unbind(index);
    }
    // Let go of what drops() borrowed for a view. The owner of that keeps it for submitted work.
    void unbind(unsigned index) { behindTables.release(index), nearTables.release(index), distantTables.release(index), shownTables.release(index); }
    // The same for all views, when the light buffer, the air, the shadow pages or the pictures of all are others now.
    void unbind() { behindTables.unbind(), nearTables.unbind(), distantTables.unbind(), shownTables.unbind(); }
    // The commands of the last view never ran, so no map in them was drawn, and the air holds nothing of it.
    void lost() noexcept {
        for (auto& view : views)
            view.generation = 0, view.shade = {}, view.blank = true;
        held = {}, tiled = 0;
    }

  private:
    struct View {
        std::optional<Buffer> heights;
        std::optional<typename Gpu::Block> page, drops;
        unsigned generation = 0;
        detail::ShadeHeld shade;
        bool blank = false; // Nobody wrote the heights.
    };
    // The heights in the air.
    struct Held {
        unsigned moves = 0, view = 0, generation = 0;
        bool operator==(const Held&) const = default;
    };
    typename Gpu::Kernel pack, squares, mask, flash, sample, fall, glow, paint, veil;
    struct Horizon {
        unsigned samples;
        typename Gpu::Backdrop program;
    };
    std::vector<Horizon> horizons;
    rhi::LiveTables<Gpu> roofTables, behindTables, nearTables, distantTables, shownTables;
    std::optional<typename Gpu::Image> above, shine; // One for all views, as the two below.
    Buffer falling, behind;
    std::vector<View> views;
    Held held;
    unsigned tiled = 0; // The moves of the air that got the ground.
    std::uint64_t bytes = 0;
    bool paged = false;
};

} // namespace engine::gpu::passes::weather
