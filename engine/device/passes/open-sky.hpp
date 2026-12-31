// SPDX-License-Identifier: MIT
#pragma once

#include "sky-graph.hpp"
#include "sky.hpp"
#include <array>
#include <cstring>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace engine::gpu::passes::sky {

constexpr rhi::Slot reads(unsigned number, unsigned place, rhi::Shape shape = rhi::Shape::flat) {
    return {.number = number, .access = rhi::BindingAccess::sample, .place = place, .shape = shape};
}

// Quality::openSky: the tables of the air, the light that the sky gives to surfaces, and the clouds. All views share the images
// and the two buffers, which rest readable between two views. A view is recorded after the one before it, never beside it.
// Everything here exists only with that setting. See docs/open-sky.md.
template<rhi::EffectDevice Gpu>
class OpenSky {
    using Image = typename Gpu::Image;
    using Buffer = typename Gpu::Buffer;
    using Kernel = typename Gpu::Kernel;
    using Recorder = typename Gpu::Recorder;
    using Source = typename Gpu::Source;
    using Change = rhi::Change<Gpu>;
    using State = rhi::State;

  public:
    using Inputs = detail::SkyWork::Inputs;
    // Where shares() has the light from everywhere: in the unit of the scene, plain and for fog.
    static constexpr unsigned EVERYWHERE = 64, FOG = 80;

    // What a frame starts from. An adapter may go back to it, or start again, after a frame that never ran. See lost().
    detail::SkyWork work;
    unsigned newest = 0; // Of the two tables of repeated scattering.
    bool blank = true;   // The atlases have no table yet.

    // `side`: texels along a tile of the atlas. `local`: the lower half of an atlas with a second one from
    // Quality::probeEnvironment, or empty. `count`: views.
    void create(Gpu& gpu, unsigned side, std::span<const std::uint16_t> local, unsigned count) {
        const rhi::Extent atlas{4 * side, 3 * side};
        if (!local.empty() && local.size() != 4ull * atlas.width * atlas.height)
            throw std::invalid_argument("Quality::probeEnvironment does not fit the atlas of the sky");
        work.tile = side, work.fixed = !local.empty();
        work.track = detail::SkyTrack(count), work.clouds = detail::CloudWork(count);
        views.resize(count);

        const auto program = [&](const char* file, const char* entry, std::span<const rhi::Slot> slots, unsigned bytes = 0) {
            return gpu.kernel({.file = file, .entry = entry, .label = file, .slots = slots, .constantBytes = bytes});
        };
        runs.through = program("open-sky-through", "csThrough", throughSlots);
        runs.again = program("open-sky-again", "csAgain", againSlots);
        runs.view = program("open-sky-view", "csView", viewSlots);
        runs.galaxy = program("open-sky-galaxy", "csGalaxy", galaxySlots);
        runs.beyond = program("open-sky-far", "csFar", farSlots, sizeof(detail::AirFarFrame));
        runs.whole = program("open-sky-whole", "csWhole", wholeSlots);
        runs.smaller = program("open-sky-smaller", "csSmaller", smallerSlots);
        runs.tile = program("open-sky-tile", "csTile", tileSlots);
        runs.table = program("open-sky-table", "csTable", tableSlots);
        runs.lobes = program("open-sky-lobes", "csSkyLobes", lobesSlots);
        runs.blend = program("open-sky-blend", "csBlend", blendSlots);
        runs.shine = program("open-sky-shine", "csShine", shineSlots);

        const auto table = [&](glm::uvec2 size, const char* name) { return image(gpu, {.size = {size.x, size.y}, .format = half, .label = name}); };
        through = table(detail::skyThroughSize, "Sky, light through the air");
        for (auto& each : again)
            each = table(detail::skyAgainSize, "Sky, repeated scattering");
        view = table(detail::skyViewSize, "Sky from the camera");
        haze = table(detail::skyViewSize, "Sky, haze from the camera");
        none = table({1, 1}, "Nothing in the sky");
        whole = image(gpu, {.size = {detail::skyCube, detail::skyCube}, .format = half, .label = "Whole sky", .levels = detail::skyCubeLevels,
                            .shape = rhi::Shape::cube, .depth = 6});
        for (auto& each : atlases)
            each = table({atlas.width, atlas.height}, "Sky light, in work");
        shown = image(gpu, {.size = {atlas.width, atlas.height * (work.fixed ? 2 : 1)}, .format = half, .label = "Sky light", .copied = work.fixed});
        lobes = gpu.buffer({.bytes = 12 * 16, .label = "Sky light for probes, in work", .zeroed = true});
        distant = gpu.buffer({.bytes = 6 * 16, .label = "Sky light for probes", .zeroed = true});
        bytes += (12 + 6) * 16;

        graph.give(detail::CLOUD_THROUGH, gpu.source(through));
        graph.give(detail::CLOUD_VIEW, gpu.source(view));
        graph.give(detail::CLOUD_HAZE, gpu.source(haze));

        const auto from = std::as_bytes(local);
        const std::size_t row = atlas.width * TEXEL, step = rhi::Copy::row(atlas.width, TEXEL);
        fixed.resize(local.empty() ? 0 : step * atlas.height);
        for (std::size_t y = 0; y * step < fixed.size(); ++y)
            std::memcpy(&fixed[y * step], &from[y * row], row);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }

    // The atlas that surfaces read while the sky is on.
    [[nodiscard]] const Image& atlas() const { return shown; }
    // The light of the sky for others, in elements of 16 bytes: four values for probes in the unit of the atlas, then the light
    // from everywhere. It rests readable after record().
    [[nodiscard]] const Buffer& shares() const { return distant; }
    // The atlas holds light times this. Known after plan().
    [[nodiscard]] float scale() const { return work.stored; }
    [[nodiscard]] std::uint64_t memory() const { return bytes + graph.memory(); }
    // The light of a flash at this moment around the camera, from everywhere, for drops. Fog, smoke and haze have it in shares().
    [[nodiscard]] glm::vec3 lightning() const { return work.lightning(); }
    // A bolt may strike at any moment.
    [[nodiscard]] bool mayFlash() const { return work.clouds.mayFlash; }
    // The channel of a bolt below the cloud.
    [[nodiscard]] detail::FlashHead strike() const { return detail::flashHead(work.clouds.lightning); }
    // The map of what the clouds leave of the sun, as fog.slang reads it, or nothing without clouds.
    [[nodiscard]] const Buffer* shadow() const { return work.clouds.on ? &graph.buffer(detail::CLOUD_SHADOW) : nullptr; }
    // This view has clouds of its own, which are drawn after its surfaces.
    [[nodiscard]] bool marched() const { return work.clouds.marched; }
    [[nodiscard]] glm::vec2 carried() const { return work.clouds.carried(); }
    // Clouds are in the picture, also those that the game took away a moment ago.
    [[nodiscard]] bool cloudy() const { return work.clouds.on; }
    // Clouds are wanted, and what draws them is still on its way.
    [[nodiscard]] bool waits() const { return work.waits(); }
    [[nodiscard]] bool arrives(unsigned slot) const { return work.clouds.arrives(slot); }
    [[nodiscard]] unsigned age() const { return work.track.age(); }
    // Has the programs of the clouds made beside the frames. Whether they are there.
    [[nodiscard]] bool want(Gpu& gpu) { return graph.want(gpu); }
    // Why they never will be. Empty while there is hope.
    [[nodiscard]] const std::string& fault() const { return graph.fault(); }

