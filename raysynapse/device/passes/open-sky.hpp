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

namespace raysynapse::gpu::passes::sky {

constexpr rhi::Slot reads(unsigned number, unsigned place, rhi::Shape shape = rhi::Shape::flat) {
    return {.number = number, .access = rhi::BindingAccess::sample, .place = place, .shape = shape};
}
constexpr rhi::Slot packed(unsigned number, unsigned place) {
    return {.number = number, .access = rhi::BindingAccess::sample, .place = place, .texel = rhi::Texel::integer};
}
constexpr rhi::Slot block(unsigned number, unsigned place) {
    return {.number = number, .access = rhi::BindingAccess::uniform, .place = place, .block = true};
}

// Quality::openSky: atmosphere tables, sky lighting, clouds and the draws. All views share the images and the two buffers,
// which are in `read` between views. Views are recorded one after another, never in parallel. Exists only with that
// setting. See docs/open-sky.md.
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

    // The state that a frame starts from, with the work planned for it. Restored if the frame is not submitted, see lost().
    detail::SkyWork work;
    unsigned newest = 0; // Index of the newer multiple scattering table.
    bool blank = true;   // The atlases have no content yet.

    // The open pass of a scene, and the pass that composites the clouds over it: same targets, and its depth is kept.
    struct Passes {
        typename Gpu::SceneLayout open, over;
    };
    // `side`: texels along a tile of the atlas. `local`: the lower half of an atlas with a second one from
    // Quality::probeEnvironment, or empty. `count`: number of views. `scenes`: one entry per sample count that a scene can
    // have.
    void create(Gpu& gpu, unsigned side, std::span<const std::uint16_t> local, unsigned count, std::span<const Passes> scenes) {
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
        draws.scenes.assign(scenes.begin(), scenes.end());
        for (const auto& scene : scenes) {
            draws.skies.push_back(gpu.cover(scene.open, {.vertex = "open-sky-vs", .pixel = "open-sky-ps", .vertexEntry = "vsOpenSky", .pixelEntry = "psOpenSky",
                                                         .label = "Open sky", .slots = pictureSlots, .moves = true}));
            draws.skies.push_back(gpu.cover(scene.open, {.vertex = "open-sky-stars-vs", .pixel = "open-sky-stars-ps", .vertexEntry = "vsOpenStars",
                                                         .pixelEntry = "psOpenStars", .label = "Stars", .slots = pictureSlots, .blend = rhi::Blend::add}));
        }
        draws.covers.resize(COVERS * scenes.size());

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
    // Sky lighting for other passes, in elements of 16 bytes: four values for probes in the unit of the atlas, then the
    // ambient light. Readable after record().
    [[nodiscard]] const Buffer& shares() const { return distant; }
    // The atlas stores light multiplied by this factor. Valid after plan().
    [[nodiscard]] float scale() const { return work.stored; }
    [[nodiscard]] std::uint64_t memory() const { return bytes + graph.memory(); }
    // Ambient light of a lightning flash around the camera, for rain drops. Fog, smoke and haze read it from shares().
    [[nodiscard]] glm::vec3 lightning() const { return work.lightning(); }
    // Whether lightning can occur.
    [[nodiscard]] bool mayFlash() const { return work.clouds.mayFlash; }
    // The part of a lightning channel below the cloud.
    [[nodiscard]] detail::FlashHead strike() const { return detail::flashHead(work.clouds.lightning); }
    // Sun transmittance of the clouds, in the layout that fog.slang reads. Null without clouds.
    [[nodiscard]] const Buffer* shadow() const { return work.clouds.on ? &graph.buffer(detail::CLOUD_SHADOW) : nullptr; }
    // Whether this view has its own clouds, which are drawn after its surfaces.
    [[nodiscard]] bool marched() const { return work.clouds.marched; }
    [[nodiscard]] glm::vec2 carried() const { return work.clouds.carried(); }
    // Whether clouds are visible, including those that are fading out after their removal.
    [[nodiscard]] bool cloudy() const { return work.clouds.on; }
    // Whether clouds are requested but their programs are not ready.
    [[nodiscard]] bool waits() const { return work.waits(); }
    // Whether the next view in this slot has to be a cut. Call before its plan(), which may find that the last one was not
    // submitted.
    [[nodiscard]] bool arrives(unsigned slot) const { return (planned ? before.work : work).clouds.arrives(slot); }
    [[nodiscard]] unsigned age() const { return work.track.age(); }
    // Starts compiling the cloud programs in the background. Returns whether they are ready. Otherwise prepare() compiles
    // them.
    [[nodiscard]] bool want(Gpu& gpu) {
        const bool shows = draws.arrival.want(gpu, draws.covers, [&] { cover(gpu, true); });
        return graph.want(gpu) && shows;
    }
    // The error that keeps requested clouds from drawing. Empty while they can still become ready.
    [[nodiscard]] std::string fault() const { return !waits() ? "" : graph.fault().empty() ? draws.arrival.fault() : graph.fault(); }

    // Constants that the draws of this view read. Valid from prepare() on.
    [[nodiscard]] Source frame(Gpu& gpu) const { return gpu.part(views[current].constants, 0, sizeof(detail::SkyFrame)); }
    [[nodiscard]] Source over(Gpu& gpu) const { return gpu.part(views[current].constants, OVER, sizeof(detail::CloudOver)); }
    [[nodiscard]] Source cloud(Gpu& gpu, std::uint32_t id) const { return graph.source(gpu, id); }
    // Images for the background on the far plane: atmospheric transmittance, the sky view, its haze, the milky way, then
    // high clouds and light shafts. A `plain` view, such as a mirror, has no clouds of its own.
    [[nodiscard]] std::array<Source, 6> pictures(Gpu& gpu, bool plain) const {
        const auto& clouds = work.clouds;
        const auto high = [&](std::uint32_t id) { return own() && !plain ? cloud(gpu, id) : gpu.source(none); };
        return {gpu.source(through), gpu.source(view), gpu.source(haze), gpu.source(drawn ? galaxy : none), high(clouds.high), high(clouds.shafts)};
    }
    [[nodiscard]] bool own() const { return work.clouds.on && work.clouds.own; }
    // Motion of the high clouds, for upscaling. `read` converts a source to the binding type of a backend.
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

    // Call after the frame of plan() was submitted.
    void submitted() noexcept { planned = false; }
    // Restores the state from before plan() when its frame is not submitted. Such a frame has changed no image. Called by
    // the backend, or else by the next plan(). Has no effect without a planned frame.
    void lost() noexcept {
        if (!std::exchange(planned, false))
            return;
        work = std::move(before.work);
        newest = before.newest, blank = before.blank, zeroed = before.zeroed;
        if (std::exchange(before.changed, false)) {
            bytes += TEXELS * before.drawn - TEXELS * drawn;
            galaxy = std::move(before.galaxy), drawn = std::exchange(before.drawn, 0), across = before.across;
            forget();
        }
        if (graph.lost())
            forget();
    }
    // Takes the scenes of another sky and their programs. Both must have the same size and inputs, and no work in flight.
    void adopt(OpenSky& other) noexcept {
        std::swap(draws, other.draws);
        for (auto* sky : {this, &other})
            for (auto& each : sky->views) // Its tables belong to those programs.
                each.looks = {};
    }
    // Plans the work of this frame for a view. scale() is valid afterwards. prepare() and record() must follow, and then
    // submitted() or lost(). `ready` tells whether clouds can be drawn, and is called only if something requests them.
    template<class Ready>
    void plan(Gpu& gpu, unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, const Inputs& in, Ready ready) {
        lost();
        next(gpu);
        work.clouds.list.clear(), work.clouds.bolts.clear(); // Each plan fills them again, so the copy leaves them out.
        before.work = work;
        planned = true;
        current = slot;
        schedule.plan(work, slot, sky, camera, in, newest, blank, ready);
    }
    // Creates missing resources, and writes the constants of this frame.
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
        if (graph.begin(gpu, current, clouds.items, clouds.list))
            forget();
        if (clouds.on)
            cover(gpu, false);

        auto& mine = views[current];
        if (!mine.few.ready()) { // Created last, because this allocation may fail.
            mine.block = gpu.block({SIZE, "Sky constants"});
            mine.many.create(gpu, 1, WHOLES, wholeSlots, 0);
            mine.few.create(gpu, 1, TABLES, most, sizeof(detail::AirFarFrame));
        }
        if (!mine.looks.ready())
            mine.looks.create(gpu, 1, LOOKS, lookSlots, 0);
        if (clouds.mayFlash && !mine.stormy) { // Before the first bolt, to avoid a stall when it strikes.
            mine.bolts = gpu.buffer({.bytes = BOLTS_SIZE, .label = "Lightning", .written = true});
            mine.stormy = true, bytes += BOLTS_SIZE;
        }
        if (!clouds.bolts.empty())
            gpu.write(mine.bolts, 0, std::as_bytes(std::span(clouds.bolts)));
        std::array<std::byte, SIZE> values{};
        std::memcpy(&values[0], &now.frame, sizeof(now.frame));
        for (std::size_t i = 0; i < work.light.size(); ++i)
            std::memcpy(&values[STEPS + i * STEP], &work.light[i], sizeof(work.light[i]));
        if (clouds.on)
            std::memcpy(&values[OVER], &clouds.over, sizeof(clouds.over));
        mine.constants = gpu.write(mine.block, values, false);
    }
    // Call first in the frame of a view, before anything that reads the sky lighting.
    void record(Gpu& gpu, Recorder& recorder) {
        const auto& clouds = work.clouds;
        first(gpu, recorder);
        recorder.begin("Open sky");
        for (const auto& op : schedule.atmosphere())
            atmosphere(gpu, recorder, op);
        if (clouds.on || !clouds.list.before.empty()) { // The maps are created before clouds are visible.
            recorder.end();
            graph.run(gpu, recorder, clouds.list.before, "Clouds and their light");
            recorder.begin("Light of the open sky");
        }
        for (const auto& op : schedule.lighting())
            light(gpu, recorder, op);
        recorder.end();
    }
    // Writes the clear air behind the froxels of `air` for the view last recorded. The buffer rests in the state of this
    // write, so the backend synchronizes it with the work around it.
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
    // Ray marches the clouds of this view. Call after its surfaces wrote their depth, which `depth` reads.
    void march(Gpu& gpu, Recorder& recorder, const Source& depth) {
        graph.give(detail::CLOUD_DEPTH, depth);
        graph.run(gpu, recorder, work.clouds.list.after, "Clouds");
        graph.give(detail::CLOUD_DEPTH, {}); // Only the tables still refer to it.
    }
    // Forgets the borrowed depth of a view. Submitted work must not be reading it.
    void unbind(unsigned slot) {
        graph.release(slot);
        if (slot < views.size())
            views[slot].looks.unbind();
    }
    // Call after the air volume was replaced. Of the passes that bind it, only farAir() may follow in this frame.
    void unbindAir() {
        for (auto& each : views)
            each.few.unbind();
    }
    // Draws the background where no depth was written, and its stars. Call after the opaque draws, in the open scene pass.
    // A `plain` view, such as a mirror, has no clouds of its own and shows those of the whole sky.
    void draw(Gpu& gpu, typename Gpu::Scene& scene, unsigned samples, bool reversed, bool plain) {
        const auto& clouds = work.clouds;
        const auto* const programs = &draws.skies[SKIES * place(samples)];
        const auto from = frame(gpu), last = over(gpu);
        const auto p = pictures(gpu, plain);
        auto& looks = views[current].looks;
        const auto look = looks.bind(gpu, 0, plain ? LOOK_PLAIN : LOOK_OWN, programs[PICTURE], {}, std::array{from, p[0], p[1], p[2], p[3], p[4], p[5], last});
        scene.draw(programs[PICTURE], looks.tables, look, {}, reversed);
        if (work.stars)
            scene.draw(programs[STARS], looks.tables, look, {3, work.stars}, reversed);
        if (!clouds.on || (own() && !plain))
            return;
        const auto& laid = draws.covers[COVERS * place(samples) + WHOLE];
        scene.draw(laid, looks.tables, looks.bind(gpu, 0, LOOK_WHOLE, laid, {}, std::array{from, cloud(gpu, clouds.whole[0]), cloud(gpu, clouds.whole[1]), last}), {}, reversed);
    }
    // Composites the clouds of march() and the lightning over the scene. The pass tests `depth` and does not write it.
    void lay(Gpu& gpu, typename Gpu::Scene& scene, const Source& depth, unsigned samples, bool reversed) {
        const auto& clouds = work.clouds;
        const auto* const programs = &draws.covers[COVERS * place(samples)];
        const auto from = frame(gpu), last = over(gpu);
        const auto read = [&](std::uint32_t id) { return cloud(gpu, id); };
        auto& looks = views[current].looks;
        const auto rays = looks.bind(gpu, 0, LOOK_RAYS, programs[PLANE], {},
                                     std::array{from, read(clouds.picture[0]), read(clouds.distances[0]), depth, last, read(clouds.picture[1]), read(clouds.distances[1])});
        scene.draw(programs[PLANE], looks.tables, rays, {}, reversed);
        scene.draw(programs[SURFACES], looks.tables, rays, {}, reversed);
        if (clouds.bolts.empty())
            return;
        const auto lit = looks.bind(gpu, 0, LOOK_BOLTS, programs[BOLTS], {},
                                    std::array{from, read(clouds.picture[clouds.flashes]), read(clouds.distances[clouds.flashes]), gpu.source(views[current].bolts), last});
        scene.draw(programs[BOLTS], looks.tables, lit, {6, unsigned(clouds.bolts.size())}, false);
    }
    // Submitted work must not be reading anything that the view bound.
    void release(unsigned slot) {
        lost(); // Otherwise restoring that frame would bring the view back.
        work.release(slot);
        graph.release(slot);
        if (slot >= views.size())
            return;
        bytes -= views[slot].stormy ? BOLTS_SIZE : 0;
        views[slot] = {};
    }

