// CPU contracts for the weather: settings and their messages, accumulated drift, the split of rain between medium
// and streaks, the shelter map and the packed constants.
#include "shelter.hpp"
#include <cstdio>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace detail = raysynapse::gpu::detail;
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
    refused({.veil = -1}, "veil");
    refused({.veil = std::numeric_limits<float>::infinity()}, "finite");
    refused({.shutter = .2f}, "0.0005 to 0.1 seconds");
    detail::validateLook({.brightness = 100, .veil = 100}); // Both only scale the light and the visibility.
}
void drift() {
    detail::WeatherTrack track;
    Weather w{.wind = {3, -1}, .seconds = 100};
    track.advance(w);
    expect(w.drift == glm::dvec2(300, -100), "the drift starts as if this wind had always blown");
    for (int i = 1; i <= 100; ++i) {
        w.seconds = 100 + i * .1;
        track.advance(w);
        track.advance(w); // A second view of the same time.
    }
    near(w.drift.x, 330, 1e-6, "drift after ten seconds");
    near(w.drift.y, -110, 1e-6, "drift after ten seconds");
    // A jump in time, in a new pipeline or in a running one, gives the same air as continuous
    // playback.
    detail::WeatherTrack fresh, jumps;
    Weather sought{.wind = {3, -1}, .seconds = 110}, early{.wind = {3, -1}, .seconds = 7};
    fresh.advance(sought);
    near(glm::length(sought.drift - w.drift), 0, 1e-6, "a sought moment of a steady wind equals a played one");
    near(glm::length(sought.driftAloft - w.driftAloft), 0, 1e-6, "and so do its clouds");
    jumps.advance(early);
    sought.drift = {};
    jumps.advance(sought);
    near(glm::length(sought.drift - w.drift), 0, 1e-6, "also after a jump in time");
    Weather own = w;
    own.carried = true, own.drift = {5, 5};
    track.advance(own);
    expect(own.drift == glm::dvec2(5), "a drift of the game stays");
}
void air() {
    const Weather w{.visibility = 1000, .fog = .02f, .fogTop = 10, .fogFalloff = 2, .dust = .001f, .precipitation = 10};
    const auto n = weather::derive(w);
    const auto f = detail::weatherAir(w, n, true, nullptr);
    near(detail::weatherLoss(f, {0, 0, 0}, 100), .003 + .02 / (1 + std::exp(-5.)) + .001 + n.rain, 1e-6, "extinctions add up");
    near(detail::weatherLoss(f, {0, 0, 0}, 4), .003 + .02 / (1 + std::exp(-5.)) + .001, 1e-6, "streaks take the near rain");
    near(detail::weatherLoss(f, {0, 60, 0}, 100), .004 * std::exp(-.05 / std::sqrt(.0005 / .004)) + n.rain, 1e-6, "above the fog");
    // The visibility in metres is physical: 5 % contrast is left at that distance.
    const Weather clear{.visibility = 1000};
    near(std::exp(-1000 * detail::weatherLoss(detail::weatherAir(clear, weather::derive(clear), true, nullptr), {0, 0, 0}, 500)), .05, .001, "visibility");
    // Under a sky the haze is part of its air up to its limit.
    OpenSky sky;
    detail::weatherHaze(sky, clear);
    const auto rest = detail::weatherAir(clear, weather::derive(clear), true, &sky.air);
    near(3 / sky.air.visibility + rest.layer.w, .003, 1e-6, "haze is shared with the sky");
    OpenSky far;
    detail::weatherHaze(far, {.visibility = 30000});
    near(far.air.visibility, 30000, .1, "a clear day is up to the sky");
    // The closed form equals the numerical integral along the ray, through every layer and in every
    // direction.
    auto mixed = detail::weatherAir({.visibility = 900, .fog = .05f, .fogTop = 4, .fogFalloff = 1.5f, .dust = .002f, .precipitation = 12, .snowFraction = .5f},
                                    weather::derive({.visibility = 900, .fog = .05f, .fogTop = 4, .fogFalloff = 1.5f, .dust = .002f, .precipitation = 12, .snowFraction = .5f}), true, nullptr);
    mixed.more.z = 90;
    for (const double y : {-20., 1.7, 3.9, 60., 400.})
        for (const double slope : {-.9, -.03, -1e-7, 0., 1e-5, .002, .4, 1.})
            for (const auto [from, to] : {std::pair{0., 12.}, {3., 17.}, {0., 300.}, {64., 900.}}) {
                double sum = 0;
                constexpr int steps = 20000;
                for (int i = 0; i < steps; ++i) {
                    const double t = from + (to - from) * (i + .5) / steps;
                    sum += detail::weatherLoss(mixed, {0, y + slope * t, 0}, t) * (to - from) / steps;
                }
                const auto closed = detail::weatherDepths(mixed, y, slope, from, to);
                near(closed.x + closed.y + closed.z + closed.w, sum, 1e-4 + 2e-3 * sum, "depth from height " + std::to_string(y) + " along " + std::to_string(slope));
            }
    // Thick fog transmits little sunlight and scatters the rest. Thin air changes nothing.
    const auto thick = detail::weatherLight(detail::weatherAir({.fog = .1f, .fogTop = 60}, weather::derive({.fog = .1f, .fogTop = 60}), false, nullptr), 2, {0, 1, 0}, glm::vec3(4));
    expect(thick.beam < .4f && thick.spread.x > .2f && thick.spread.x < 4 / 3.14f, "fog spreads the sun");
    expect(detail::weatherLight({}, 2, {0, 1, 0}, glm::vec3(4)).beam == 1, "clear air leaves it");
    // Under an overcast sky no direct sunlight remains for rain to scatter. Otherwise the air would glow in
    // front of dark clouds.
    OpenSky lid;
    expect(detail::sunPastClouds(lid, {0, 0}) == 1, "the sun reaches the land under a clear sky");
    lid.clouds.cover = 1;
    expect(detail::sunPastClouds(lid, {0, 0}) == 0, "but not under a closed one");
    lid.clouds.cover = .2f, lid.clouds.storms[0] = {.x = 9000, .z = 0, .radius = 5000};
    near(detail::sunPastClouds(lid, {0, 0}), .8, 1e-6, "a storm far away leaves the sun");
    expect(detail::sunPastClouds(lid, {8000, 1000}) == 0, "and one overhead takes it");
    // Cloud rays include their rain from the eye on. The air keeps the rest.
    OpenSky wet;
    wet.clouds.cover = 1, wet.clouds.rain = 10;
    auto once = detail::weatherAir(w, n, true, nullptr);
    detail::rainOfClouds(once, wet, {0, 0}, 0);
    expect(once == f, "without such rays all of it is in the air");
    detail::rainOfClouds(once, wet, {0, 0}, 1);
    expect(once.fall.x == 0 && once.layer == f.layer && once.dust == f.dust, "rain is not there twice, and fog and dust stay");
    auto part = f;
    wet.clouds.rain = 4;
    detail::rainOfClouds(part, wet, {0, 0}, 1);
    near(part.fall.x, n.rain - weather::rainLoss(4), 1e-7, "clouds that rain less leave the rest");
    wet.clouds = {}, wet.clouds.storms[0] = {.x = 9000, .z = 0, .radius = 5000, .rain = 40};
    part = f;
    detail::rainOfClouds(part, wet, {0, 0}, 1);
    expect(part == f, "a storm far away has its own rain");
    detail::rainOfClouds(part, wet, {8000, 0}, 1);
    expect(part.fall.x == 0, "and one overhead that of the place");
    OpenSky low{.tier = SkyTier::low}, medium{.tier = SkyTier::medium};
    low.clouds.cover = medium.clouds.cover = 1, low.clouds.rain = medium.clouds.rain = 12;
    near(detail::rainInAir(low, w), 10. / 12, 1e-6, "the picture of a low tier has what the air does not");
    expect(detail::rainInAir(medium, w) == 0, "that of the others has all of it");
    const Weather flakes{.temperature = -5, .precipitation = 3};
    auto white = detail::weatherAir(flakes, weather::derive(flakes), true, nullptr);
    wet = {}, wet.clouds.cover = 1, wet.clouds.rain = 3, wet.clouds.snow = 1;
    detail::WeatherWork both{.medium = {.air = white}, .misty = true};
    expect(white.fall.y > 0 && !both.beside(wet, {1, 0}).misty && both.beside(wet, {0, 0}).misty && both.misty, "nor is snow, and then nothing is left in the air");
    // A small view draws them as part of the sky image, on the far plane. Terrain in front of it still needs the rain
    // in the air.
    wet = {}, wet.clouds.cover = .5f, wet.clouds.rain = 4;
    detail::WeatherWork small{.medium = {.air = f}, .misty = true};
    const auto once4 = small.beside(wet, {0, 1}), whole = small.beside(wet, {0, 0});
    expect(once4.medium.air == f && whole.medium.forward.w == 0, "its air keeps the rain before land");
    near(f.fall.x * (1 - once4.medium.forward.w), n.rain - weather::rainLoss(4), 1e-7, "and only the rest of it before the sky");
    expect(small.beside(wet, {1, 0}).medium.forward.w == 0, "rays through clouds leave nothing to take away");
    expect(!detail::weatherInAir(detail::weatherAir({.wind = {9, 0}}, weather::derive({.wind = {9, 0}}), true, &far.air)), "wind alone is in no air");
}
void drops() {
    const Perspective camera{.eye = {10, 2, -4}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 16.f / 9, .nearClip = .1f, .farClip = 500};
    const Weather rain{.precipitation = 10, .seconds = 1e8 + 12.5};
    const auto plan = detail::dropPlan(rain, weather::derive(rain), {}, camera, nullptr, 0, {1920, 1080});
    expect(plan.count > 0 && plan.count <= detail::dropCapacity && plan.count % 64 == 0, "rain fits its buffer");
    near(plan.frame.clock.x, std::fmod(1e8 + 12.5, 60), 1e-3, "time wraps in double precision");
    near(plan.frame.forward.z, -1, 1e-5, "the view looks ahead");
    near(plan.frame.pastEye.w, 0, 0, "after a cut no camera motion");
    const Weather storm{.precipitation = 300}; // The maximum.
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
// Near drops, shells and the medium together account for all of the rain, without overlap.
void veil() {
    // The simulated drops end where the first shell begins.
    near(.5 * (detail::dropBoxes.back().fades.z + detail::dropBoxes.back().fades.w), detail::veilEdges.front(), .01, "drops and shells meet");
    const double sum = detail::veilEdges.back();
    const Weather w{.precipitation = 10};
    const auto n = weather::derive(w);
    const auto f = detail::weatherAir(w, n, true, nullptr);
    for (const double far : {60., 200., 1000.})
        near(detail::weatherDepths(f, 2, 0, 0, far).y / n.rain + sum, far, .1, "rain as far as " + std::to_string(far));
    // The same time gives the same image with and without playback before it, and camera motion tilts
    // the streaks.
    const Perspective camera{.eye = {0, 2, 0}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 1.5f, .nearClip = .1f, .farClip = 500};
    Weather at{.precipitation = 10, .wind = {3, 1}, .seconds = 100};
    auto plan = detail::dropPlan(at, n, {}, camera, nullptr, 0, {1920, 1080});
    for (int i = 0; i < 60; ++i) {
        at.seconds += 1. / 60;
        plan = detail::dropPlan(at, n, {}, camera, &camera, 1. / 60, {1920, 1080}, &plan.veil);
    }
    const auto sought = detail::dropPlan(at, n, {}, camera, nullptr, 0, {1920, 1080});
    near(plan.veil.rows, sought.veil.rows, 1e-2, "rows after a second");
    near(glm::length(plan.veil.side - sought.veil.side), 0, 1e-4, "side after a second");
    auto ahead = camera;
    ahead.eye.z -= 8.f / 60;
    const auto runs = detail::dropPlan(at, n, {}, ahead, &camera, 1. / 60, {1920, 1080}, &plan.veil);
    expect(runs.frame.axis.z > plan.frame.axis.z + .3f, "running makes the rain come toward the camera");
    const auto held = detail::dropPlan(at, n, {}, ahead, &ahead, 0, {1920, 1080}, &runs.veil);
    expect(held.frame.axis == runs.frame.axis, "a pause holds the picture");
}
void shelter() {
    const Weather w{.precipitation = 10, .wind = {4, 0}};
    const auto n = weather::derive(w);
    const auto lean = detail::fallLean(w, n);
    expect(lean.x > .3f && lean.x <= .5f && lean.y == 0, "rain leans with the wind");
    expect(glm::length(detail::fallLean({.temperature = -5, .precipitation = 1, .wind = {20, 0}}, weather::derive({.temperature = -5, .precipitation = 1, .wind = {20, 0}}))) <= .301f, "snow leans less");
    const auto view = detail::shelterView(nullptr, {101, 5, -33}, lean);
    // The shade of a flash: its direction, and the slopes of the lines from the ground here to both
    // ends.
    static_assert(detail::shadeAt == 8 * 225800, "FLASH_SHADE in weather-shelter.slang and weather-rain.slang");
    const auto shade = detail::shadeHead(view, {10, 2, 5}, {10, 1200, -495}, {10, 0, -495});
    const auto number = [&](std::size_t i) { return std::bit_cast<float>(shade[i]); };
    expect(std::abs(number(0)) < 1e-6f && number(1) == -1 && std::abs(number(8) - 1198 / 500.f) < 1e-3f && number(10) == 0 && number(9) == .25f * number(8), "shade of a bolt");
    expect(shade == detail::shadeHead(view, {10.4f, 2.3f, 4.6f}, {10, 1200, -495}, {10, 0, -495}) &&
               shade != detail::shadeHead(view, {12, 2, 5}, {10, 1200, -495}, {10, 0, -495}),
           "a camera that moves less than a metre keeps the shade of a flash");
    const auto close = detail::shadeHead(view, {10, 2, 5}, {10, 1200, 5}, {10, 0, 5});
    expect(std::bit_cast<float>(close[0]) == 1 && std::bit_cast<float>(close[8]) == 8, "and of one straight above");
    const auto m = detail::shelterMatrix(view);
    // A falling drop keeps its texel in the map.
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
// The map is redrawn when something near the camera changes, and only then.
void plan() {
    Scene scene;
    scene.draws.resize(3);
    for (auto& draw : scene.draws)
        draw.indexCount = 3, draw.minimum = glm::vec3(-1), draw.maximum = glm::vec3(1);
    std::vector<Instance> instances(3);
    std::vector<shadows::State> states(3);
    const auto put = [&](unsigned id, glm::vec3 at) { instances[id].world = glm::translate(glm::mat4(1), at); };
    put(0, {2, 3, 0}), put(1, {-4, 1, 6}), put(2, {5000, 0, 0});
    for (auto& state : states)
        state.visible = state.castsShadow = true, state.indexCount = 3;
    states[1].moves = true;
    detail::ShelterPlan made;
    const auto step = [&](unsigned times = 1) {
        const detail::ShelterPlan::View* view = nullptr;
        for (unsigned i = 0; i < times; ++i)
            view = &made.update(0, scene, instances, states, {}, {}, {});
        return *view;
    };
    constexpr unsigned longEnough = detail::ShelterPlan::every * (detail::ShelterPlan::settle + 2);
    const auto first = step();
    expect(first.draws == std::vector<unsigned>{0}, "the map holds what stands near, and neither what moves nor what is far away");
    expect(step(longEnough).generation == first.generation, "a scene that stands still draws its map once");
    put(2, {5000, 9, 0});
    expect(step(longEnough).generation == first.generation, "a change far away draws nothing");
    put(0, {2, 4, 0});
    const auto left = step(detail::ShelterPlan::every);
    expect(left.draws.empty() && left.generation == first.generation + 1, "what sets off leaves the map");
    for (unsigned i = 0; i < 20; ++i)
        put(0, {2, 4 + .1f * i, 0}), step(detail::ShelterPlan::every);
    expect(step().generation == left.generation, "what keeps moving never draws the map");
    const auto back = step(longEnough);
    expect(back.draws == first.draws && back.generation == left.generation + 1, "what stands still for a while comes back");
    states[0].castsShadow = false;
    expect(step(longEnough).draws.empty(), "what casts no shadow keeps nothing dry");
}
} // namespace

int main() {
    plan();
    settings();
    drift();
    air();
    drops();
    veil();
    shelter();
    if (!failures)
        std::puts("weather: ok");
    return failures != 0;
}
