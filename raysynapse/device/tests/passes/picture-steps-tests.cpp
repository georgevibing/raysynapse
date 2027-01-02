// SPDX-License-Identifier: MIT
// The way from the finished scene to the shown picture. The effects are stand-ins, which have tests of their own.
#include "../../passes/picture-steps.hpp"
#include "../../passes/falling.hpp"
#include "../../passes/host-resolve.hpp"
#include "../../transport.hpp"
#include "draw-lists.hpp"
#include "recorded-view.hpp"
#include <cstring>
#include <iostream>
#include <memory>

namespace {
using namespace raysynapse::gpu;
namespace po = passes::output;
namespace rs = passes::resolve;
using test::Recorded;
using test::RecordedView;
using test::require;
using Labels = std::vector<std::string>;
using Source = Recorded::Source;
using Lent = Recorded::Lent;
using Target = Recorded::Target;
using Stock = rs::ResolvePass<Recorded>;
using enum passes::scene::Image;

constexpr rhi::Extent whole{257, 129};
// What an adapter gives, beside the images of the view.
enum : int { shown = 40, linear, past, result, own, thin, behind, detailBefore, detailNow, exposure, window };
[[nodiscard]] bool is(const Source& from, int id) { return from.id == id; }
[[nodiscard]] bool is(const Source& from, passes::scene::Image image) { return from == RecordedView::source(image); }

struct Frame {
    test::DrawLists lists;
    const passes::scene::Shaders shaders{lists.scene, true, {}};
    Recorded gpu;
    const passes::mixed::View camera{.slot = 1, .samples = 1, .raster = whole, .output = whole};
    RecordedView view{shaders, {.draws = lists.scene.draws}, gpu, camera};
    [[nodiscard]] Labels& labels() const { return gpu.world->labels; }
    void scene() {
        view.open({.label = "Scene", .place = rhi::Place::camera});
        view.close();
        labels().clear();
    }
};

// Each effect checks what it gets and leaves its name.
struct Effects {
    // Of the frame that they record.
    bool display = true, foreground = false, clouded = false;
    int constants = own;