  private:
    using enum rhi::BindingAccess;
    static constexpr auto half = rhi::Format::rgba16f;
    static constexpr unsigned TEXEL = 8, TEXELS = 4; // Bytes per texel, of most images and of the milky way.
    // The constants of a view: SkyFrame, one step per tile and one for everything else, then CloudOver.
    static constexpr std::size_t STEP = 256, STEPS = (sizeof(detail::SkyFrame) + STEP - 1) / STEP * STEP,
                                 OVER = STEPS + STEP * detail::SkyWork::STEPS, SIZE = OVER + STEP;
    static_assert(sizeof(detail::SkyLightStep) <= STEP && sizeof(detail::CloudOver) <= STEP);
    // One table for each use of a program. Two where it reads one of the two multiple scattering tables.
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
    // The tables of the draws, and the programs of one scene. Cloud programs are created on demand.
    enum Look : unsigned { LOOK_OWN, LOOK_PLAIN, LOOK_WHOLE, LOOK_RAYS, LOOK_BOLTS, LOOKS };
    enum Drawn : unsigned { PICTURE, STARS, SKIES };
    enum Cover : unsigned { WHOLE, PLANE, SURFACES, BOLTS, COVERS };
    static constexpr std::uint64_t BOLTS_SIZE = detail::boltMost * sizeof(detail::BoltPiece);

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
    // The largest number of resources in one of these tables, except for that of the whole sky.
    static constexpr std::array most{frameSlot, stepSlot, smoothSlot, reads(3, 0), reads(4, 1), outSlot, outSlot, shineSlots[1], shineSlots[2]};
    // Bindings of the draws, in addition to the scene constants. Draws over surfaces read their depth, and packed rays.
    static constexpr rhi::Slot eyeSlot = block(0, 2), boltSlot{.number = 4, .access = storageRead, .place = 3};
    static constexpr std::array pictureSlots{eyeSlot, wholeSlots[1], wholeSlots[2], reads(3, 1), reads(4, 2), reads(5, 3),
                                             reads(6, 4), reads(7, 5), reads(8, 6), block(9, 3)};
    static constexpr std::array laidSlots{eyeSlot, wholeSlots[1], reads(2, 1), reads(3, 2), block(5, 3)};
    template<bool many>
    static constexpr std::array raySlots{eyeSlot, wholeSlots[1], packed(2, 1), reads(3, 2),
                                         rhi::Slot{.number = 4, .access = sample, .place = 3, .texel = rhi::Texel::exact, .multisampled = many},
                                         block(5, 3), packed(6, 4), reads(7, 5)};
    static constexpr std::array boltSlots{eyeSlot, wholeSlots[1], packed(2, 1), reads(3, 2), boltSlot, block(5, 3)};
    static constexpr std::array lookSlots{eyeSlot, wholeSlots[1], wholeSlots[2], reads(3, 1), reads(4, 2), reads(5, 3),
                                          reads(6, 4), reads(7, 5), reads(8, 6), block(9, 3), boltSlot};

