// SPDX-License-Identifier: MIT
#include "../../../materials/sky.hpp"
#include "../../passes/open-sky.hpp"
#include "recorded.hpp"
#include <cstdio>
#include <cstring>
#include <set>

// The tables of the open sky and the light that it gives, over days, nights and frames that never ran.
namespace {
using namespace engine::gpu;
using namespace engine::gpu::detail;
using engine::gpu::test::Recorded;
using Sky = passes::sky::OpenSky<Recorded>;
using Work = Recorded::Recorder::Work;
namespace render = engine::render;

void check(bool ok, const std::string& what) {
    if (!ok)
        throw std::runtime_error(what);
}
void refused(std::string_view reason, auto call) {
    try {
        call();
    } catch (const std::exception& issue) {
        return check(std::string_view(issue.what()).contains(reason), issue.what());
    }
    check(false, "Not refused: " + std::string(reason));
}
std::ptrdiff_t count(const Recorded::Recorder& recorder, std::string_view program) { return std::ranges::count(recorder.work, program, &Work::kernel); }

struct Player {
    static constexpr unsigned side = 9;
    Recorded gpu;
    Sky pass;
    render::OpenSky sky;
    std::set<unsigned> shown;
    SkyWork before;
    int scattered = 0, latest = 0; // The table of repeated scattering that the last submitted frame left, and this one.
    std::array<int, 3> atlases{};