    struct Mapping {
        void open(Recorded::Recorder& recorder, unsigned slot) {
            require(slot == 1, "The display of another view");
            recorder.begin("Open"), recorder.end();
        }
        [[nodiscard]] Source state(Recorded&, unsigned slot) const { return {.id = exposure + int(slot) - 1}; }
        void record(Recorded&, Recorded::Recorder& recorder, unsigned slot, const Target& target) {
            require(slot == 1 && target.id == shown && !target.second, "The display effects show another picture");
            recorder.begin("Output"), recorder.end();
        }
    } mapping;
    struct Focus {
        void record(Recorded&, Recorded::Recorder& recorder, unsigned slot, unsigned turn, const detail::FocusFrame& frame, const Lent& picture,
                    const Lent& feedback, const Target& target) {
            const auto wanted = detail::focusFrame(whole.width, whole.height, 3, 8, 12);
            require(slot == 1 && turn == 1 && !std::memcmp(&frame, &wanted, sizeof(frame)), "The lens of another view");
            require(is(picture.source, linear) && is(feedback.source, result) && target.id == linear && !target.second, "The lens blurs another picture");
            recorder.begin("Focus blur"), recorder.end();
        }
    } focus;
    struct Outlines {
        void record(Recorded&, Recorded::Recorder& recorder, unsigned slot, const detail::OutlineWork& work, glm::vec2 moved, const Source& scene,
                    const Target& target, float white, const auto& bind, const auto& emit) {
            require(slot == 1 && work.matrix[0][0] == 3 && moved == glm::vec2(4, 5) && white == 2, "The outlines of another view");
            require(is(scene, result) && target.id == shown, "The outlines read or draw something else");
            recorder.begin("Outlines"), bind(), emit(), recorder.end();
        }
    } outlines;
    struct Shapes {
        void record(Recorded&, Recorded::Recorder& recorder, unsigned slot, const Source& scene, const Target& target) {
            require(slot == 1 && is(scene, result) && target.id == shown, "The debug shapes read or draw something else");
            recorder.begin("Debug shapes"), recorder.end();
        }
    } debugShapes;
    struct Hud {
        void record(Recorded&, Recorded::Recorder& recorder, const Target& target) {
            require(target.id == window, "The interface of a game lies over a picture that is not enlarged yet");
            recorder.begin("HUD"), recorder.end();
        }
    } hudPass;
    struct Resolve {
        using Inputs = Stock::Inputs;
        const Effects& of;
        void check(unsigned slot, unsigned turn, rs::Into into, const Inputs& in, rhi::Extent area) const {
            require(slot == 1 && turn == 1 && area == whole && into == (of.display ? rs::Into::linear : rs::Into::display), "A resolve of another view");
            require(is(in.scene, colour) && is(in.motion, motion) && is(in.atmosphere, behind) && is(in.prior, detailBefore) &&
                        is(in.exposure, of.display ? exposure : 0), "A resolve reads something else");
        }
        void record(Recorded&, Recorded::Recorder& recorder, unsigned slot, unsigned turn, rs::Into into, const Inputs& in, const Lent* detail,
                    const Target& target, rhi::Extent area) const {
            check(slot, turn, into, in, area);
            require(is(in.frame, own) && is(in.picture, history) && detail && is(detail->source, detailNow), "A resolve goes on from another frame");
            require(target.id == (of.display ? linear : shown) && target.second == past, "A resolve draws somewhere else");
            recorder.begin("Resolve"), recorder.end();
        }
        void foreground(Recorded&, Recorded::Recorder& recorder, unsigned slot, unsigned turn, rs::Into into, const Inputs& in, const Target& target,
                        rhi::Extent area) const {
            check(slot, turn, into, in, area);
            require(is(in.frame, thin) && is(in.picture, result), "The foreground tests another picture");
            require(target.id == (of.display ? linear : shown) && !target.second, "The foreground draws into the history");
            recorder.begin("Foreground"), recorder.end();
        }
    };
    struct Rain {
        using Loans = passes::weather::Falling<Recorded>::Loans;
        const Effects& of;
        void drops(Recorded&, Recorded::Recorder& recorder, unsigned slot, unsigned turn, int plan, const Loans& in, const Lent& scene,
                   const Target& target, rhi::Extent area) const {
            require(slot == 1 && turn == 1 && plan == 7 && area == whole, "The drops of another view");
            require(is(in.frame, -100) && is(in.lights, light) && is(in.air, air) && is(in.normals.source, sunNormals) && is(in.pageTable, pageTable) &&
                        is(in.pageDepth.source, pages), "The drops read something else");
            require(bool(in.sky) == of.clouded && (!in.sky || is(in.sky->source, sky)), "The drops need an open sky exactly when there is one");
            require(is(scene.source, result) && target.id == linear && !target.second, "The drops fall somewhere else");
            recorder.begin("Drops"), recorder.end();
        }
    };
};
struct Kept {
    struct Hosted {
        void record(Recorded&, Recorded::Recorder& recorder, unsigned turn, int frame, const rs::HostResolve<Recorded>::Inputs& in, const int* field,
                    const Target& target, rhi::Extent area) const {
            require(turn == 1 && frame == 11 && area == whole && *field == 5, "A resolve of another game");
            require(is(in.scene, colour) && is(in.motion, motion) && is(in.picture, history) && target.id == shown && target.second == past,
                    "The resolve of a game reads something else");
            recorder.begin("Host"), recorder.end();
        }
    };
    std::unique_ptr<Hosted> hosted = std::make_unique<Hosted>();
    std::unique_ptr<int> field = std::make_unique<int>(5);
};

struct Wants {
    po::Composition::Stages stages{};
    passes::mixed::Resolve resolve = passes::mixed::Resolve::stock;
    bool hosted = false, own = false, clouded = false;
    struct {
        unsigned slot = 0;
        bool outline = false, shapes = false, quads = false, last = false;
    } over{};
};
Labels recorded(const Wants& wants) {
    Frame frame;
    frame.scene();
    if (!wants.clouded)
        frame.view.absent.push_back(sky);
    const bool display = wants.stages.linear;
    Effects effects{.display = display, .clouded = wants.clouded};
    Kept kept;
    const Effects::Resolve stock{effects};
    const Effects::Rain rain{effects};
    auto& labels = frame.labels();
    const po::Composition steps({shown, whole, 1, false}, true, result, display ? linear : 0, wants.stages);
    const struct { float focusDistance = 3, defocus = 8, maxBlurPixels = 12; } lens;
    const int picture = display ? linear : shown, plan = 7;
    detail::OutlineWork work;
    work.matrix = glm::mat4(3);
    const auto& [slot, outline, shapes, quads, last] = wants.over;
    const po::Overlays overlays(slot, outline, shapes, quads, last);
    po::picture(frame.view, po::Screen{
        .steps = steps,
        .way = {.turn = 1, .size = whole, .resolve = wants.resolve, .into = display ? rs::Into::linear : rs::Into::display, .hosted = wants.hosted,
                .linear = display, .detail = true},
        .parts = effects, .kept = kept, .stock = &stock, .rain = &rain, .drops = plan, .lens = lens,
        .resolved = Target{.id = picture, .second = past}, .over = Target{.id = picture}, .mapped = Target{.id = shown},
        .linear = Lent{{.id = linear}}, .result = Lent{{.id = result}}, .frame = Source{.id = own}, .foreground = Source{.id = thin},
        .atmosphere = Source{.id = behind}, .prior = Source{.id = detailBefore}, .next = Lent{{.id = detailNow}, true},
        .turn = [&](po::Turn to) {
            constexpr std::array names{"> linear", "linear >", "> history", "history >"};
            labels.emplace_back(names[unsigned(to)]);
        },
        .upscale = [&](const Source& from) {
            require(is(from, display ? exposure : 0), "An upscaler exposes its picture like another view");
            labels.emplace_back("Upscale");
        },
        .thin = [&] {
            frame.view.open({.label = "Thin", .place = rhi::Place::foreground, .depth = {.after = false}});
            frame.view.close();
        },
        .told = [] { return 11; },
        .shown = Target{.id = shown}, .overlays = overlays, .outline = work, .motion = {4, 5}, .white = 2,
        .bind = [&] { labels.emplace_back("bind"); },
        .emit = [&] { labels.emplace_back("draw"); },
        .window = [&] { return labels.emplace_back("window"), Target{.id = window}; },
        .host = [&] { labels.emplace_back("host"); },
        .own = [&] { return wants.own ? labels.emplace_back("Own"), true : false; }});
    return labels;
}

void order() {
    require(recorded({}) == Labels{"> history", "Resolve", "history >"}, "Without display effects the resolve shows the scene");
    require(recorded({.stages = {.foreground = true}}) == Labels{"> history", "Resolve", "history >", "Thin", "Foreground"},
            "The foreground lies over the resolved picture and not in the history");
    require(recorded({.stages = {.linear = true}}) == Labels{"Open", "> linear", "> history", "Resolve", "history >", "linear >", "Output"},
            "The display effects show what the resolve has made");
    for (const bool clouded : {false, true})
        require(recorded({.stages = {.foreground = true, .rain = true, .focus = true, .linear = true}, .clouded = clouded}) ==
                    Labels{"Open", "> linear", "> history", "Resolve", "history >", "Thin", "Foreground", "Drops", "Focus blur", "linear >", "Output"},
                "The lens sees the drops, and the display effects see both");
    require(recorded({.stages = {.linear = true}, .own = true}) == Labels{"Open", "> linear", "> history", "Resolve", "history >", "linear >", "Own"},
            "A picture that is there is shown again");
}

void others() {
    using enum passes::mixed::Resolve;
    for (const auto way : {upscale, spatial}) {
        require(recorded({.resolve = way}) == Labels{"Upscale"}, "An upscaler leaves the history of the resolve alone");
        require(recorded({.stages = {.foreground = true, .linear = true}, .resolve = way}) ==
                    Labels{"Open", "> linear", "Upscale", "Thin", "Foreground", "linear >", "Output"},
                "The display effects show what an upscaler has made");
    }
    require(recorded({.hosted = true}) == Labels{"> history", "Host", "history >"}, "The resolve of a game takes the place of the stock one");
}

void overlays() {
    for (unsigned bits = 0; bits < 16; ++bits)
        for (const unsigned slot : {0u, 1u}) {
            const bool outline = bits & 1, shapes = bits & 2, quads = bits & 4, last = bits & 8;
            Labels wanted{"Open", "> linear", "> history", "Resolve", "history >", "linear >", "Output"};
            if (outline)
                wanted.insert(wanted.end(), {"Outlines", "bind", "draw"});
            if (shapes)
                wanted.emplace_back("Debug shapes");
            if (quads && !slot)
                wanted.insert(wanted.end(), {"window", "HUD"});
            if (last && !slot)
                wanted.emplace_back("host");
            require(recorded({.stages = {.linear = true}, .over = {slot, outline, shapes, quads, last}}) == wanted,
                    "What a game lays over all comes last, and only over the window");
        }
}
} // namespace

int main() try {
    order();
    others();
    overlays();
    std::cout << "Picture step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
