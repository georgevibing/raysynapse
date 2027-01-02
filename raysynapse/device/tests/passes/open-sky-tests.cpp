// SPDX-License-Identifier: MIT
#include "../../../materials/sky.hpp"
#include "../../passes/open-sky.hpp"
#include "recorded.hpp"
#include <cstdio>
#include <cstring>
#include <set>

// The tables of the open sky and the light that it gives, over days, nights and frames that never ran.
namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::detail;
using raysynapse::gpu::test::Recorded;
using Sky = passes::sky::OpenSky<Recorded>;
using Work = Recorded::Recorder::Work;
namespace render = raysynapse::render;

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

// A scene with one sample, and one with four and reversed depth.
constexpr std::array targets{Sky::Passes{{1, false}, {1, false}}, Sky::Passes{{4, true}, {4, true}}};

struct Player {
    static constexpr unsigned side = 9;
    Recorded gpu;
    Sky pass;
    render::OpenSky sky;
    std::set<unsigned> shown;
    bool many = false; // The scene has four samples.
    int scattered = 0, latest = 0; // The table of repeated scattering that the last submitted frame left, and this one.
    std::array<int, 3> atlases{};

    explicit Player(unsigned views = 1, std::span<const std::uint16_t> local = {}) {
        sky.tier = render::SkyTier::medium;
        sky.sun = {.3f, .8f, .5f};
        pass.create(gpu, side, local, views, targets);
    }
    void plan(unsigned view = 0) {
        render::Perspective camera{{0, 1.7f, -60}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
        sky.time += 1 / 60., sky.driftX += .2;
        pass.plan(gpu, view, sky, camera, {.size = {640, 360}, .cut = shown.insert(view).second || pass.arrives(view), .many = many}, [] { return true; });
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
        gpu.next(), pass.submitted();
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
    // The list is never submitted, and only the next plan detects that.
    void lose(bool told = true) {
        gpu.idle();
        gpu.abandon();
        if (told)
            pass.lost();
    }
};

// A day in two views. Nothing waits, and a sky that goes on binds its tables only as its atlases take turns.
void day() {
    Player player(2);
    check(player.gpu.kernels == 12 + 2 * int(targets.size()), "A program was made twice, or one is missing");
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
    refused("does not fit the atlas", [&] { other.create(gpu, side, std::array<std::uint16_t, 16>{}, 1, {}); });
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
    // The window gets another size while the clouds rest.
    const auto marches = [&](Recorded::Source depth) {
        depth.id = -5, depth.texel = rhi::Texel::exact;
        player.plan();
        auto frame = player.record();
        player.pass.march(player.gpu, frame, depth);
        check(std::ranges::any_of(frame.work, [](const auto& each) { return std::ranges::contains(each.reads, -5); }), "No cloud looked at the depth");
        player.send();
    };
    check(!raysynapse::gpu::test::comesBack(player.gpu, marches, [] {}), "The test does not see who holds on to a depth");
    check(raysynapse::gpu::test::comesBack(player.gpu, marches, [&] { player.pass.unbind(0); }), "The clouds keep the depth of a window that is gone");
    player.sky.clouds = {};
    while (player.pass.work.clouds.items[CLOUD_WHOLE].wanted())
        player.frame();
    check(player.binds(1), "A table held on to clouds that are gone");
    for (unsigned i = 0; i < 20; ++i)
        player.frame(i % 5 == 4);
    check(!player.pass.cloudy() && player.gpu.waits == 0, "The clouds stayed, or their end waited for the graphics card");
}

// The game tries a view again whose list never ran, and sees what it would have seen without that. Direct3D 12 and a browser tell
// the sky at once, Vulkan leaves it to the next plan. The lost view can be another one, or go away before the next plan.
void losing() {
    for (const bool told : {true, false}) {
        Player steady(2), hit(2);
        const auto frame = [](Player& player, unsigned view) {
            player.plan(view);
            auto recorder = player.record();
            if (player.pass.marched())
                player.pass.march(player.gpu, recorder, {.id = -5, .texel = rhi::Texel::exact});
            recorder.done();
            return recorder;
        };
        for (unsigned i = 0; i < 260; ++i) {
            for (auto* each : {&steady, &hit}) {
                each->sky.clouds.cover = i < 20 ? 0.f : i < 200 ? .5f : .8f;
                each->sky.sun = glm::normalize(glm::vec3(.3f + .002f * float(i), .8f, .5f));
            }
            const unsigned view = i % 5 == 4;
            if (i % 3 != 2 || i < 40) {
                const auto sky = hit.sky;
                const auto shown = hit.shown;
                frame(hit, i % 4 == 1 ? 1 - view : view);
                hit.lose(told);
                hit.sky = sky, hit.shown = shown;
            }
            if (i % 50 == 49)
                for (auto* each : {&steady, &hit}) {
                    each->gpu.idle();
                    each->pass.release(0);
                }
            const auto wanted = frame(steady, view), found = frame(hit, view);
            const auto same = [](const Work& a, const Work& b) { return a.kernel == b.kernel && a.groups == b.groups && a.constants == b.constants; };
            check(std::ranges::equal(wanted.work, found.work, same), "A frame that never ran changed frame " + std::to_string(i));
            check(steady.pass.carried() == hit.pass.carried() && steady.pass.newest == hit.pass.newest && steady.pass.scale() == hit.pass.scale() &&
                      steady.pass.age() == hit.pass.age() && steady.pass.memory() == hit.pass.memory(), "The sky does not go on from the frame before");
            steady.send(), hit.send();
        }
        check(hit.pass.marched() && hit.pass.carried().x > 0, "No low clouds stood in the sky");
    }
}

// What a view draws into its scene, with the depth that a pass over it reads.
struct Drawn {
    std::vector<Recorded::Scene::Draw> open, mirror, over;
    int bound = 0; // Tables of the first two.
};
Recorded::Source surfaces(unsigned samples) { return {.id = -5, .texel = rhi::Texel::exact, .samples = samples}; }
Drawn draw(Player& player, unsigned samples, unsigned view = 0) {
    const bool reversed = player.many = samples == 4;
    player.plan(view);
    auto recorder = player.record();
    auto scene = [&] { return Recorded::Scene{.gpu = player.gpu, .samples = samples, .depth = -5, .writes = true}; };
    auto open = scene(), mirror = scene(), over = scene();
    const auto fills = player.gpu.fills;
    player.pass.draw(player.gpu, mirror, samples, reversed, true);
    player.pass.draw(player.gpu, open, samples, reversed, false);
    const auto bound = int(player.gpu.fills - fills);
    if (player.pass.marched()) {
        player.pass.march(player.gpu, recorder, surfaces(samples));
        over.writes = false;
        player.pass.lay(player.gpu, over, surfaces(samples), samples, reversed);
    }
    recorder.done();
    player.send();
    return {open.draws, mirror.draws, over.draws, bound};
}
// The picture on the far plane, stars, clouds and lightning, in scenes with one sample and with four.
void draws() {
    using Names = std::vector<std::string>;
    const auto names = [](const auto& draws) {
        Names all;
        for (const auto& each : draws)
            all.push_back(each.program);
        return all;
    };
    const auto same = [](const auto& held, const std::vector<std::byte>& bytes) { return bytes.size() == sizeof(held) && !std::memcmp(&held, bytes.data(), sizeof(held)); };
    for (const unsigned samples : {1u, 4u}) {
        const bool reversed = samples == 4;
        Player player(2);
        const auto id = [&](std::uint32_t item) { return player.pass.cloud(player.gpu, item).id; };
        player.sky.sun = {.1f, -.9f, .2f};
        auto night = draw(player, samples);
        check(names(night.open) == Names{"open-sky-ps", "open-sky-stars-ps"} && names(night.mirror) == names(night.open) && night.over.empty(), "A clear night");
        const auto& [picture, stars] = std::tie(night.open[0], night.open[1]);
        check(!picture.over && stars.over && picture.reversed == reversed && stars.reversed == reversed && picture.reads == stars.reads, "The stars lie over the picture");
        check(picture.vertices.each == 3 && picture.vertices.many == 1 && stars.vertices.each == 3 && stars.vertices.many == player.pass.work.stars, "One triangle, and one for each star");
        check(same(player.pass.work.now.frame, picture.blocks[0]) && picture.blocks.size() == 2, "The picture has the constants of its view");
        for (unsigned i = 0; i < 40; ++i)
            draw(player, samples, i % 5 == 4);
        check(!draw(player, samples, 1).bound, "A steady night bound its tables again");
        player.sky.tier = render::SkyTier::high; // Another milky way, in a list that never runs.
        player.plan();
        (void)player.record();
        player.lose();
        player.sky.tier = render::SkyTier::medium;
        check(draw(player, samples, 1).bound == 2, "A table held on to a picture that was replaced");
        player.sky.sun = {.3f, .8f, .5f};
        for (unsigned i = 0; i < 40; ++i)
            draw(player, samples, i % 5 == 4);
        const auto fills = player.gpu.fills;
        const auto day = draw(player, samples, 1);
        check(names(day.open) == Names{"open-sky-ps"} && player.gpu.fills == fills, "A steady view bound its tables again, or has stars at noon");
        check(player.gpu.kernels == 12 + 2 * int(targets.size()), "A clear sky has programs of clouds");

        const auto kept = player.pass.memory();
        player.sky.clouds.cover = .5f, player.sky.highClouds.veil = .5f;
        player.sky.clouds.storms[0] = {.x = 9000, .z = -9000, .radius = 5000, .flashes = 30};
        bool lit = false, turns = false;
        std::set<int> whole;
        for (unsigned i = 0; i < 3000 && !(lit && turns && whole.size() == 3); ++i) {
            if (i == 200) // Other weather, which comes in a second picture.
                player.sky.clouds.heaps = .9f, player.sky.clouds.height = 2500;
            const unsigned view = i % 7 == 6;
            const auto now = draw(player, samples, view);
            const auto& clouds = player.pass.work.clouds;
            if (!clouds.on)
                continue;
            const auto near = samples == 4 ? "open-sky-over-near-many" : "open-sky-over-near";
            check(player.pass.own() && names(now.open) == Names{"open-sky-ps"} && names(now.mirror) == Names{"open-sky-ps", "open-sky-over-whole"}, "A mirror has the clouds of the whole sky");
            const auto& mirrored = now.mirror[1];
            check(mirrored.over && mirrored.reads[1] == id(clouds.whole[0]) && mirrored.reads[2] == id(clouds.whole[1]) && same(clouds.over, mirrored.blocks[1]), "The older picture of the whole sky comes first");
            whole.insert(mirrored.reads[1]);
            check(now.open[0].reads[5] == id(clouds.high) && now.open[0].reads[6] == id(clouds.shafts) && now.mirror[0].reads[5] != id(HIGH_SKY), "Only the view has high clouds of its own");
            check(clouds.marched || now.over.empty(), "Clouds over surfaces without a march");
            if (!clouds.marched) // The maps come first.
                continue;
            auto expected = Names{"open-sky-over-plane", near};
            if (!clouds.bolts.empty())
                expected.push_back("open-sky-bolts-ps");
            check(names(now.over) == expected, "What lies over the surfaces");
            const std::vector rays{now.over[0].reads[0], id(clouds.picture[0]), id(clouds.distances[0]), -5, now.over[0].reads[0], id(clouds.picture[1]), id(clouds.distances[1])};
            check(now.over[0].reads == rays && now.over[1].reads == rays && now.over[0].reversed == reversed && now.over[1].over, "Both read the rays of this view and its depth");
            turns |= clouds.distances[1] != clouds.distances[0];
            if (clouds.bolts.empty())
                continue;
            lit = true;
            const auto& bolt = now.over[2];
            check(bolt.over && !bolt.reversed && bolt.vertices.each == 6 && bolt.vertices.many == clouds.bolts.size() && bolt.reads[1] == id(clouds.picture[clouds.flashes]) &&
                      bolt.reads[2] == id(clouds.distances[clouds.flashes]), "Two triangles for each piece of a bolt");
            check(!std::memcmp(player.gpu.world->items.at(bolt.reads[3]).constants.data(), clouds.bolts.data(), clouds.bolts.size() * sizeof(BoltPiece)), "The pieces of the bolt");
        }
        check(lit && turns && whole.size() == 3, "The storm has no lightning, or the sky stands still");
        check(player.pass.memory() > kept && player.gpu.waits == 1, "Only a lost list waits for the graphics card");
        const auto kernels = player.gpu.kernels;
        for (unsigned i = 0; i < 20; ++i)
            draw(player, samples, i % 7 == 6);
        check(player.gpu.kernels == kernels, "A program of the clouds was made twice");
        refused("no programs for a scene with this many samples", [&] { draw(player, 2); });
    }
}

// Clouds come with their programs. One that never does is named, while clouds are wanted. Another camera brings scenes of its own.
void programs() {
    Player player;
    player.sky.clouds.cover = .5f;
    const auto plan = [&] {
        player.sky.time += 1 / 60.;
        player.pass.plan(player.gpu, 0, player.sky, {{0, 1.7f, -60}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f}, {.size = {640, 360}}, [&] { return player.pass.want(player.gpu); });
        (void)player.record();
        player.send();
    };
    plan();
    check(player.pass.waits() && !player.pass.cloudy() && player.pass.fault().empty(), "Clouds came before their programs");
    check(player.gpu.kernels == 12 + int(clouds::programs.size()) + 6 * int(targets.size()), "Not all programs of the clouds were asked for at once");
    for (auto& [name, state] : player.gpu.world->later)
        if (name != "open-sky-bolts-ps")
            state = rhi::Compiled::ready;
    plan();
    check(player.pass.waits() && player.pass.fault().empty(), "Lightning has no program yet");
    player.gpu.world->later["open-sky-bolts-ps"] = rhi::Compiled::refused;
    plan();
    check(player.pass.waits() && !player.pass.fault().empty(), "Nobody says why the clouds never come");
    player.sky.clouds = {};
    plan();
    check(player.pass.fault().empty(), "A fault of clouds that nobody wants");

    Player old, camera;
    camera.gpu.world = old.gpu.world; // One device.
    draw(old, 1);
    old.gpu.idle();
    const auto places = old.gpu.places;
    old.pass.adopt(camera.pass);
    draw(old, 4);
    check(old.gpu.places > places, "The tables of another camera's programs were kept");
}

// A view has a buffer for its lightning before the first bolt, and takes it along when it goes.
void storm() {
    Player player;
    player.sky.clouds.cover = .5f;
    player.frame();
    const auto calm = player.gpu.alive();
    player.sky.clouds.storms[0] = {.x = 9000, .z = -9000, .radius = 5000, .flashes = 30};
    const auto quiet = player.pass.memory();
    player.gpu.refuse = 1;
    player.plan();
    refused("Allocation failed", [&] { player.pass.prepare(player.gpu); });
    player.lose();
    check(player.pass.memory() == quiet, "A buffer that was refused counts");
    player.frame();
    check(std::ranges::any_of(player.gpu.world->items, [](const auto& each) { return each.second.alive && each.second.fed && each.second.bytes == boltMost * sizeof(BoltPiece); }),
          "A refused buffer does not come again");
    check(player.pass.mayFlash() && player.pass.work.clouds.bolts.empty() && player.gpu.alive() > calm, "The first bolt waits for its buffer");
    const auto held = player.pass.memory();
    player.gpu.idle();
    player.pass.release(0);
    check(held - player.pass.memory() == boltMost * sizeof(BoltPiece), "The pieces of a bolt stayed behind");
    const auto less = player.gpu.alive();
    draw(player, 1);
    check(player.gpu.alive() > less, "The view comes back without a buffer");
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
    // The volume gives way to a larger one, and no far air follows.
    const auto fills = [&](Recorded::Source from) {
        from.id = -3;
        player.plan();
        auto recorder = player.record();
        player.pass.farAir(player.gpu, recorder, {from, true}, table);
        player.send();
    };
    check(!raysynapse::gpu::test::comesBack(player.gpu, fills, [] {}), "The test does not see who holds on to a volume");
    check(raysynapse::gpu::test::comesBack(player.gpu, fills, [&] { player.pass.unbindAir(); }), "The far air keeps a volume that is gone");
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
        losing();
        draws();
        programs();
        storm();
        air();
        room();
        std::puts("Open sky: a day, a night, lost lists, clouds, draws, programs, a storm, far air and no room passed");
        return 0;
    } catch (const std::exception& issue) {
        std::printf("%s\n", issue.what());
        return 1;
    }
}
