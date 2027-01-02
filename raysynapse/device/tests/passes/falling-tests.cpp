// SPDX-License-Identifier: MIT
#include "../../../materials/sky.hpp"
#include "../../passes/falling.hpp"
#include "recorded.hpp"
#include <cstdio>
#include <map>
#include <random>

// The air volume of a view and the weather in it, over storms, dry days and frames that never ran.
namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::detail;
using raysynapse::gpu::test::Recorded;
namespace weather = passes::weather;
using Falling = weather::Falling<Recorded>;
using Work = Recorded::Recorder::Work;
using Bytes = std::vector<std::byte>;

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
Bytes bytesOf(const auto& values) {
    const auto all = std::as_bytes(std::span(values));
    return {all.begin(), all.end()};
}
std::vector<std::string> steps(const Recorded::Recorder& recorder) {
    std::vector<std::string> names;
    for (const auto& each : recorder.work)
        names.push_back(each.kernel);
    return names;
}
using Names = std::vector<std::string>;

enum Lent : int { frame = -1, lights = -2, normals = -3, pageTable = -4, pages = -5, shares = -6, clouds = -7, picture = -8, shown = -10 };

// What a view shows.
struct View {
    ShelterPlan::View plan;
    WeatherWork now;
    FlashHead strike;
    glm::vec3 eye{0};
    std::uint64_t froxels = 0;
    bool falls = false, cloudy = false, sky = false; // `falls`: the plan counts.
};
// The heights of a view, as a map or as the copy in the air.
struct Map {
    int view = -1;
    unsigned generation = 0;
    Bytes header, shade;
    bool operator==(const Map&) const = default;
};
// What the graphics card holds, followed from the commands alone.
struct Card {
    std::map<int, Map> maps; // By their buffer.
    std::map<std::uint64_t, Bytes> air; // The volume, by where the bytes went.
    Map heights;
    AirTable table;     // Of what lies in the volume.
    unsigned above = 0; // The generation of the plan that was drawn last.
};

struct Player {
    Recorded gpu;
    weather::AirVolume<Recorded> air;
    Falling pass;
    std::vector<View> views;
    Card card, before;
    std::array<test::Contents, 2> memory{test::Contents(false), test::Contents(true)}; // On other APIs, and in a browser.
    bool compares = false;                                                             // These two.
    AirTable table;
    bool replaced = false;
    static constexpr auto every = airFarBytes;