    // What the draws of this view read, from prepare() on.
    [[nodiscard]] Source frame(Gpu& gpu) const { return gpu.part(views[current].constants, 0, sizeof(detail::SkyFrame)); }
    [[nodiscard]] Source over(Gpu& gpu) const { return gpu.part(views[current].constants, OVER, sizeof(detail::CloudOver)); }
    [[nodiscard]] Source cloud(Gpu& gpu, std::uint32_t id) const { return graph.source(gpu, id); }
    // The picture on the far plane: light through the air, the view, its haze, the milky way, then high clouds and shafts of light.
    // A `plain` view has no clouds of its own, such as the one in a mirror.
    [[nodiscard]] std::array<Source, 6> pictures(Gpu& gpu, bool plain) const {
        const auto& clouds = work.clouds;
        const auto high = [&](std::uint32_t id) { return own() && !plain ? cloud(gpu, id) : gpu.source(none); };
        return {gpu.source(through), gpu.source(view), gpu.source(haze), gpu.source(drawn ? galaxy : none), high(clouds.high), high(clouds.shafts)};
    }
    [[nodiscard]] bool own() const { return work.clouds.on && work.clouds.own; }
    // What moves in the high clouds, for upscaling. `read` gives what an adapter binds for a source.
    template<class Moving, class Read>
    [[nodiscard]] Moving moving(Gpu& gpu, Read read) const {
        const auto& clouds = work.clouds;
        Moving out;
        if (!own() || clouds.high == detail::CLOUD_NOTHING)
            return out;
        out.active = true, out.high = &clouds.highConstants, out.used = glm::vec2(clouds.over.used);
        const std::array<std::uint32_t, Moving::count> ids{clouds.high, detail::HIGH_AIR, detail::HIGH_FIBRES, detail::HIGH_CELLS, detail::HIGH_WIDE,
                                                           detail::HIGH_OPTICS};
        for (std::size_t i = 0; i < ids.size(); ++i)
            out.images[i] = read(cloud(gpu, ids[i]));
        return out;
    }

