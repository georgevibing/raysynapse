// SPDX-License-Identifier: MIT
#include "../../passes/effect-steps.hpp"
#include "../../passes/light-buffer.hpp"
#include "../../passes/smoke.hpp"
#include "../../passes/diffuse-light.hpp"
#include "../../passes/fog-volume.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {
using namespace raysynapse::gpu;
using test::Recorded;
using Image = passes::scene::Image;
namespace steps = passes::scene;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
Recorded::Source source(Image image) { return {.id = -1 - int(image)}; }
bool is(const Recorded::Source& from, Image image) { return from == source(image); }

// Each image is a source with a number of its own. A test takes away those that a frame does not have.
struct TestView {
    using Gpu = Recorded;
    Recorded device;
    std::vector<Image> absent;
    unsigned recorders = 0; // One for each effect.
    Recorded::Source constants{.id = -100};
    // An open sky has a real buffer, so that a step can take a part of it.
    Recorded::Buffer shares = device.buffer({.bytes = 96, .label = "Test"});

    [[nodiscard]] Recorded& gpu() { return device; }
    [[nodiscard]] Recorded::Recorder recorder() { return ++recorders, Recorded::Recorder(device); }
    [[nodiscard]] Recorded::Lent lent(Image image, bool written = false) const {
        if (std::ranges::contains(absent, image))
            return {};
        return {image == Image::sky ? device.source(shares) : source(image), written};
    }
    [[nodiscard]] Recorded::Scene scene() { return {device, samples()}; }
    [[nodiscard]] const Recorded::Source& frame() const { return constants; }
    [[nodiscard]] unsigned slot() const { return 2; }
    [[nodiscard]] unsigned samples() const { return 4; }
    [[nodiscard]] passes::mixed::Inputs inputs() const { return {}; }
    [[nodiscard]] passes::mixed::Binding binding() const { return {}; }
};
static_assert(passes::scene::RunsEffects<TestView>);

void lights() {
    struct Lights {
        using Extras = passes::lighting::LightBuffer<Recorded>::Extras;
        int sky = 0;
        bool clouds = false;
        std::uint64_t pages = 0;
        void record(Recorded&, Recorded::Recorder&, int packet, std::uint64_t room, const Extras& with) {
            require(packet == 7 && room == 640 && with.skyScale == .5f, "The lights of another view");
            sky = with.sky ? with.sky->id : 0, clouds = with.clouds, pages = with.pages.length();
        }
    };
    const std::array words{std::byte(1), std::byte(2), std::byte(3), std::byte(4)};
    const auto record = [&](std::vector<Image> absent, bool sky, bool clouds) {
        TestView view;
        view.absent = std::move(absent);
        Lights buffer;
        steps::lights(view, buffer, 7, 640, .5f, {.at = 64, .bytes = words});
        require(view.recorders == 1 && buffer.pages == 4, "The table of the pages is not there");
        require(buffer.sky == (sky ? view.shares.id : 0) && buffer.clouds == clouds, "The lights count on something that this frame does not have");
    };
    record({}, true, true);
    record({Image::sky, Image::clouds}, false, false);
    record({Image::clouds}, true, false);
    record({Image::clearSky}, true, false); // The programs do not know clouds.
}

void smoke() {
    struct Smoke {
        using StepLoans = passes::volume::SmokePass<Recorded>::StepLoans;
        using LightLoans = passes::volume::SmokePass<Recorded>::LightLoans;
        std::optional<StepLoans> stepped;
        std::optional<LightLoans> shone;
        void step(Recorded&, Recorded::Recorder&, unsigned view, const detail::VolumeFrame&, int& plan, const StepLoans& loans, int& pending) {
            require(view == 2, "The smoke of another view");
            stepped = loans, pending = plan;
        }
        void shine(Recorded&, Recorded::Recorder&, unsigned view, const detail::VolumeFrame&, const LightLoans& loans) {
            require(view == 2, "The light of another view");
            shone = loans;
        }
    };
    detail::VolumeFrame frame;
    int plan = 5, pending = 0;
    const auto record = [&](std::vector<Image> absent, auto check) {
        TestView view;
        view.absent = std::move(absent);
        Smoke volumes;
        steps::smoke(view, volumes, frame, frame.jobs.empty() ? nullptr : &plan, pending);
        steps::smokeLight(view, volumes, frame);
        check(view, volumes);
    };
    record({}, [](const TestView& view, const Smoke& volumes) {
        require(!view.recorders && !volumes.stepped && !volumes.shone, "Without smoke a view records something");
    });
    frame.jobs.resize(1);
    frame.jobs[0].visible = false;
    record({}, [&](const TestView& view, const Smoke& volumes) {
        require(pending == 5 && volumes.stepped && !volumes.shone && view.recorders == 1, "Smoke out of sight stands still, or takes light");
    });
    frame.jobs[0].visible = true;
    for (const bool open : {true, false})
        record(open ? std::vector<Image>{} : std::vector{Image::sky, Image::clouds}, [&](const TestView& view, const Smoke& volumes) {
            require(view.recorders == 2, "Two effects share a recorder");
            const auto& step = volumes.stepped;
            require(step && is(step->lamps.source, Image::light) && step->lamps.written, "Lamps cannot follow their flames");
            require(open ? step->around && step->around->id == view.shares.id && step->around->at == 64 && step->around->bytes == 12 : !step->around,
                    "The smoke has the light of another sky");
            const auto& light = volumes.shone;
            require(light && light->frame == view.frame() && is(light->lights.source, Image::light) && !light->lights.written, "The smoke reads other lights");
            require(is(light->normals.source, Image::sunNormals) && is(light->pageTable, Image::pageTable) && is(light->pageDepth.source, Image::pages),
                    "The smoke has other shadows");
            require(open ? light->clouds && is(*light->clouds, Image::clouds) : !light->clouds, "The smoke has the shadow of other clouds");
        });
}