    explicit Player(unsigned count = 1, bool paged = true) : views(count) {
        air.create(gpu);
        constexpr std::array scenes{Recorded::SceneLayout{.samples = 1}, Recorded::SceneLayout{.samples = 4}};
        pass.create(gpu, scenes, count, paged);
    }
    // The step of the air in a frame.
    Recorded::Recorder record(unsigned index) {
        auto& view = views[index];
        before = card;
        table = airTable(view.froxels, {0, view.cloudy ? cloudShadowBytes : 0, view.falls ? shelterBytes : 0, view.now.ground ? groundBytes : 0,
                                        view.now.misty ? sizeof(WeatherMediumFrame) : 0});
        const Recorded::Source shadow{.id = clouds}, light{.id = shares};
        const auto old = air.buffer().id;
        replaced = air.begin(gpu, table, view.froxels != 0);
        if (view.cloudy)
            air.clouds(table, shadow);
        check(replaced == (air.buffer().id != old) && air.lit() == (table.bits || view.froxels), "What a view knows of its air");
        check(gpu.world->items.at(air.buffer().id).bytes >= table.bytes, "The parts reach past the air");
        if (replaced || (air.lit() && table != card.table)) { // Parts that moved lie over others.
            const auto header = card.air.extract(0);
            card.air.clear(), card.heights = {}, card.table = table;
            if (!replaced && header)
                card.air[0] = header.mapped();
        }
        Recorded::Recorder recorder(gpu);
        Falling::Mapped roof;
        if (view.falls) {
            const auto draws = [&](const Recorded::Marks& marks, const Recorded::Source& page) {
                check(!marks.numbers, "A map of heights has no stencil");
                PageFrame constants;
                std::memcpy(&constants, gpu.world->items.at(page.id).constants.data(), sizeof(constants));
                check(constants.matrix == shelterMatrix(view.plan.place) && constants.motion == glm::vec4(3, 5, 0, 0), "The draws of the map read other constants");
                card.above = view.plan.generation;
            };
            roof = pass.roof(gpu, recorder, index, view.plan, view.strike, view.eye, {3, 5}, draws);
        }
        if (view.falls || view.now.ground || view.now.misty)
            pass.share(gpu, air, index, table, view.now, view.sky ? &light : nullptr, roof);
        air.record(gpu, recorder);
        recorder.done();
        for (const auto& each : recorder.work)
            follow(each, int(index));
        verify(index, recorder);
        if (compares)
            compare(index, recorder);
        return recorder;
    }
    void follow(const Work& each, int index) {
        if (each.kernel == "load" && each.writes[0] == air.buffer().id) {
            for (const auto& [at, size, bytes, from, start, early] : each.pieces) {
                const auto map = card.maps.find(from);
                if (map == card.maps.end())
                    card.air[at] = from ? Bytes{std::byte(-from)} : bytes;
                else if (at == where(AirPart::shelter) && size == shelterBytes)
                    card.heights = map->second;
                else {
                    check(at == where(AirPart::shelter) + shadeAt && size == shadeBytes, "A part of the heights went to another place");
                    card.heights.shade = map->second.shade;
                }
            }
        } else if (each.kernel == "load") {
            auto& map = card.maps[each.writes[0]];
            map.view = index;
            for (const auto& [at, size, bytes, from, start, early] : each.pieces)
                if (at == shadeAt)
                    shade = bytes;
                else {
                    check(!at && bytes == bytesOf(shelterHeader(views[std::size_t(index)].plan.place)), "The heights say another place");
                    map.header = bytes;
                }
        } else if (each.kernel == "weather-mask")
            card.maps.at(each.writes[0]).generation = card.above;
        else if (each.kernel == "weather-shade")
            card.maps.at(each.writes[0]).shade = shade;
    }
    // What a view reads of its air holds the same everywhere, whatever the queue of a browser brought for a list that was given up.
    void compare(unsigned index, const Recorded::Recorder& recorder) {
        const auto& view = views[index];
        const std::array drawn{view.plan.generation};
        const std::array struck{view.strike.base.z};
        for (auto& each : memory)
            for (const auto& step : recorder.work) {
                each.follow(step);
                if (step.kernel == "weather-mask")
                    each.leave(step.writes[0], HEAD, bytesOf(drawn));
                else if (step.kernel == "weather-shade")
                    each.leave(step.writes[0], shadeAt + FLASH, bytesOf(struck));
            }
        const auto same = [&](AirPart part, std::uint64_t from, std::uint64_t size) {
            const auto at = where(part) + from;
            check(memory[0].of(air.buffer().id, at, size) == memory[1].of(air.buffer().id, at, size), "A frame that was given up left something in the air of a browser");
        };
        if (view.falls) {
            same(AirPart::shelter, 0, HEAD + sizeof(drawn));
            if (view.strike.base.w > 0)
                same(AirPart::shelter, shadeAt, FLASH + sizeof(struck));
        }
        if (view.cloudy)
            same(AirPart::clouds, 0, cloudShadowBytes);
        if (view.now.ground)
            same(AirPart::ground, 0, groundBytes);
        if (view.now.misty)
            same(AirPart::weather, 0, sizeof(WeatherMediumFrame));
    }
    static constexpr std::uint64_t HEAD = 64, FLASH = 48; // The headers of the heights and of the shade.
    [[nodiscard]] std::uint64_t where(AirPart part) const { return 8ull * table.at[unsigned(part)]; }
    void verify(unsigned index, const Recorded::Recorder& recorder) {
        const auto& view = views[index];
        const auto held = card.air.find(0);
        check(held == card.air.end() ? !air.lit() : held->second == bytesOf(airHeader(table)), "The header names other parts than the view has");
        if (view.falls) {
            check(card.heights.view == int(index) && card.heights.generation == view.plan.generation &&
                      card.heights.header == bytesOf(shelterHeader(view.plan.place)), "The air holds the heights of another view, or old ones");
            if (view.strike.base.w > 0)
                check(card.heights.shade == bytesOf(shadeHead(view.plan.place, view.eye, view.strike.base, view.strike.foot)), "The air holds the shade of another flash");
        }
        if (view.cloudy)
            check(card.air.at(where(AirPart::clouds)) == Bytes{std::byte(-clouds)}, "The air lost the shadow of clouds");
        if (view.now.ground)
            check(card.air.at(where(AirPart::ground)) == bytesOf(view.now.header) && card.air.contains(where(AirPart::ground) + sizeof(view.now.header)),
                  "The air lost the ground");
        if (view.now.misty) {
            const auto whole = bytesOf(std::span(&view.now.medium, 1));
            const auto at = where(AirPart::weather);
            check(view.sky ? card.air.at(at) == Bytes{std::byte(-shares)} && card.air.at(at + 12) == Bytes(whole.begin() + 12, whole.end()) : card.air.at(at) == whole,
                  "The air lost the medium, or its light");
        }
        for (const auto& each : recorder.work)
            if (each.kernel == "load")
                check(std::ranges::is_sorted(each.pieces, {}, &Work::Loaded::at), "Pieces in ascending order cost least");
    }
    Recorded::Recorder play(unsigned index = 0) {
        auto recorder = record(index);
        sent();
        return recorder;
    }
    void sent() {
        gpu.next();
        std::ranges::for_each(memory, &test::Contents::next);
    }
    void lose(bool waits = true) {
        card = replaced ? Card{} : before;
        if (waits)
            gpu.idle();
        gpu.abandon();
        std::ranges::for_each(memory, &test::Contents::abandon);
        air.lost(), pass.lost();
    }
    Bytes shade;
};