    // A frame is planned, and the one before it was submitted.
    void next(Gpu& gpu) {
        if (before.drawn)
            gpu.retire(std::move(before.galaxy));
        if (zeroed && !fixed.empty()) {
            gpu.retire(std::move(lower));
            fixed = {};
        }
        before.newest = newest, before.blank = blank, before.zeroed = zeroed, before.drawn = 0, before.changed = false;
        graph.next(gpu);
    }
    // Instead of next(): the list of that frame never ran, and nothing is on its way any more. `work` stays as it is.
    void lost() {
        newest = before.newest, blank = before.blank, zeroed = before.zeroed;
        if (std::exchange(before.changed, false)) {
            bytes += TEXELS * before.drawn - TEXELS * drawn;
            galaxy = std::move(before.galaxy), drawn = std::exchange(before.drawn, 0), across = before.across;
            forget();
        }
        graph.lost();
    }
    // What this frame of a view has to do. After it scale() is known, and prepare() and record() must follow. `ready` says whether
    // clouds can be drawn, and is asked only when something wants them.
    template<class Ready>
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, const Inputs& in, Ready ready) {
        current = slot;
        schedule.plan(work, slot, sky, camera, in, newest, blank, ready);
    }
    // Makes what is missing, and takes the constants of this frame in flight.
    void prepare(Gpu& gpu) {
        const auto& now = work.now;
        const auto& clouds = work.clouds;
        newest = schedule.newest(), blank = false;
        if (now.strips && across != now.galaxy) {
            auto made = gpu.image({.size = {now.galaxy.x, now.galaxy.y}, .format = rhi::Format::rgba8, .label = "Milky way", .zeroed = true});
            before.galaxy = std::exchange(galaxy, std::move(made)), before.across = std::exchange(across, now.galaxy);
            before.drawn = std::exchange(drawn, std::uint64_t(across.x) * across.y), before.changed = true;
            bytes += TEXELS * drawn - TEXELS * before.drawn;
            forget();
        }
        graph.give(detail::CLOUD_AGAIN, gpu.source(again[newest]));
        graph.begin(gpu, current, clouds.items, clouds.list);
        // The tables would hold on to pictures of the clouds that are gone.
        if (const auto picture = clouds.items[detail::CLOUD_WHOLE].wanted() ? cloud(gpu, detail::CLOUD_WHOLE) : Source{}; picture != followed) {
            followed = picture;
            forget();
        }

        auto& mine = views[current];
        if (!mine.few.ready()) { // Made last, since there may be no room for all.
            mine.block = gpu.block({SIZE, "Sky constants"});
            mine.many.create(gpu, 1, WHOLES, wholeSlots, 0);
            mine.few.create(gpu, 1, TABLES, most, sizeof(detail::AirFarFrame));
        }
        std::array<std::byte, SIZE> values{};
        std::memcpy(&values[0], &now.frame, sizeof(now.frame));
        for (std::size_t i = 0; i < work.light.size(); ++i)
            std::memcpy(&values[STEPS + i * STEP], &work.light[i], sizeof(work.light[i]));
        if (clouds.on)
            std::memcpy(&values[OVER], &clouds.over, sizeof(clouds.over));
        mine.constants = gpu.write(mine.block, values, false);
    }
    // First in the frame of a view: whatever else reads the light of the sky comes after it.
    void record(Gpu& gpu, Recorder& recorder) {
        const auto& clouds = work.clouds;
        first(gpu, recorder);
        recorder.begin("Open sky");
        for (const auto& op : schedule.atmosphere())
            atmosphere(gpu, recorder, op);
        if (clouds.on || !clouds.list.before.empty()) { // The maps are made before there is anything to show.
            recorder.end();
            graph.run(gpu, recorder, clouds.list.before, "Clouds and their light");
            recorder.begin("Light of the open sky");
        }
        for (const auto& op : schedule.lighting())
            light(gpu, recorder, op);
        recorder.end();
    }
    // The clear air of the view that record() drew last, behind the froxels of `air`. That buffer rests as this writes it, so the
    // adapter orders this with the work around it.
    void farAir(Gpu& gpu, Recorder& recorder, const typename Gpu::Lent& air, const detail::AirTable& table) {
        const auto values = detail::airFarFrame(table);
        const typename Gpu::Lent* const loans[]{&air};
        recorder.borrow(loans);
        recorder.begin("Far air");
        run(gpu, recorder, runs.beyond, AT_FAR + newest, std::array{frame(gpu), gpu.source(through), gpu.source(again[newest]), Source(air.source)},
            {detail::airAcross / 8, detail::airAcross / 8, 1}, std::as_bytes(std::span(&values, 1)));
        recorder.end();
        recorder.give(loans);
    }
    // The clouds of this view, once its surfaces have written their depth, which `depth` reads.
    void march(Gpu& gpu, Recorder& recorder, const Source& depth) {
        graph.give(detail::CLOUD_DEPTH, depth);
        graph.run(gpu, recorder, work.clouds.list.after, "Clouds");
    }
    // Only while no submitted work can read what the view bound.
    void release(unsigned slot) {
        work.release(slot);
        graph.release(slot);
        if (slot < views.size())
            views[slot] = {};
    }

  private:
    using enum rhi::BindingAccess;
    static constexpr auto half = rhi::Format::rgba16f;
    static constexpr unsigned TEXEL = 8, TEXELS = 4; // Bytes of one, and of one of the milky way.
    // The constants of a view: SkyFrame, a step for each tile and one for everything else, and CloudOver.
    static constexpr std::size_t STEP = 256, STEPS = (sizeof(detail::SkyFrame) + STEP - 1) / STEP * STEP,
                                 OVER = STEPS + STEP * detail::SkyWork::STEPS, SIZE = OVER + STEP;
    static_assert(sizeof(detail::SkyLightStep) <= STEP && sizeof(detail::CloudOver) <= STEP);
    // One table for each use of a program. Two where it reads one of the two tables of repeated scattering.
    enum Table : unsigned {
        AT_THROUGH,
        AT_AGAIN,
        AT_VIEW = AT_AGAIN + 2,
        AT_FAR = AT_VIEW + 2,
        AT_GALAXY = AT_FAR + 2,
        AT_SMALLER,
        AT_TILE = AT_SMALLER + detail::skyCubeLevels - 1,
        AT_TABLE = AT_TILE + detail::skyTiles,
        AT_LOBES = AT_TABLE + 3,
        AT_BLEND,
        AT_SHINE,
        TABLES
    };
    static constexpr unsigned WHOLES = 4; // Without clouds, and with each of their three pictures.

    static constexpr rhi::Slot frameSlot{.number = 0, .access = uniform, .block = true}, stepSlot{.number = 1, .access = uniform, .place = 1, .block = true},
        smoothSlot{.number = 1, .access = sampler}, outSlot{.number = 8, .access = store, .format = half};
    static constexpr rhi::Slot faces{.number = 8, .access = store, .format = half, .shape = rhi::Shape::layers};
    static constexpr std::array throughSlots{frameSlot, outSlot};
    static constexpr std::array againSlots{frameSlot, smoothSlot, reads(3, 0), reads(4, 1), outSlot};
    static constexpr std::array viewSlots{frameSlot, smoothSlot, reads(3, 0), reads(4, 1), outSlot, rhi::Slot{.number = 9, .access = store, .place = 1, .format = half}};
    static constexpr std::array galaxySlots{frameSlot, rhi::Slot{.number = 8, .access = store, .format = rhi::Format::rgba8}};
    static constexpr std::array farSlots{frameSlot, smoothSlot, reads(3, 0), reads(4, 1), rhi::Slot{.number = 7, .access = uniform, .place = 1},
                                         rhi::Slot{.number = 8, .access = storageWrite}};
    static constexpr std::array wholeSlots{frameSlot,
                                           rhi::Slot{.number = 1, .access = sampler, .place = 1},
                                           rhi::Slot{.number = 2, .access = sampler, .repeats = true, .across = true},
                                           reads(3, 0),
                                           reads(4, 1),
                                           reads(5, 2),
                                           rhi::Slot{.number = 6, .access = uniform, .place = 1, .block = true},
                                           reads(7, 3),
                                           faces,
                                           reads(9, 4),
                                           reads(10, 5)};
    static constexpr std::array smallerSlots{reads(3, 0, rhi::Shape::layers), faces};
    static constexpr std::array tileSlots{stepSlot, rhi::Slot{.number = 2, .access = sampler}, reads(3, 0, rhi::Shape::cube), outSlot};
    static constexpr std::array tableSlots{stepSlot, outSlot};
    static constexpr std::array lobesSlots{stepSlot, reads(3, 0, rhi::Shape::layers), rhi::Slot{.number = 8, .access = storageWrite}};
    static constexpr std::array blendSlots{stepSlot, reads(3, 0), reads(4, 1), outSlot};
    static constexpr std::array shineSlots{stepSlot, rhi::Slot{.number = 3, .access = storageRead}, rhi::Slot{.number = 8, .access = storageWrite}};
    // All that one table of these has at most, but for the one of the whole sky.
    static constexpr std::array most{frameSlot, stepSlot, smoothSlot, reads(3, 0), reads(4, 1), outSlot, outSlot, shineSlots[1], shineSlots[2]};

    struct View {
        typename Gpu::Block block;
        Source constants;
        rhi::LiveTables<Gpu> few, many; // By the number of images in a table.
    };

    Image image(Gpu& gpu, rhi::ImageDesc desc) {
        desc.zeroed = true;
        for (unsigned level = 0; level < desc.levels; ++level)
            bytes += std::uint64_t(TEXEL) * std::max(1u, desc.size.width >> level) * std::max(1u, desc.size.height >> level) * desc.depth;
        return gpu.image(desc);
    }
    void forget() {
        for (auto& each : views)
            each.few.release(0), each.many.release(0);
    }
    // Until a list with this was submitted.
    void first(Gpu& gpu, Recorder& recorder) {
        if (before.changed)
            recorder.zero(galaxy);
        if (std::exchange(zeroed, true))
            return;
        for (const Image* each : {&through, &again[0], &again[1], &view, &haze, &none, &whole, &atlases[0], &atlases[1], &atlases[2], &shown})
            recorder.zero(*each);
        recorder.zero(lobes), recorder.zero(distant);
        if (fixed.empty())
            return;
        lower = gpu.block({fixed.size(), "Sky light of the game"});
        recorder.copy(gpu.part(gpu.write(lower, fixed, false), 0, fixed.size()), shown,
                      {.size = {4 * work.tile, 3 * work.tile}, .to = {0, 3 * work.tile}, .texel = TEXEL});
    }
    void run(Gpu& gpu, Recorder& recorder, const Kernel& kernel, unsigned table, std::span<const Source> sources, glm::uvec3 groups,
             std::span<const std::byte> constants = {}) {
        auto& tables = views[current].few;
        const auto at = tables.bind(gpu, 0, table, kernel, constants, sources);
        recorder.dispatch(kernel, tables.tables, at, {groups.x, groups.y, groups.z});
    }
    [[nodiscard]] Source constants(Gpu& gpu, unsigned which) const {
        return gpu.part(views[current].constants, STEPS + which * STEP, sizeof(detail::SkyLightStep));
    }
    static void order(Recorder& recorder, const Buffer& buffer, State from, State to) {
        const Change one[]{{.buffer = &buffer, .from = from, .to = to}};
        recorder.order(one);
    }
    static void order(Recorder& recorder, const Image& image, State from, State to, unsigned level = rhi::everyLevel) {
        const Change one[]{{.image = &image, .from = from, .to = to, .level = level}};
        recorder.order(one);
    }
    template<std::size_t count>
    static void order(Recorder& recorder, const std::array<const Image*, count>& images, State from, State to) {
        std::array<Change, count> all;
        for (std::size_t i = 0; i < count; ++i)
            all[i] = {.image = images[i], .from = from, .to = to};
        recorder.order(all);
    }
    void atmosphere(Gpu& gpu, Recorder& recorder, const AirStep& op) {
        switch (op.pass) {
        case Air::through:
            order(recorder, through, State::read, State::write);
            run(gpu, recorder, runs.through, AT_THROUGH, std::array{frame(gpu), gpu.source(through)}, op.groups);
            order(recorder, through, State::write, State::read);
            break;
        case Air::scatter:
            order(recorder, again[op.target], State::read, State::write);
            run(gpu, recorder, runs.again, AT_AGAIN + op.source,
                std::array{frame(gpu), gpu.source(through), gpu.source(again[op.source]), gpu.source(again[op.target])}, op.groups);
            order(recorder, again[op.target], State::write, State::read);
            break;
        case Air::galaxy:
            order(recorder, galaxy, State::read, State::write);
            run(gpu, recorder, runs.galaxy, AT_GALAXY, std::array{frame(gpu), gpu.source(galaxy)}, op.groups);
            order(recorder, galaxy, State::write, State::read);
            break;
        case Air::view: {
            const std::array both{&std::as_const(view), &std::as_const(haze)};
            order(recorder, both, State::read, State::write);
            run(gpu, recorder, runs.view, AT_VIEW + op.source,
                std::array{frame(gpu), gpu.source(through), gpu.source(again[op.source]), gpu.source(view), gpu.source(haze)}, op.groups);
            order(recorder, both, State::write, State::read);
            break;
        }
        }
    }
    void light(Gpu& gpu, Recorder& recorder, const LightStep& op) {
        const auto values = constants(gpu, op.snapshot);
        switch (op.pass) {
        case Light::table: {
            const std::array all{&std::as_const(atlases[0]), &std::as_const(atlases[1]), &std::as_const(atlases[2])};
            if (op.first)
                order(recorder, all, State::read, State::write);
            run(gpu, recorder, runs.table, AT_TABLE + op.output, std::array{values, gpu.source(atlases[op.output])}, op.groups);
            if (op.last)
                order(recorder, all, State::write, State::read);
            break;
        }
        case Light::whole: {
            const auto& clouds = work.clouds;
            const auto picture = [&](unsigned i) { return clouds.on ? cloud(gpu, clouds.whole[i]) : gpu.source(none); };
            auto& tables = views[current].many;
            const auto at = tables.bind(gpu, 0, clouds.on ? 1 + clouds.whole[1] - detail::CLOUD_WHOLE : 0, runs.whole, {},
                                        std::array{frame(gpu), gpu.source(view), gpu.source(haze), gpu.source(through), values, picture(1),
                                                   gpu.source(whole, 0), picture(0), gpu.source(drawn ? galaxy : none)});
            order(recorder, whole, State::read, State::write, 0);
            recorder.dispatch(runs.whole, tables.tables, at, {op.groups.x, op.groups.y, op.groups.z});
            order(recorder, whole, State::write, State::read, 0);
            break;
        }
        case Light::smaller:
            order(recorder, whole, State::read, State::write, op.output);
            run(gpu, recorder, runs.smaller, AT_SMALLER + op.input, std::array{gpu.source(whole, op.input), gpu.source(whole, op.output)}, op.groups);
            order(recorder, whole, State::write, State::read, op.output);
            break;
        case Light::tile: // They never touch each other.
            if (op.first)
                order(recorder, atlases[op.output], State::read, State::write);
            run(gpu, recorder, runs.tile, AT_TILE + op.snapshot, std::array{values, gpu.source(whole), gpu.source(atlases[op.output])}, op.groups);
            if (op.last)
                order(recorder, atlases[op.output], State::write, State::read);
            break;
        case Light::lobes:
            order(recorder, lobes, State::none, State::write);
            run(gpu, recorder, runs.lobes, AT_LOBES, std::array{values, gpu.source(whole, 4), gpu.source(lobes)}, op.groups);
            order(recorder, lobes, State::write, State::read);
            break;
        case Light::blend: {
            const auto& shine = work.now.shine;
            order(recorder, shown, State::read, State::write);
            run(gpu, recorder, runs.blend, AT_BLEND,
                std::array{values, gpu.source(atlases[shine.older]), gpu.source(atlases[shine.newer]), gpu.source(shown)}, op.groups);
            order(recorder, shown, State::write, State::read);
            break;
        }
        case Light::shine:
            order(recorder, distant, State::none, State::write);
            run(gpu, recorder, runs.shine, AT_SHINE, std::array{values, gpu.source(lobes), gpu.source(distant)}, op.groups);
            order(recorder, distant, State::write, State::read);
            break;
        }
    }

    Graph<Gpu> graph{detail::clouds::programs, detail::CLOUD_GIVEN};
    Schedule schedule;
    struct {
        Kernel through, again, view, galaxy, beyond, whole, smaller, tile, table, lobes, blend, shine;
    } runs;
    Image through, view, haze, none, whole, shown, galaxy;
    std::array<Image, 2> again; // Each comes from the other.
    std::array<Image, 3> atlases;
    Buffer lobes, distant;
    glm::uvec2 across{0};         // Texels of the milky way, once it has its image.
    std::uint64_t drawn = 0;      // All of them.
    std::vector<std::byte> fixed; // The lower half of the atlas, until the graphics card has it.
    typename Gpu::Block lower;    // Takes it there.
    std::vector<View> views;
    Source followed; // The first picture of the clouds in the tables of the whole sky.
    std::uint64_t bytes = 0;
    unsigned current = 0; // The view of this frame.
    bool zeroed = false;  // A list has cleared everything here.
    struct {
        Image galaxy; // The one that this frame replaced.
        glm::uvec2 across{0};
        std::uint64_t drawn = 0;
        unsigned newest = 0;
        bool blank = true, zeroed = false, changed = false;
    } before; // All that a frame changes here, as it was.
};

} // namespace engine::gpu::passes::sky
