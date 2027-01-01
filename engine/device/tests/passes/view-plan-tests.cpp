// SPDX-License-Identifier: MIT
#include "../../transport.hpp"
#include "../../passes/submission.hpp"
#include "../../passes/view-plan.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <optional>
#include <string>

namespace {
using namespace engine::gpu;
namespace view = passes::view;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// Draws 0 to 4: plain, glass, skin, a host shader that looks behind it, and glass with a host shader without lobes.
struct Fixture {
    engine::render::Scene scene;
    detail::ViewPacket packet;
    Effects effects;
    std::vector<uint8_t> seeing{1, 0}, lobed{0, 0};
    view::Programs has{2, lobed, seeing, true};
    unsigned asked = 0;

    Fixture() {
        scene.materials.resize(5);
        scene.materials[1].lobes.transmission = 1;
        scene.materials[2].lobes.scatter = 1;
        scene.materials[3].shader = 0;
        scene.materials[4].shader = 1;
        scene.materials[4].lobes.transmission = 1;
        for (unsigned i = 0; i < 5; ++i)
            scene.draws.push_back({.material = i});
        packet.temporal.width = 640;
        packet.temporal.height = 360;
    }
    view::Surfaces surfaces(std::vector<unsigned> opaque, std::vector<unsigned> blended = {}, bool fits = true) {
        packet.opaque = opaque;
        packet.transparent = blended;
        asked = 0;
        return view::surfaces(scene, packet.opaque, packet, effects, has, [&] { return ++asked, fits; });
    }
};

void surfaces() {
    Fixture f;
    auto s = f.surfaces({0});
    require(!s.copies.first && s.scatter == ScatterMode::none && !f.asked, "A plain view asks for a copy or a blur");
    s = f.surfaces({0, 1});
    require(s.copies.first && !s.copies.distance && s.route.lobed(s.route.program(f.scene.materials[1])), "Glass has no copy");
    s = f.surfaces({0, 3}, {1});
    require(s.copies.distance && s.copies.blendedGlass && s.copies.again(true, false), "Blended glass misses the readers behind it");
    require(!f.surfaces({4}).copies.first, "A host shader without lobes asks for a copy");

    require(f.surfaces({2}).scatter == ScatterMode::blur && f.asked == 1, "Skin has no blur");
    require(f.surfaces({2}, {}, false).scatter == ScatterMode::edge && f.asked == 1, "A refused blur leaves no edge");

    // The view of layers shows no light, so nothing behind a surface matters.
    f.effects.finish.debug = Finish::layers;
    s = f.surfaces({1, 2, 3});
    require(s.inspect && !s.copies.first && s.scatter == ScatterMode::edge && !f.asked, "The layers view copies or blurs");
    f.effects = {};

    // Without a program for lobes, or with them off, glass and skin are plain surfaces. A shader still looks behind.
    const auto plain = [&](const char* message) {
        s = f.surfaces({2, 3}, {1});
        require(s.copies.first && s.copies.distance && !s.copies.blendedGlass && !s.copies.again(true, false) &&
                    s.scatter == ScatterMode::none && !f.asked && !f.surfaces({1, 2}).copies.first, message);
    };
    f.effects.disableLobes = true;
    plain("Effects::disableLobes leaves lobes");
    f.effects = {};
    f.has.lobes = -1;
    plain("Lobes without a program ask for work");
}

// The points lie at the start of the free part and the shade of every pixel behind them.
void lights() {
    Fixture f;
    f.packet.temporal.width = 1280;
    f.packet.temporal.height = 720;
    constexpr std::array<uint32_t, 9> pages{0, 0, 0, 0, 0, 0, 1, 0, 1}; // One lamp has a shadow page.
    f.packet.shadowWords = pages;
    detail::Constants frame{};
    frame.radiance = glm::vec4(1);
    frame.vp = glm::mat4(1);
    constexpr std::uint64_t first = 1 << 20, open = UINT64_MAX;
    const passes::lighting::Bounce none(0, 0, false);
    unsigned asked = 0;
    const auto plan = [&](std::uint64_t limit, view::LightPrograms has = {true, true, true}, bool holds = true) {
        asked = 0;
        return view::lights(f.packet, f.effects, frame, {first, first, limit}, has, [&] { return ++asked, holds; });
    };

    auto off = plan(open);
    require(!off.points.bytes && !off.touching.any() && off.occluder.source == passes::occlusion::Source::none && !asked &&
                !off.bytes(f.packet, false, none), "A view without these effects reserves light");

    f.effects.ambientOcclusion.enabled = f.effects.contactShadows.enabled = true;
    const auto on = plan(open);
    require(asked == 1 && on.points.bytes && on.occluder.source == passes::occlusion::Source::points, "Horizons left the points");
    require(on.first == first && on.shade >= first + on.points.bytes && on.shade % 4 == 0, "The shade lies in the points");
    require(on.touching.sun && on.touching.lamps, "Contacts lost a light");
    const auto marks = detail::contactBytes(1280, 720, true);
    require(on.bytes(f.packet, true, none) == on.shade + marks && on.bytes(f.packet, false, none) == on.shade, "Wrong reservation");
    auto constants = frame;
    const auto drawn = on.contact(constants, f.packet, f.effects, false);
    require(drawn.sun && drawn.frames[0].layout.x == on.shade / 4 && constants.contact.x == float(on.shade / 4), "Contacts march elsewhere");

    // Without room for both marks the sun keeps its own. Without room for one there is none.
    const auto sun = plan(on.shade + marks - 4);
    require(sun.touching.sun && !sun.touching.lamps && sun.shade == on.shade, "A short buffer lost the sun");
    require(!plan(on.shade + marks / 2 - 4).touching.any(), "Contacts exceed the buffer");

    // An API that binds the shade by itself wants it on 256 bytes past 64 MiB. Where the longest probe list leaves no room
    // behind it, neither effect starts, although the list of this frame would leave enough.
    constexpr std::uint64_t far = (64u << 20) + 8;
    const auto bound = [&](std::uint64_t full, std::uint64_t limit) {
        return view::lights(f.packet, f.effects, frame, {far, full, limit}, {true, true, true}, [] { return true; },
                            passes::mixed::CoverageAddress::bounded32);
    };
    const auto apart = bound(far, UINT32_MAX);
    require(apart.points.bytes && apart.touching.any() && apart.shade % 256 == 0 && apart.shade >= far + apart.points.bytes,
            "The shade cannot be bound");
    const auto full = bound(UINT32_MAX - 4096, UINT32_MAX);
    require(!full.points.bytes && !full.touching.any(), "A longer probe list would take the shade away");

    // Depth that does not hold, or a missing program, leaves occlusion to a field.
    require(plan(open, {true, true, true}, false).occluder.source == passes::occlusion::Source::field, "Points stand on missing depth");
    const auto bare = plan(open, {false, false, false});
    require(!asked && !bare.points.bytes && !bare.touching.any() && bare.occluder.source == passes::occlusion::Source::none,
            "Programs that are missing draw");

    // The probes borrow the same space for their last step, also in a view without points.
    f.packet.diffuseOffset = 1;
    const passes::lighting::Bounce probes(64, 1, false);
    require(bare.bytes(f.packet, false, probes) == std::max(bare.shade, first + probes.scratch()), "Probes lost their space");
}

// Fog, rain and smoke of a view read the same sky.
void air() {
    Fixture f;
    detail::Constants frame{};
    frame.vp = glm::perspective(.7f, 16.f / 9, .1f, 100.f) * glm::lookAt(glm::vec3(0, 1, 3), glm::vec3(0, .8f, 0), glm::vec3(0, 1, 0));
    frame.eyeTime = {0, 1, 3, 0};
    frame.reserved[1].x = 1;
    f.packet.camera.eye = {0, 1, 3};
    f.packet.camera.forward = {0, 0, -1};
    const glm::vec3 ambient(.25f), environment(.5f);
    f.packet.distant.mean = environment;
    const auto plan = [&](const view::Sky& sky, std::uint64_t froxels = 8ull * 640 * 360) {
        return view::air(f.packet, f.effects, frame, sky, ambient, false, froxels);
    };
    const auto still = plan({});
    require(!still.camera.fogged && !still.camera.clear && !still.table.bits, "A closed sky without fog has air");
    require(still.camera.ambient == ambient + environment * f.effects.environmentScale, "Smoke and fog lost the light around them");
    require(plan({.opened = true}).camera.clear && !plan({.opened = true}).table.at[unsigned(detail::AirPart::clouds)], "An open sky without clouds");
    require(plan({.opened = true, .cloudy = true}).table.at[unsigned(detail::AirPart::clouds)], "The shadow of the clouds has no place");
    f.effects.fog.extinction = .02f;
    const auto fogged = plan({});
    require(fogged.camera.fogged && fogged.table.bytes > 8ull * 640 * 360, "Fog has no froxels");
    require(!plan({}, 0).camera.fogged, "Fog without its programs");

    detail::VolumeFrame out;
    out.jobs.resize(1); // Of the view before.
    unsigned asked = 0;
    const auto draw = [&](bool room) {
        view::smoke(out, f.packet, f.effects, frame, fogged, 1, "No room", [&] { return ++asked, room; });
        return out.jobs.size();
    };
    require(!draw(true) && !asked, "A pipeline without smoke kept that of the last view");
    detail::VolumePlan volumes;
    volumes.reserve(1, 1u << 19, false);
    f.packet.volumes = &volumes;
    require(!draw(true) && !asked && !out.drawnScale(), "An empty plan asks for memory");
    std::array<Volume, 1> list{};
    volumes.set(list, 1. / 60, 0);
    require(draw(true) == 1 && asked == 1 && out.jobs[0].visible && !volumes.reduced() && out.drawnScale() == 1u, "Smoke does not draw");
    const auto cells = out.jobs[0].cells;
    require(!draw(false) && asked == 2 && volumes.reduced(), "A refusal draws smoke or forgets to shrink");
    require(!out.drawnScale(), "A refusal reports a layer that nothing drew");
    require(draw(true) == 1 && out.drawnScale() == 2u && out.jobs[0].renew && glm::all(glm::lessThan(out.jobs[0].cells, cells)), "Smoke does not come back in fewer cells");
}

// The picture of the sky lights everything in the air alike, whichever effect a game asks for alone.
void distant() {
    const auto sky = engine::materials::bakeEnvironment(8, 4, std::vector<glm::vec3>(8 * 4, {.25f, .5f, 2}), 32, 64);
    const auto light = [&](auto&& ask) {
        Quality quality{.environment = &sky};
        quality.diffuseGrid = quality.weather = false, quality.fogTile = quality.volumes = 0;
        ask(quality);
        return detail::distantLight(quality);
    };
    const auto lit = [&](const detail::DistantLight& got) {
        return glm::all(glm::lessThan(glm::abs(got.mean - glm::vec3(.25f, .5f, 2)), glm::vec3(.01f))) &&
               glm::all(glm::lessThan(glm::abs(got.lobes[0] - got.mean), glm::vec3(.01f)));
    };
    require(lit(light([](Quality& q) { q.weather = true; })), "Mist lost the light of the sky");
    require(lit(light([](Quality& q) { q.fogTile = 16; })), "Fog lost the light of the sky");
    require(lit(light([](Quality& q) { q.volumes = 1; })), "Smoke lost the light of the sky");
    require(lit(light([](Quality& q) { q.diffuseGrid = true; })), "Probes lost the light of the sky");
    require(light([](Quality&) {}).mean == glm::vec3(0), "Nothing reads the light of the sky, and it was computed");
    require(light([](Quality& q) { q.weather = true, q.environment = nullptr; }).mean == glm::vec3(0), "Light without a picture of the sky");

    // Rain and mist of a view take it from the packet.
    Fixture f;
    detail::Constants frame{};
    frame.reserved[1].x = 1;
    f.packet.distant = light([](Quality& q) { q.weather = true; });
    f.packet.weather.drops.count = 64, f.packet.weather.drops.drops = 60;
    f.packet.weather.misty = true;
    f.effects.environmentScale = .5f;
    const auto air = view::air(f.packet, f.effects, frame, {}, glm::vec3(1), true, 0);
    const auto half = glm::vec3(1) + .5f * f.packet.distant.mean;
    require(glm::vec3(air.camera.work.medium.ambient) == half && glm::vec3(air.camera.work.drops.frame.around[0]) == f.packet.distant.lobes[0],
            "The weather of a view forgot the picture of the sky");
}

// Answers for a graphics card that is not there. The log holds what a view asked for, and in which order.
struct Adapter {
    std::string log;
    float stored = .25f; // Of the sky. See SkyWork::stored.
    bool linear = false;
    RayShadowState rays;
    std::uint64_t reserved = 1; // Something that no view asks for.
    detail::ReflectionHistory before;
    [[nodiscard]] float scale() const { return stored; }
    [[nodiscard]] glm::vec2 carried() const { return {3, 4}; }
    [[nodiscard]] glm::vec3 lightning() const { return {}; }
    [[nodiscard]] bool cloudy() const { return true; }
};

void prepared() {
    Fixture f;
    Adapter card;
    const Lighting light{.exposure = 2};
    detail::Constants frame{};
    frame.radiance = glm::vec4(1);
    frame.vp = glm::perspective(.7f, 16.f / 9, .1f, 100.f);
    frame.reserved[1] = {2, 0, 0, 1};
    frame.screen = {640, 360, 1.f / 640, 1.f / 360};
    frame.temporal.x = .9f;
    detail::ViewState state{.samples = 1, .output = {1280, 720}};
    bool opened = false, reflects = false;
    const auto prepare = [&] {
        card.log.clear();
        const auto note = [&](const char* name) { card.log += card.log.empty() ? name : std::string(" ") + name; };
        using Prepared = view::Prepared<detail::Constants>;
        return view::prepare(
            frame, f.packet, light, f.effects,
            {.scene = f.scene, .state = state, .surfaces = f.has, .lights = {true, true, true}, .room = {1 << 20, 1 << 20, UINT64_MAX},
             .bounce = {0, 0, false}, .behind = {.opened = opened}, .froxels = 1 << 20},
            [&] { return note("fits"), true; },
            [&](const detail::SkyWork::Inputs& in) -> const Adapter& {
                require(in.size == glm::uvec2(640, 360) && in.gain == 2, "The sky is planned for another view");
                return note("open"), card;
            },
            [&](Prepared& now) {
                note("display");
                now.frame.temporal.w = card.linear ? 5.f : 0.f; // As an automatic exposure does.
                return card.linear;
            },
            [&](const detail::LobeRoute&, const detail::Constants&) { return note("holds"), true; },
            [&](Prepared& now) {
                note("trace");
                now.frame.rays.x = card.rays.drawn;
                return card.rays;
            },
            [&](const Prepared&, std::uint64_t bytes) { note("reserve"), card.reserved = bytes; },
            [&](const Prepared&) { return note("occlude"), glm::vec4(.5f, 0, 320, 180); },
            [&] { return note("past"), reflects ? &card.before : nullptr; });
    };

    f.packet.opaque = f.packet.transparent = {};
    const auto plain = prepare();
    require(card.log == "display trace reserve occlude past" && !card.reserved, "A plain view asks for more than it needs");
    require(!plain.opened && !plain.pictured && !plain.contact && !plain.contacts.count && !plain.reflection.active && !plain.air.camera.fogged,
            "A plain view draws effects");
    auto same = frame;
    same.occlusion = {.5f, 0, 320, 180};
    require(!std::memcmp(&same, &plain.frame, sizeof(same)), "A plain view changed its constants");

    // Everything at once. The order is that of the needs: each step reads what an earlier one wrote.
    f.packet.opaque = {2};
    constexpr std::array<uint32_t, 9> pages{0, 0, 0, 0, 0, 0, 1, 0, 1}; // One lamp has a shadow page.
    f.packet.shadowWords = pages;
    f.effects.ambientOcclusion.enabled = f.effects.contactShadows.enabled = true;
    f.effects.fog.extinction = .02f;
    f.effects.environmentScale = .5f;
    f.effects.reflections = .75f;
    card.before.source.store(f.packet.camera, 2, state.output, false);
    card.before.frame = 7;
    opened = reflects = card.linear = true;
    const auto full = prepare();
    require(card.log == "fits open display holds trace reserve occlude past", "Another order of the answers");
    require(full.surfaces.scatter == ScatterMode::blur && full.opened && full.pictured && full.linear, "A part of the view is missing");
    require(full.frame.reserved[0].w == 2 && full.air.camera.fogged && full.air.camera.clear &&
                full.air.table.at[unsigned(detail::AirPart::clouds)], "The air does not read the sky of its view");
    require(full.contact && full.contacts.sun && full.frame.contact.x == float(full.lights.shade / 4) &&
                card.reserved == full.lights.shade + detail::contactBytes(640, 360, true), "Contacts and their room disagree");
    require(full.reflection.active && full.reflection.usable && full.reflection.index == 7 && !full.cut, "Reflections lost their history");
    require(full.frame.occlusion == glm::vec4(.5f, 2, 320, 180) && full.front().occlusion == glm::vec4(.5f, -1, 320, 180) &&
                full.front().clear.w == full.frame.clear.w && full.front().temporal.w == 5, "The surfaces in front read their own reflections");

    // A mirror takes the gain of the display and the history of its own view, but no shade of pixels.
    auto& mirror = f.packet.mirror;
    mirror.index = 0;
    mirror.size = {320, 180};
    mirror.moving = true;
    const auto mirrored = prepare();
    const auto behind = mirrored.mirrored(mirror, card.before);
    require(mirrored.frame.occlusion.y == 6 && mirrored.front().occlusion.y == -1, "A moving mirror is not marked");
    require(behind.temporal.w == 5 && !behind.temporal.x && behind.contact == glm::vec4(0) && behind.occlusion.y == -2 &&
                behind.screen.x == 320, "The camera behind the mirror takes the shade or a strange history");
    card.before.source.plane = 0, card.before.source.extent = mirror.size, card.before.source.moving = true;
    require(prepare().mirrored(mirror, card.before).temporal.x == .9f, "A steady mirror lost its history");
    mirror = {};

    // Rays take the words of the contact shadows. A light that no ray can shade leaves them alone.
    card.rays = {.drawn = true, .lamps = 1};
    const auto traced = prepare();
    require(!traced.contact && !traced.contacts.count && traced.rays.lamps == 1 && traced.frame.rays.x == 1 && !traced.frame.contact.x &&
                card.reserved == traced.lights.shade, "Two techniques shade one light");
    card.rays = {.reason = "No"};
    require(prepare().contact, "A refusal of the rays took the contact shadows");

    f.packet.effectCut = true;
    const auto cut = prepare();
    require(cut.cut && cut.reflection.active && !cut.reflection.usable && !cut.reflection.index, "A cut keeps reflections");
    f.effects.measurement = Measurement::illuminance;
    require(!prepare().reflection.active && !prepare().pictured, "A measurement shows reflections or a sky");
}

// An effect that writes down what is asked of it.
struct Noted {
    std::string& log;
    char name;
    bool made = true;
    [[nodiscard]] bool ready() const { return made; }
    void submitted() { log += name; }
    void lost() { log += name; }
    void release(unsigned view) { log += name + std::to_string(view); }
};
struct Fenced {
    std::uint64_t last = 0;
    void submitted(std::uint64_t serial) { last = serial; }
};
struct Slotted {
    void submitted(unsigned slot);
};
template<class Effect>
concept TakesSerial = requires(Effect effect, passes::handover::Serial serial) { effect.submitted(serial); };
static_assert(TakesSerial<Fenced> && !TakesSerial<Slotted>, "The number of a submission counts as that of a view");

void handover() {
    std::string log;
    Noted sky{log, 's'}, resting{log, 'r', false};
    Fenced fenced;
    std::optional<Noted> fog;
    Noted* none = nullptr;
    const auto smoke = std::make_unique<Noted>(log, 'g');
    passes::submitted(1ull << 40, sky, fog, none, smoke, resting, fenced);
    require(log == "sgr" && fenced.last == 1ull << 40, "A commit missed an effect, ran twice or cut the serial");
    log.clear();
    fog.emplace(log, 'f');
    passes::lost(fog, none, smoke, resting);
    require(log == "fgr", "A loss missed an effect");
    log.clear();
    passes::released(3, sky, fog, none, resting);
    require(log == "s3f3", "A release asked an effect without programs");
}
} // namespace

int main() try {
    surfaces();
    lights();
    air();
    distant();
    prepared();
    handover();
    std::cout << "View plan: passed\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