// Everything, in a fixed order and each at its time.
void storm() {
    Player player;
    auto& view = player.views[0];
    check(steps(player.play()) == Names{"zero"} && steps(player.play()).empty(), "A dry view costs its first frame alone");
    view.falls = view.now.ground = view.now.misty = view.cloudy = view.sky = true;
    view.froxels = 4096;
    view.plan.generation = 1;
    const auto first = player.play();
    check(steps(first) == Names{"mark", "zero", "load", "weather-shelter", "weather-squares", "weather-mask", "zero", "load"}, "The first map");
    check(first.labels == Names{"Shelter", "Heights of shelter"} && first.work[0].area.width == shelterAcross, "The scopes of a map");
    check(first.work[3].groups == rhi::Groups{24, 96, 1} && first.work[4].groups == rhi::Groups{6, 12, 1} && first.work[5].groups == rhi::Groups{12, 96, 1}, "The groups of a map");
    const auto steady = player.play();
    check(steps(steady) == Names{"load"} && steady.work[0].pieces.size() == 5, "A map that stays is not drawn or copied again");
    view.strike.base = {40, 300, 20, 1}, view.strike.foot = {45, 0, 22, 0};
    const auto flash = player.play();
    check(steps(flash) == Names{"load", "weather-shade", "load"} && flash.labels == Names{"Shade of lightning"} && flash.work[1].groups == rhi::Groups{3, 1, 1},
          "A flash finds its shade in the map that is there");
    check(steps(player.play()) == Names{"load"}, "A flash finds its shade once");
    view.eye.x += .25f;
    check(steps(player.play()) == Names{"load"}, "The shade stays within a metre");
    view.eye.x += 2;
    check(steps(player.play()) == Names{"load", "weather-shade", "load"}, "Another metre has another shade");
    ++view.plan.generation, view.plan.place.middle.x += 8;
    check(player.play().labels == Names{"Shelter", "Heights of shelter", "Shade of lightning"}, "A new map has a new shade");
    view = {};
    check(steps(player.play()) == Names{"load"} && steps(player.play()).empty(), "A view that dries up writes its header once");
    check(player.gpu.waits == 0, "The weather waited for the graphics card");
}