    struct View {
        typename Gpu::Block block;
        Source constants;
        rhi::LiveTables<Gpu> few, many, looks; // `few`, `many`: by the number of images in a table. `looks`: for the draws.
        typename Gpu::Buffer bolts;            // Lightning segments, created with the first storm.
        bool stormy = false;
    };

    // Call after the previous frame was submitted. Releases what it replaced.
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
    Image image(Gpu& gpu, rhi::ImageDesc desc) {
        desc.zeroed = true;
        for (unsigned level = 0; level < desc.levels; ++level)
            bytes += std::uint64_t(TEXEL) * std::max(1u, desc.size.width >> level) * std::max(1u, desc.size.height >> level) * desc.depth;
        return gpu.image(desc);
    }
    void forget() {
        for (auto& each : views)
            each.few.unbind(), each.many.unbind(), each.looks.unbind();
    }
    [[nodiscard]] std::size_t place(unsigned samples) const {
        const auto found = std::ranges::find(draws.scenes, samples, [](const Passes& scene) { return unsigned(scene.open.samples); });
        if (found == draws.scenes.end())
            throw std::logic_error("The sky has no programs for a scene with this many samples");
        return std::size_t(found - draws.scenes.begin());
    }
    // Creates the programs for clouds and lightning once. Only a sky with clouds needs them.
    void cover(Gpu& gpu, bool beside) {
        if (draws.covered)
            return;
        auto to = draws.covers.begin();
        const auto make = [&](const typename Gpu::SceneLayout& scene, rhi::CoverDesc desc) {
            desc.later = desc.apart = beside;
            *to++ = gpu.cover(scene, desc);
        };
        for (const auto& [open, over] : draws.scenes) {
            using enum rhi::Where;
            const bool many = open.samples > 1;
            const std::span<const rhi::Slot> pairs = many ? std::span<const rhi::Slot>(raySlots<true>) : raySlots<false>;
            const auto lay = [&](const auto& scene, const char* pixel, const char* entry, const char* label, std::span<const rhi::Slot> slots, rhi::Where where, bool moves) {
                make(scene, {.vertex = "open-sky-vs", .pixel = pixel, .vertexEntry = "vsOpenSky", .pixelEntry = entry, .label = label, .slots = slots,
                             .where = where, .blend = rhi::Blend::fade, .moves = moves});
            };
            lay(open, "open-sky-over-whole", "psCloudsWhole", "Clouds of the whole sky", laidSlots, empty, false);
            lay(over, "open-sky-over-plane", "psCloudsPlane", "Clouds", pairs, empty, true);
            lay(over, many ? "open-sky-over-near-many" : "open-sky-over-near", "psCloudsNear", "Clouds before surfaces", pairs, covered, false);
            make(over, {.vertex = "open-sky-bolts-vs", .pixel = "open-sky-bolts-ps", .vertexEntry = "vsOpenBolts", .pixelEntry = "psOpenBolts",
                        .label = "Lightning", .slots = boltSlots, .where = nearer, .blend = rhi::Blend::add});
        }
        draws.covered = true;
    }
    // Initial clears and uploads, repeated until a list with them was submitted.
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
        case Light::tile: // Tiles are disjoint and need no barrier in between.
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
    std::array<Image, 2> again; // Each is computed from the other.
    std::array<Image, 3> atlases;
    Buffer lobes, distant;
    glm::uvec2 across{0};         // Size of the milky way in texels. Zero without its image.
    std::uint64_t drawn = 0;      // Texel count of that image.
    std::vector<std::byte> fixed; // The lower half of the atlas, until it is uploaded.
    typename Gpu::Block lower;    // Its upload buffer.
    std::vector<View> views;
    struct {
        std::vector<Passes> scenes;
        std::vector<Kernel> skies, covers; // One per entry of Drawn and of Cover.
        Arrival<Gpu> arrival;              // Of `covers`.
        bool covered = false;              // `covers` were requested.
    } draws;
    std::uint64_t bytes = 0;
    unsigned current = 0; // The view of this frame.
    bool zeroed = false;  // The initial clears are recorded.
    bool planned = false; // The planned frame is not submitted yet.
    struct {
        detail::SkyWork work;
        Image galaxy; // The image that this frame replaced.
        glm::uvec2 across{0};
        std::uint64_t drawn = 0;
        unsigned newest = 0;
        bool blank = true, zeroed = false, changed = false;
    } before; // The state before this frame, for lost().
};

} // namespace raysynapse::gpu::passes::sky