void bounce() {
    struct Light {
        using Loans = passes::lighting::BouncePass<Recorded>::Loans;
        Image clouds;
        std::size_t rays;
        std::uint64_t record(Recorded&, Recorded::Recorder&, const Loans& loans, int work) const {
            require(loans.frame.id == -100 && is(loans.light.source, Image::light) && loans.light.written, "Bounce light goes to another place");
            require(is(loans.clouds, clouds) && loans.scene.size() == rays, "Bounce light has other clouds, or another scene");
            return 10ull * unsigned(work);
        }
    };
    TestView view;
    Light plain{Image::clouds, 0}, traced{Image::clearSky, 3};
    require(steps::bounce(view, plain, 3) == 30, "The solve does not say what it used");
    view.absent = {Image::clouds};
    const std::array<Recorded::Source, 3> rays{};
    steps::bounce(view, traced, 3, rays);
    require(view.recorders == 2, "One recorder for each solve");
}

void fog() {
    struct Fog {
        using Loans = passes::fog::VolumePass<Recorded>::Loans;
        std::optional<Loans> prepared;
        bool recorded = false;
        int prepare(Recorded&, unsigned view, int wanted, const Loans& loans, int& pending) {
            require(view == 2 && !recorded, "The fog of another view, or too late");
            prepared = loans, pending = wanted;
            return 9;
        }
        void record(Recorded::Recorder&, int work, const Loans& loans) {
            require(work == 9 && prepared && loans.volume.source == prepared->volume.source, "The fog records what it did not prepare");
            recorded = true;
        }
    };
    const auto record = [&](std::vector<Image> absent, bool sky, bool samples) {
        TestView view;
        view.absent = std::move(absent);
        Fog volume;
        int pending = 0;
        steps::fog(view, volume, 4, sky, pending);
        require(volume.recorded && pending == 4 && view.recorders == 1, "The fog is not there");
        const auto& loans = *volume.prepared;
        require(loans.frame == view.frame() && is(loans.lights.source, Image::light) && is(loans.normals.source, Image::sunNormals), "The fog has other light");
        require(is(loans.pageTable, Image::pageTable) && is(loans.pageDepth.source, Image::pages), "The fog has other shadows");
        require(is(loans.volume.source, Image::air) && loans.volume.written, "The fog goes to another volume");
        require(samples ? loans.samples && is(loans.samples->source, Image::fogSamples) && loans.samples->written : !loans.samples,
                "The fog has another place for its samples");
        require(sky ? loans.sky && loans.sky->source.id == view.shares.id && loans.skyAt == 80 : !loans.sky, "The fog has the light of another sky");
    };
    record({}, true, true);
    record({Image::fogSamples}, false, false); // An open sky that this view does not show gives it no light.
}

void pickedClusters() {
    struct Picks {
        unsigned turn = ~0u;
        void pick(Recorded&, Recorded::Recorder&, unsigned which) { turn = which; }
    } picks;
    TestView view;
    steps::clusters(view, picks);
    require(picks.turn == raysynapse::gpu::clusters::PICTURE && view.recorders == 1, "The clusters of another turn");
}
} // namespace

int main() try {
    lights();
    smoke();
    bounce();
    fog();
    pickedClusters();
    std::cout << "Effect step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