// Several views that share one volume, in any order and with frames that never ran. verify() looks at each.
void turns() {
    Player player(3);
    player.compares = true;
    std::mt19937 dice(7);
    const auto once = [&](unsigned in) { return dice() % in == 0; };
    for (unsigned i = 0; i < 4000; ++i) {
        const auto index = dice() % 3;
        auto& view = player.views[index];
        if (once(9))
            view.falls ^= true;
        if (once(9))
            view.now.ground ^= true;
        if (once(9))
            view.now.misty ^= true;
        if (once(9))
            view.cloudy ^= true;
        if (once(9))
            view.sky ^= true;
        if (once(12))
            view.froxels = 1024ull * (dice() % 4);
        if (once(9))
            view.falls = view.now.ground = view.now.misty = view.cloudy = false, view.froxels = 0;
        if (once(12) || !view.plan.generation)
            ++view.plan.generation, view.plan.place.middle.x += 8;
        if (once(5))
            view.strike.base = {40, 300, float(dice() % 5), float(dice() % 2)};
        view.now.header[3] = dice(), view.now.medium.eye.x = float(i);
        (void)player.record(index);
        if (once(11))
            player.lose();
        else
            player.sent();
        player.compares = i < 800; // The bytes of all of them would take a while.
    }
    player.views[1].falls = true;
    (void)player.play(1);
    const auto held = player.gpu.alive();
    const auto bytes = player.pass.memory();
    player.gpu.idle();
    player.pass.release(1);
    check(player.gpu.alive() == held - 1 - long(Recorded::flights) && player.pass.memory() == bytes - shelterBytes, "A view that goes away keeps its map");
    player.views[1].plan.place.middle.x += 8; // Another view, whose plan counts from the start.
    const auto again = player.play(1);
    check(std::ranges::contains(again.labels, std::string("Shelter")), "A view that comes back has no map");
}

// Vulkan clears without waiting for anybody. So a list that never ran must not bring back a clear that the air of a view on its
// way has already had, and has to bring back its own.
void clears() {
    Player player(2);
    for (auto& view : player.views)
        view.now.ground = view.now.misty = true;
    const auto cleared = [&](unsigned index) { return std::ranges::contains(steps(player.record(index)), "zero"); };
    for (unsigned i = 0; i < 2; ++i) {
        check(cleared(0), "Nobody cleared the first air");
        player.lose(false);
    }
    check(cleared(0), "A clear that never ran did not come back");
    player.sent();
    (void)player.record(1);
    player.lose(false);
    check(!cleared(1), "The air was cleared while another view could read it");
    player.sent();
    // A larger volume starts without history for every view.
    player.views[1].froxels = 4096;
    check(cleared(1) && player.replaced, "Nobody cleared a larger air");
    player.lose(false);
    check(cleared(0), "The clear of a larger air never ran and did not come back");
    player.sent();
    check(player.gpu.waits == 0, "The air waited for the graphics card");
}

// A view can end before the step of the air, and what it has recorded until then still runs.
void ends() {
    Player player;
    player.views[0].now.misty = true;
    (void)player.play();
    player.views[0] = {};
    (void)player.air.begin(player.gpu, airTable(0, {}), false);
    player.sent();
    check(steps(player.play()) == Names{"load"} && steps(player.play()).empty(), "The mist of an earlier view stayed in the air");
}

// The drops of a view, after record(). `lend` can change what the others lend for them.
Recorded::Recorder pour(Player& player, unsigned index, unsigned turn, const DropPlan& plan, bool paged, bool sky, const auto& lend, rhi::Extent size = {64, 32}) {
    auto& gpu = player.gpu;
    Falling::Loans loans{.frame = {.id = frame}, .lights = {.id = lights}, .air = gpu.source(player.air.buffer()), .normals = {{.id = normals}}};
    if (paged)
        loans.pageTable = {.id = pageTable}, loans.pageDepth = {{.id = pages, .shape = rhi::Shape::layers, .texel = rhi::Texel::depth}};
    if (sky)
        loans.sky = Recorded::Lent{{.id = shares}};
    Recorded::Recorder recorder(gpu);
    Recorded::Lent scene{{.id = picture - int(turn)}};
    lend(loans, scene);
    player.pass.drops(gpu, recorder, index, turn, plan, loans, scene, {shown, rhi::Format::rgba16f}, size);
    recorder.done();
    return recorder;
}

