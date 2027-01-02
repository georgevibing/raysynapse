// SPDX-License-Identifier: MIT
// The steps that update the world for a frame, on the recording device. The air and precipitation are the real effects.
#include "../../passes/world-steps.hpp"
#include "../../../materials/sky.hpp"
#include "draw-lists.hpp"
#include "recorded-view.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu;
using test::Recorded;
using test::RecordedView;
using test::lends;
using test::require;
namespace steps = passes::scene;
namespace weather = passes::weather;
namespace vis = passes::visibility;
using Labels = std::vector<std::string>;
using Loans = std::vector<std::pair<steps::Image, bool>>;
using Rounds = clusters::Current::Rounds;
using enum steps::Image;

struct Frame {
    test::DrawLists lists;
    const steps::Shaders shaders{lists.scene, true, {}};
    Recorded gpu;
    const passes::mixed::View camera{.slot = 1, .samples = 1};
    RecordedView view{shaders, {.draws = lists.scene.draws}, gpu, camera};

    [[nodiscard]] const Labels& labels() const { return gpu.world->labels; }
};

// An effect that says what it got. The real ones have tests of their own.
struct Named {
    const char* name;
    std::vector<int> got{};
    void record(Recorded&, Recorded::Recorder& recorder, const Recorded::Lent& vertices) {
        recorder.begin(name), recorder.end();
        got.push_back(vertices.source.id);
    }
};
struct Sky {
    std::vector<detail::AirTable> tables{};
    void record(Recorded&, Recorded::Recorder& recorder) { recorder.begin("Open sky"), recorder.end(); }
    void farAir(Recorded&, Recorded::Recorder& recorder, const Recorded::Lent& volume, const detail::AirTable& table) {
        require(volume.written && volume.source.id == RecordedView::source(air).id, "The far air goes into another buffer");
        recorder.begin("Far air"), recorder.end();
        tables.push_back(table);
    }
};

void poses() {
    Frame frame;
    Named skins{"Skinning"}, bends{"Bend"};
    const Recorded::Lent tail{{.id = -51}, true}, all{{.id = -52}, true};
    unsigned tails = 0, scenes = 0; // How often each of them was asked for.
    const auto pose = [&](bool posed, bool bent) {
        tails = scenes = 0;
        return steps::pose(frame.view, skins, posed, [&] { return ++tails, tail; }, bends, bent, [&] { return ++scenes, all; });
    };
    // For a scene without skins the question alone is an error.
    require(!pose(false, false) && frame.labels().empty() && !tails && !scenes, "A pose that stays costs something, or asks for vertices");
    require(pose(true, false) && skins.got == std::vector{-51} && bends.got.empty() && tails == 1 && !scenes,
            "Skins write the vertices from the first skinned one on");
    require(pose(false, true) && skins.got.size() == 1 && bends.got == std::vector{-52} && !tails && scenes == 1,
            "A bend writes the vertices of the scene, and asks for no tail");
    require(frame.labels() == Labels{"Skinning", "Bend"}, "A pose runs once");
}

// A place that is open ends before the sky, which has passes of its own.
void skies() {
    Frame frame;
    Sky sky;
    frame.view.open({.label = "Depth", .place = rhi::Place::depth});
    steps::sky(frame.view, sky);
    frame.view.done();
    steps::farAir(frame.view, sky, detail::airTable(0, {detail::airFarBytes}));
    require(frame.labels() == Labels{"Depth", "Open sky", "Far air"}, "The sky and its far air each run once");
    require(sky.tables.size() == 1 && sky.tables[0].bits, "The far air has no place in the volume");
    require(frame.view.loans == Loans{{air, true}}, "The far air asks for the volume alone");
}

// What falls, with a look at the light from all around that it gets.
struct Rain {
    weather::Falling<Recorded> pass;
    std::vector<std::optional<Recorded::Source>> skies{};
    unsigned drawn = 0; // Maps of what keeps rain away.