    explicit Player(unsigned views = 1, std::span<const std::uint16_t> local = {}) {
        sky.tier = render::SkyTier::medium;
        sky.sun = {.3f, .8f, .5f};
        pass.create(gpu, side, local, views);
    }
    void plan(unsigned view = 0) {
        render::Perspective camera{{0, 1.7f, -60}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
        sky.time += 1 / 60., sky.driftX += .2;
        before = pass.work;
        pass.next(gpu);
        pass.plan(view, sky, camera, {.size = {640, 360}, .cut = shown.insert(view).second || pass.arrives(view)}, [] { return true; });
    }
    // Runs what the schedule says, in its order and with the constants of each step.
    Recorded::Recorder record() {
        const auto& clouds = pass.work.clouds;
        passes::sky::Schedule wanted;
        wanted.prepare(pass.work, pass.newest, pass.blank);
        pass.prepare(gpu);
        Recorded::Recorder recorder(gpu);
        recorder.disjoint = true; // Tiles of one atlas, and passes of the clouds.
        pass.record(gpu, recorder);
        recorder.done();

        static constexpr std::array airs{"open-sky-through", "open-sky-again", "open-sky-galaxy", "open-sky-view"};
        static constexpr std::array lights{"open-sky-table", "open-sky-whole", "open-sky-smaller", "open-sky-tile",
                                           "open-sky-lobes", "open-sky-blend", "open-sky-shine"};
        std::vector<const Work*> found;
        for (const auto& each : recorder.work)
            if (std::ranges::contains(airs, each.kernel) || std::ranges::contains(lights, each.kernel))
                found.push_back(&each);
        check(found.size() == wanted.atmosphere().size() + wanted.lighting().size(), "Another number of passes ran");
        auto next = found.begin();
        const auto same = [&](const char* program, glm::uvec3 groups) -> const Work& {
            const auto& each = **next++;
            check(each.kernel == program && each.groups == rhi::Groups{groups.x, groups.y, groups.z}, "Another program ran than " + std::string(program));
            return each;
        };
        latest = scattered;
        for (const auto& op : wanted.atmosphere()) {
            const auto& each = same(airs[unsigned(op.pass)], op.groups);
            const auto frame = each.block<SkyFrame>();
            check(!std::memcmp(&frame, &pass.work.now.frame, sizeof(frame)), "A table of the air read another frame");
            if (op.pass == passes::sky::Air::scatter) {
                check(!latest || each.reads.back() == latest, "Scattering goes on from the last turn that ran");
                latest = each.writes[0];
            } else if (op.pass == passes::sky::Air::view)
                check(each.reads.back() == latest, "The view reads the last turn");
        }
        for (const auto& op : wanted.lighting()) {
            const auto& each = same(lights[unsigned(op.pass)], op.groups);
            if (op.pass == passes::sky::Light::smaller) {
                check(each.from == op.input && each.reads == each.writes, "A level comes from the one before it");
                continue;
            }
            const auto values = each.block<SkyLightStep>();
            check(!std::memcmp(&values, &pass.work.light[op.snapshot], sizeof(values)), "A step read the constants of another");
            const auto& shine = pass.work.now.shine;
            if (op.pass == passes::sky::Light::table)
                atlases[op.output] = each.writes[0];
            else if (op.pass == passes::sky::Light::blend)
                check(each.reads[1] == atlases[shine.older] && each.reads[2] == atlases[shine.newer], "Two other atlases blend");
            else if (op.pass == passes::sky::Light::whole && clouds.on)
                check(each.reads[5] == pass.cloud(gpu, clouds.whole[1]).id && each.reads[6] == pass.cloud(gpu, clouds.whole[0]).id,
                      "The whole sky took over from the wrong picture of its clouds");
        }
        const auto over = pass.over(gpu);
        const CloudOver nothing;
        check(!std::memcmp(&gpu.world->items.at(over.id).constants[over.at], clouds.on ? &clouds.over : &nothing, sizeof(nothing)), "What the draws of the clouds read");
        return recorder;
    }
    Recorded::Recorder frame(unsigned view = 0) {
        plan(view);
        auto recorder = record();
        send();
        return recorder;
    }
    void send() {
        gpu.next();
        scattered = latest;
    }
    // How many tables a frame binds.
    int binds(unsigned view) {
        const auto fills = gpu.fills;
        frame(view);
        return gpu.fills - fills;
    }
    // Whether a frame of a clear sky found none of its tables bound.
    bool fresh(unsigned view) {
        const auto fills = gpu.fills;
        const auto recorder = frame(view);
        return gpu.fills - fills == std::ptrdiff_t(recorder.work.size()) - count(recorder, "zero");
    }
    void lose() {
        gpu.idle();
        gpu.abandon();
        pass.work = before;
        pass.lost();
    }
};

// A day in two views. Nothing waits, and a sky that goes on binds its tables only as its atlases take turns.
void day() {
    Player player(2);
    check(player.gpu.kernels == 12, "A program was made twice, or one is missing");
    const auto held = player.gpu.alive();
    const auto start = player.frame();
    check(start.labels == std::vector<std::string>{"Open sky"}, "The scopes of a clear sky");
    check(count(start, "zero") == 13 && count(start, "open-sky-table") == 3 && count(start, "open-sky-tile") == skyTiles, "The first frame does all at once");
    for (unsigned i = 0; i < 200; ++i) {
        const auto next = player.frame(i % 4 == 3);
        check(!count(next, "zero") && !count(next, "open-sky-table"), "A frame started again");
        check(count(next, "open-sky-shine") == 1 && count(next, "open-sky-view") == 1, "Each view has its own picture and light");
    }
    const auto fills = player.gpu.fills;
    for (unsigned i = 0; i < 200; ++i) {
        player.sky.sun = glm::normalize(glm::vec3(.3f + .0001f * float(i), .8f, .5f));
        player.frame();
    }
    check(player.gpu.fills - fills <= 200 * 1.5, "A steady sky bound more tables than its atlases need");
    check(player.gpu.waits == 0, "A frame waited for the graphics card");
    for (unsigned i = 0; i < 3; ++i) { // A turn of scattering that never ran.
        player.sky.air.visibility *= .98f;
        const auto newest = player.pass.newest;
        player.plan();
        (void)player.record();
        check(player.pass.newest != newest, "Other air takes a turn of scattering");
        player.lose();
        player.frame();
    }
    check(player.gpu.alive() == held + 2 * long(Recorded::flights), "A clear sky needs one block of constants for each view");
    check(!player.pass.cloudy() && !player.pass.shadow() && player.pass.scale() > 0, "What a clear sky says of itself");
}

// The milky way comes in strips and stays. Another size replaces it without a wait, and a lost list gives it back.
void night() {
    Player player(2);
    player.sky.sun = {.1f, -.9f, .2f};
    const auto day = player.pass.memory();
    const auto strips = [](const Recorded::Recorder& recorder) {
        for (const auto& each : recorder.work)
            if (each.kernel == "open-sky-galaxy")
                return each.groups.y * 8 / skyGalaxyStrip;
        return 0u;
    };
    check(strips(player.frame()) == skyGalaxySize(player.sky.tier).y / skyGalaxyStrip, "A first frame draws all of it");
    const auto bytes = [&] {
        const auto size = skyGalaxySize(player.sky.tier);
        return day + 4ull * size.x * size.y;
    };
    check(player.pass.memory() == bytes() && !strips(player.frame()), "It is drawn once");
    for (unsigned i = 0; i < 40; ++i)
        player.frame(i % 2);
    const auto held = player.gpu.alive();
    const auto old = player.pass.memory();
    const auto settle = [&] {
        for (unsigned i = 0; i < 40; ++i) // Each view meets both tables of scattering in each flight.
            player.frame(i % 5 == 4);
        check(!player.binds(1), "A steady view bound its tables again");
    };
    settle();
    for (const bool lost : {true, false}) {
        player.sky.tier = render::SkyTier::high;
        player.plan();
        const auto recorder = player.record();
        check(count(recorder, "zero") == 1 && strips(recorder) == 1 && player.pass.memory() == bytes(), "Another size starts from zeros");
        if (lost) {
            player.lose();
            player.sky.tier = render::SkyTier::medium;
            check(player.pass.memory() == old && player.gpu.waits == 1, "A lost list left its picture of the milky way behind");
            check(player.fresh(1), "A table held on to a picture that was replaced");
            check(!strips(player.frame()), "The picture from before is whole");
            check(player.fresh(0), "A table held on to the picture of a lost list"); // The flight of that one again.
            settle();
        } else
            player.send();
    }
    check(player.fresh(1), "A table held on to a picture that was replaced");
    player.sky.tier = render::SkyTier::medium; // While frames on their way still read the other one.
    while (strips(player.frame()))
        ;
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        player.frame();
    check(player.gpu.alive() == held && player.gpu.waits == 1, "The larger picture stayed, or its end waited for the graphics card");
}

// What the first list clears and copies is there only after one was submitted.
void beginning() {
    constexpr unsigned side = Player::side, texels = 4 * side * 3 * side;
    std::vector<std::uint16_t> local(4ull * texels);
    for (std::size_t i = 0; i < local.size(); ++i)
        local[i] = std::uint16_t(i);
    Player player(1, local);
    check(player.pass.atlas().size.height == 6 * side, "The atlas of the game lies below that of the sky");
    local.clear();
    const auto held = player.gpu.alive();
    for (const bool lost : {true, true, false}) {
        player.plan();
        const auto recorder = player.record();
        check(count(recorder, "zero") == 13 && count(recorder, "fill") == 1 && count(recorder, "open-sky-table") == 3, "Each list clears until one is submitted");
        const auto copy = std::ranges::find(recorder.work, "fill", &Work::kernel);
        const auto& rows = player.gpu.world->items.at(copy->reads[0]).constants;
        const auto row = rhi::Copy::row(4 * side, 8);
        std::uint16_t value;
        std::memcpy(&value, &rows[(3 * side - 1) * row + 4 * side * 8 - 2], 2);
        check(rows.size() == row * 3 * side && value == std::uint16_t(4 * texels - 1), "The rows of the game lost their place");
        lost ? player.lose() : player.send();
    }
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        check(!count(player.frame(), "fill"), "The atlas of the game went over twice");
    check(player.gpu.alive() == held + long(Recorded::flights), "The rows of the game stayed behind");
    Recorded gpu;
    Sky other;
    refused("does not fit the atlas", [&] { other.create(gpu, side, std::array<std::uint16_t, 16>{}, 1); });
}

// The lists of a sky with clouds run between the tables and the light. The tables let go of clouds that are gone.
void cloudy() {
    Player player(2);
    player.frame(), player.frame(1);
    player.sky.clouds.cover = .5f;
    const auto recorder = player.frame();
    check(recorder.labels == std::vector<std::string>{"Open sky", "Clouds and their light", "Light of the open sky"}, "The scopes of a sky with clouds");
    std::set<int> read;
    for (unsigned i = 0; i < 400; ++i) {
        player.plan(i % 5 == 4);
        auto frame = player.record();
        for (const auto& each : frame.work)
            if (each.kernel == "open-sky-whole" && player.pass.cloudy())
                read.insert(each.reads.begin(), each.reads.end());
        player.pass.march(player.gpu, frame, {.id = -5, .texel = rhi::Texel::exact});
        frame.done();
        check(player.pass.pictures(player.gpu, true)[5] == player.pass.pictures(player.gpu, true)[4], "A mirror has no clouds of its own");
        player.send();
    }
    check(player.pass.cloudy() && player.pass.shadow() && read.contains(player.pass.cloud(player.gpu, CLOUD_WHOLE).id) &&
              read.contains(player.pass.cloud(player.gpu, CLOUD_WHOLE + 2).id), "The light of the sky follows its clouds");
    player.sky.clouds = {};
    while (player.pass.work.clouds.items[CLOUD_WHOLE].wanted())
        player.frame();
    check(player.binds(1), "A table held on to clouds that are gone");
    for (unsigned i = 0; i < 20; ++i)
        player.frame(i % 5 == 4);
    check(!player.pass.cloudy() && player.gpu.waits == 0, "The clouds stayed, or their end waited for the graphics card");
}

// Clear air behind the froxels, in the volume of another pass.
void air() {
    Player player;
    AirTable table;
    table.at[std::size_t(AirPart::clear)] = 77;
    const Recorded::Lent volume{{.id = -3}, true};
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i) {
        player.plan();
        auto recorder = player.record();
        player.pass.farAir(player.gpu, recorder, volume, table);
        recorder.done();
        const auto& last = recorder.work.back();
        const auto values = last.block<AirFarFrame>();
        check(last.reads.back() == player.latest, "The far air reads the last turn of scattering");
        check(recorder.labels.back() == "Far air" && last.writes == std::vector{-3} && values.at == 77 && values.across == airAcross, "The far air");
        player.send();
    }
    // Another volume, then a view that lets go of all.
    player.plan();
    auto recorder = player.record();
    player.pass.farAir(player.gpu, recorder, {{.id = -4}, true}, table);
    player.send();
    player.gpu.idle();
    const auto held = player.gpu.alive();
    player.pass.release(0);
    check(player.gpu.alive() == held - long(Recorded::flights), "A view that is gone kept its constants");
    player.frame();
}

// A frame that finds no room for its tables says so each time, and the sky goes on once there is room.
void room() {
    Player player;
    player.gpu.full = true;
    for (unsigned i = 0; i < 2; ++i) {
        player.plan();
        refused("No room for tables", [&] { player.pass.prepare(player.gpu); });
        player.lose();
    }
    player.gpu.full = false;
    check(count(player.frame(), "open-sky-table") == 3, "The first frame that runs is the first");
}
} // namespace

int main() {
    try {
        day();
        night();
        beginning();
        cloudy();
        air();
        room();
        std::puts("Open sky: a day, a night, lost lists, clouds, far air and no room passed");
        return 0;
    } catch (const std::exception& issue) {
        std::printf("%s\n", issue.what());
        return 1;
    }
}