// Rain in two views. The GPU still works on the first one when the second one is recorded.
void together() {
    Player player(2);
    auto& gpu = player.gpu;
    DropPlan plan;
    plan.count = 192, plan.drops = 180;
    std::array<unsigned, 2> turn{};
    std::vector<Work> work;
    // What the frame of a view used, and whether it wrote there.
    const auto rain = [&](unsigned index) {
        plan.frame.clock.x += 1;
        auto& map = player.views[index].plan; // Each frame draws one.
        ++map.generation, map.place.middle.y += 8;
        work = player.record(index).work;
        for (auto& each : pour(player, index, turn[index], plan, true, true, [](auto&, auto&) {}).work)
            work.push_back(std::move(each));
        turn[index] ^= 1;
        std::map<int, bool> used;
        for (const auto& one : work) {
            for (const auto id : one.reads)
                used[id];
            for (const auto id : one.writes)
                used[id] = true;
        }
        std::erase_if(used, [](const auto& entry) { return entry.first < 0; });
        return used;
    };
    for (auto& view : player.views) {
        view.falls = view.now.ground = view.now.misty = view.sky = true;
        view.strike.base = {40, 300, 20, 1};
    }
    for (unsigned i = 0; i < 4 * Recorded::flights; ++i)
        (void)rain(i % 2), player.sent();
    const auto fills = gpu.fills;
    for (unsigned round = 0; round < 8; ++round) {
        const auto before = rain(0);
        player.sent();
        const auto after = rain(1);
        std::vector<std::string> shared;
        for (const auto& [id, wrote] : after) {
            const auto same = before.find(id);
            if (same == before.end() || !(wrote || same->second))
                continue;
            const auto by = std::ranges::find_if(work, [&](const Work& one) { return std::ranges::contains(one.writes, id); });
            check(by != work.end(), "The second view reads what the first one wrote for itself");
            shared.push_back(by->kernel);
            // The pass of the marks waits for the programs before it. The rest needs an order in this list.
            check(by->kernel == "mark" || gpu.world->items.at(id).opened == gpu.world->frame, "The second view goes on in " + by->kernel + " without an order");
        }
        std::ranges::sort(shared);
        check(shared == Names{"load", "mark", "weather-behind", "weather-drops-pages", "weather-veil-pages"},
              "The views share their air, the map before it is packed, the light behind drops, the drops and the light of distant ones");
        player.sent();
    }
    check(gpu.waits == 0 && gpu.fills == fills, "A view waited for the other one, or bound its tables again");

    // The control: a write without synchronization.
    (void)rain(0);
    const auto drops = std::ranges::find(work, "weather-drops-pages", &Work::kernel)->writes[0];
    player.sent();
    check(gpu.world->busy(gpu.world->items.at(drops).used), "The first view is not on its way");
    const rhi::Slot slot{.access = rhi::BindingAccess::storageWrite};
    const auto program = gpu.kernel({.file = "control", .entry = "control", .label = "Control", .slots = {&slot, 1}});
    auto tables = gpu.tables({.tables = 1, .slots = {&slot, 1}});
    gpu.fill(tables, 0, program, std::array{Recorded::Source{.id = drops}});
    refused("wrong state", [&] {
        Recorded::Recorder recorder(gpu);
        recorder.begin("Control");
        recorder.dispatch(program, tables, 0, rhi::Groups{1, 1});
    });
}