    auto roof(auto&&... all) {
        const auto made = pass.roof(all...);
        drawn += made.drawn;
        return made;
    }
    void share(Recorded& gpu, weather::AirVolume<Recorded>& volume, unsigned slot, const detail::AirTable& table, const detail::WeatherWork& now,
               const Recorded::Source* sky, const weather::Falling<Recorded>::Mapped& roof) {
        skies.push_back(sky ? std::optional(*sky) : std::nullopt);
        pass.share(gpu, volume, slot, table, now, sky, roof);
    }
};
struct Weather : Frame {
    weather::AirVolume<Recorded> volume;
    Rain rain;
    detail::ShelterPlan::View shelter{.draws = {0, 1, 6, 9}, .generation = 1};
    passes::view::Air now;
    vis::Rounds rounds{lists.now, nullptr, lists.plan, lists.scene.draws.size(), {}};
    test::RecordedScene above{shaders, {.draws = lists.scene.draws}};
    bool cloudy = true;

    Weather() {
        volume.create(gpu);
        const test::Recorded::SceneLayout scene{.samples = 1};
        rain.pass.create(gpu, {&scene, 1}, 3, true);
    }
    // One frame, as an adapter records it.
    void record() {
        using namespace detail;
        view.loans.clear(), gpu.world->labels.clear(), rain.skies.clear();
        auto& work = now.camera.work;
        now.table = airTable(0, {0, cloudy ? cloudShadowBytes : 0, work.shelter ? shelterBytes : 0, work.ground ? groundBytes : 0,
                                 work.misty ? sizeof(WeatherMediumFrame) : 0});
        volume.begin(gpu, now.table, false);
        steps::air(view, shaders, volume, &rain, now, rounds, {}, {1, 2, 3}, {4, 5},
                   [&](const Recorded::Marks& marks, const Recorded::Source& page, auto&& draw) {
                       require(!marks.numbers && page.id > 0, "The map has no depth of its own, or no constants");
                       require(!lists.now.any(), "Clusters of another pass stand for what is above");
                       auto& to = above.open({.label = "Above", .place = rhi::Place::layer, .depth = {.after = true}});
                       draw(above, to);
                       above.close();
                   });
        require(gpu.world->items.at(volume.buffer().id).used == gpu.world->frame, "What is in the air stays in its list");
        gpu.next();
    }
};

void airs() {
    Weather dry;
    dry.record();
    require(dry.labels() == Labels{} && lends(dry.view, Loans{{clouds, false}}), "Under clouds alone their shade is all that the air gets");
    require(dry.rain.skies.empty() && dry.above.passes.empty(), "Dry weather draws what keeps rain away");
    dry.cloudy = false, dry.view.absent = {clouds, sky};
    dry.record();
    require(dry.labels() == Labels{}, "Air without anything in it still draws");

    Weather wet;
    wet.now.camera.work.shelter = &wet.shelter, wet.now.camera.work.ground = wet.now.camera.work.misty = true;
    wet.lists.collect(Rounds::first);
    wet.record();
    require(wet.labels() == Labels{"Shelter", "Heights of shelter"}, "The map draws once and becomes heights");
    require(lends(wet.view, Loans{{clouds, false}, {sky, false}}), "The mist takes its light from the sky");
    const auto light = wet.rain.skies.at(0);
    require(light && light->id == RecordedView::source(sky).id && light->at == passes::sky::shares::everywhere && light->bytes == 12,
            "The mist takes another light of the sky");
    require(wet.above.passes.size() == 1 && std::ranges::all_of(wet.above.asked, [](const auto& each) { return each.first == rhi::Look::page; }),
            "What keeps rain away draws as a shadow page");
    unsigned objects = 0;
    for (const auto& call : wet.above.passes[0].calls)
        objects += call.kind == test::RecordedDraws::Kind::scene ? call.copies : 0;
    require(objects == wet.shelter.draws.size(), "Something above is missing in the map");
    // The map stays until its plan has another, and a view without an open sky knows its own light.
    wet.view.absent = {sky};
    wet.record();
    require(wet.labels() == Labels{} && wet.rain.drawn == 1 && !wet.rain.skies.at(0), "An old map draws again, or a sky that is not there lights the mist");
    ++wet.shelter.generation;
    wet.record();
    require(wet.rain.drawn == 2, "A new plan keeps the old map");
}
} // namespace

int main() try {
    poses();
    skies();
    airs();
    std::cout << "World step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
