// CPU contracts for the weather: settings and their messages, drift that a pipeline adds up, how much rain hides in
// the air and as streaks, the map of shelter and the packed constants.
#include "weather.hpp"
#include <cstdio>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace engine::render;
namespace gpu = engine::gpu;
namespace detail = engine::gpu::detail;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "weather: FAILED %s\n", what.c_str());
        ++failures;
    }
}
void near(double value, double wanted, double error, const std::string& what) {
    expect(std::abs(value - wanted) <= error, what + ": " + std::to_string(value) + ", not " + std::to_string(wanted));
}
void refused(const gpu::WeatherLook& look, const std::string& name) {
    try {
        detail::validateLook(look);
    } catch (const std::invalid_argument& e) {
        expect(std::string(e.what()).contains(name), "the message names " + name);
        return;
    }
    expect(false, name + " was taken");
}

void settings() {
    detail::validateLook({});
    refused({.brightness = -1}, "brightness");
    refused({.brightness = std::numeric_limits<float>::quiet_NaN()}, "brightness");
    refused({.shutter = 0}, "shutter");
    refused({.detail = 1.1f}, "detail");
}
void drift() {
    detail::WeatherTrack track;
    Weather w{.wind = {3, -1}, .seconds = 100};
    track.advance(w);
    expect(w.drift == glm::dvec2(0), "the drift starts at zero");
    for (int i = 1; i <= 100; ++i) {
        w.seconds = 100 + i * .1;
        track.advance(w);
        track.advance(w); // A second view of the same time.
    }
    near(w.drift.x, 30, 1e-6, "drift after ten seconds");
    near(w.drift.y, -10, 1e-6, "drift after ten seconds");
    Weather own = w;
    own.carried = true, own.drift = {5, 5};
    track.advance(own);
    expect(own.drift == glm::dvec2(5), "a drift of the game stays");
}
void air() {
    const Weather w{.visibility = 1000, .fog = .02f, .fogTop = 10, .fogFalloff = 2, .dust = .001f, .precipitation = 10};
    const auto n = weather::derive(w);
    const auto f = detail::weatherAir(w, n, true, false);
    near(detail::weatherLoss(f, {0, 0, 0}, 100), .003 + .02 / (1 + std::exp(-5.)) + .001 + n.rain, 1e-6, "extinctions add up");
    near(detail::weatherLoss(f, {0, 0, 0}, 10), .003 + .02 / (1 + std::exp(-5.)) + .001, 1e-6, "streaks take the near rain");
    near(detail::weatherLoss(f, {0, 60, 0}, 100), .003 * std::exp(-.05) + .001 + n.rain, 1e-6, "above the fog");
    // The number of metres means what it says: 5 % contrast is left.
    const Weather clear{.visibility = 1000};
    near(std::exp(-1000 * detail::weatherLoss(detail::weatherAir(clear, weather::derive(clear), true, false), {0, 0, 0}, 500)), .05, .001, "visibility");
    // Under a sky the haze is part of its air up to its limit.
    OpenSky sky;
    detail::weatherSky(sky, clear);
    const auto rest = detail::weatherAir(clear, weather::derive(clear), true, true);
    near(sky.air.haze * detail::skyHazeLoss + rest.layer.w, .003, 1e-6, "haze is shared with the sky");
    OpenSky far;
    detail::weatherSky(far, {.visibility = 30000});
    near(far.air.haze, 22.5, .1, "haze of a visibility of 30 km");
    expect(!detail::weatherInAir(detail::weatherAir({.wind = {9, 0}}, weather::derive({.wind = {9, 0}}), true, true)), "wind alone is in no air");
}
void drops() {
    const Perspective camera{.eye = {10, 2, -4}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 16.f / 9, .nearClip = .1f, .farClip = 500};
    const Weather rain{.precipitation = 10, .seconds = 1e8 + 12.5};
    const auto plan = detail::dropPlan(rain, weather::derive(rain), {}, camera, nullptr, 0, {1920, 1080});
    expect(plan.count > 0 && plan.count <= detail::dropCapacity && plan.count % 64 == 0, "rain fits its buffer");
    near(plan.frame.clock.x, std::fmod(1e8 + 12.5, 60), 1e-3, "time wraps in double precision");
    near(plan.frame.forward.z, -1, 1e-5, "the view looks ahead");
    near(plan.frame.pastEye.w, 0, 0, "after a cut no camera motion");
    const Weather storm{.precipitation = 150};
    expect(detail::dropPlan(storm, weather::derive(storm), {}, camera, nullptr, 0, {1920, 1080}).count <= detail::dropCapacity, "a storm fits its buffer");
    const auto less = detail::dropPlan(rain, weather::derive(rain), {.detail = .25f}, camera, nullptr, 0, {1920, 1080});
    expect(less.count < .3f * plan.count, "less detail draws fewer drops");
    expect(detail::dropPlan({}, weather::derive({}), {}, camera, nullptr, 0, {1920, 1080}).count == 0, "dry weather draws nothing");
    // Fades of neighbours meet, and boxes divide the tile of the wind.
    for (unsigned i = 0; i < detail::dropLevels; ++i) {
        const auto& level = detail::dropBoxes[i];
        near(std::remainder(weather::windTile, level.box), 0, 1e-9, "a box divides the tile");
        expect(level.fades.w <= .64f * level.box, "a box holds all that it shows");
        if (i)
            expect(level.fades.x == detail::dropBoxes[i - 1].fades.z && level.fades.y == detail::dropBoxes[i - 1].fades.w, "levels meet");
    }
}
void shelter() {
    const Weather w{.precipitation = 10, .wind = {4, 0}};
    const auto n = weather::derive(w);
    const auto lean = detail::fallLean(w, n);
    expect(lean.x > .3f && lean.x <= .5f && lean.y == 0, "rain leans with the wind");
    expect(glm::length(detail::fallLean({.temperature = -5, .precipitation = 1, .wind = {20, 0}}, weather::derive({.temperature = -5, .precipitation = 1, .wind = {20, 0}}))) <= .301f, "snow leans less");
    const auto view = detail::shelterView(nullptr, {101, 5, -33}, lean);
    const auto m = detail::shelterMatrix(view);
    // A drop that falls stays at its place in the map.
    const glm::vec3 a{95, 12, -30}, b = a + 7.f * glm::vec3(view.lean.x, -1, view.lean.y);
    const auto at = m * glm::vec4(a, 1), below = m * glm::vec4(b, 1);
    near(at.x, below.x, 1e-5, "the map looks along the fall");
    near(at.y, below.y, 1e-5, "the map looks along the fall");
    expect(at.z > below.z && at.z < 1 && below.z > 0, "what is above is nearer");
    near(view.level - detail::shelterBelow + at.z * (detail::shelterAbove + detail::shelterBelow), a.y, 1e-3, "height from depth");
    // The same texel as shelterPlace in the shader: x to the right, z downward.
    near(at.x * .5 + .5, (a.x + view.lean.x * (a.y - view.level) - view.middle.x) / detail::shelterWidth + .5, 1e-5, "texel across");
    near(.5 - at.y * .5, (a.z + view.lean.y * (a.y - view.level) - view.middle.y) / detail::shelterWidth + .5, 1e-5, "texel down");
    expect(detail::shelterView(&view, {104, 6, -31}, lean) == view, "small steps keep the map");
    expect(!(detail::shelterView(&view, {120, 6, -31}, lean) == view), "a long way moves it");
    expect(!(detail::shelterView(&view, {101, 5, -33}, -lean) == view), "a new wind moves it");
}
} // namespace

int main() {
    settings();
    drift();
    air();
    drops();
    shelter();
    if (!failures)
        std::puts("weather: ok");
    return failures != 0;
}