void drops() {
    for (const bool paged : {false, true}) {
        Player player(2, paged);
        auto& gpu = player.gpu;
        DropPlan plan;
        plan.count = 192, plan.drops = 180;
        unsigned turn = 0;
        std::array<decltype(Recorded::Source::memory), 6> keeps; // What the owner of each loan has for it.
        const auto fall = [&](unsigned index, bool sky, rhi::Extent size = {64, 32}) {
            (void)player.record(index);
            plan.frame.clock.x += 1;
            auto recorder = pour(player, index, turn, plan, paged, sky, [&](Falling::Loans& loans, Recorded::Lent& scene) {
                for (auto* each = keeps.data(); auto* const to : {&loans.lights, &loans.air, &loans.normals.source, &scene.source, &loans.pageTable, &loans.pageDepth.source})
                    if (*each++)
                        to->memory = each[-1];
            }, size);
            gpu.next();
            turn ^= 1;
            return recorder;
        };
        for (const bool sky : {true, false}) {
            const auto one = fall(0, sky);
            const std::string kind = paged ? "-pages" : "";
            Names wanted{"weather-behind", "weather-drops" + kind, "weather-veil" + kind, "open", "weather-veil-ps", "weather-drops-ps"};
            if (sky)
                wanted.insert(wanted.begin(), "patch");
            check(steps(one) == wanted && one.labels == Names{"Move drops", "Drops"}, "The steps of the drops");
            const auto* const work = &one.work[sky];
            check(work[0].groups == rhi::Groups{behindAcross, behindDown, 1} && work[1].groups == rhi::Groups{3, 1, 1} &&
                      work[2].groups == rhi::Groups{8, 5, veilShells}, "The groups of the drops");
            const auto light = work[0].writes[0], near = work[1].writes[0], far = work[2].writes[0];
            check(work[0].reads.back() == picture - int(turn ^ 1) && std::ranges::contains(work[1].reads, light) && std::ranges::contains(work[2].reads, light),
                  "Drops are lit by another picture");
            check(std::ranges::contains(work[1].reads, player.air.buffer().id) && std::ranges::contains(work[2].reads, player.air.buffer().id), "Drops fall in other air");
            for (const auto* draw : {&work[4], &work[5]})
                check(draw->reads == std::vector<int>{draw->reads[0], near, picture - int(turn ^ 1), far} && draw->writes == std::vector<int>{shown} &&
                          draw->area.width == 64 && draw->area.height == 32, "A draw of the drops shows another thing");
            check(!work[3].cleared && work[4].vertices.each == 3 && work[4].vertices.many == 1 && work[5].vertices.each == 4 && work[5].vertices.many == 192,
                  "Distant drops cover the picture, and each near one has four corners");
            for (const unsigned i : {0u, 4u, 5u})
                check(work[i].block<DropFrame>().clock.x == plan.frame.clock.x, "A step read the constants of another frame");
        }
        for (unsigned i = 0; i < 24; ++i)
            (void)fall(i % 2, true);
        const auto fills = gpu.fills;
        for (unsigned i = 0; i < 24; ++i)
            (void)fall(i % 2, true);
        check(gpu.fills == fills, "Steady rain binds its tables again");
        // Each loan gives way to another one while it rains no more.
        for (unsigned i = 0; i < (paged ? 6u : 4u); ++i) {
            const auto falls = [&](const Recorded::Source& from) {
                keeps[i] = from.memory;
                (void)fall(1, true);
                keeps[i].reset();
            };
            check(!raysynapse::gpu::test::comesBack(gpu, falls, [] {}), "The test does not see who holds on to a loan");
            check(raysynapse::gpu::test::comesBack(gpu, falls, [&] { player.pass.unbind(1); }) &&
                      raysynapse::gpu::test::comesBack(gpu, falls, [&] { player.pass.unbind(); }), "Drops keep loan " + std::to_string(i) + " that is gone");
        }
        const auto held = gpu.alive();
        const auto bytes = player.pass.memory();
        plan.count = plan.drops = 0;
        check(fall(0, true).work.empty() && gpu.alive() == held && player.pass.memory() == bytes, "Dry air costs nothing");
        plan.count = 63;
        refused("Invalid precipitation", [&] { (void)fall(0, true); });
        check(gpu.waits == 0, "Drops waited for the graphics card");

        // The camera can change its samples at any time.
        for (const unsigned samples : {4u, 1u, 4u}) {
            Recorded::Scene scene{gpu, samples};
            player.pass.background(std::move(scene), samples, true);
            check(scene.draws.size() == 1 && scene.draws[0].program == "weather-sky-ps" && scene.draws[0].over && scene.draws[0].reversed, "The mist before the sky");
        }
        refused("no program for a scene with this many samples", [&] { player.pass.background(Recorded::Scene{gpu, 2}, 2, true); });
    }
}

void refusals() {
    Player player;
    auto& gpu = player.gpu;
    const Recorded::Source shadow{.id = clouds};
    refused("no room for the shadow", [&] { (void)player.air.clouds(airTable(64, {}), shadow); });
    // A larger volume that there is no memory for leaves the old one as it is.
    const auto old = player.air.buffer().id;
    gpu.refuse = 1;
    refused("Allocation failed", [&] { (void)player.air.begin(gpu, airTable(4096, {}), true); });
    gpu.refuse = 0;
    check(player.air.buffer().id == old && player.air.begin(gpu, airTable(4096, {}), true), "A refused volume was kept");
}
} // namespace

int main() {
    try {
        storm();
        turns();
        clears();
        ends();
        drops();
        together();
        refusals();
        std::puts("Air volume, shelter, lightning, drops and two views passed");
        return 0;
    } catch (const std::exception& issue) {
        std::printf("%s\n", issue.what());
        return 1;
    }
}
