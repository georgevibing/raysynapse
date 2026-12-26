// The skies that a new game starts with: each is valid by itself, and so is every step from any one to any other.
#include "../examples/starter/template/skies.hpp"

#include <cstdio>
#include <exception>
#include <set>
#include <string>

// The part of gpu::Effects that a state sets.
struct Frame {
    engine::render::OpenSky openSky;
    engine::render::Weather weather;
    engine::render::GroundWater groundWater;
    struct {
        float compensation = 0, minimum = 0;
    } exposure;
};

int main() {
    namespace render = engine::render;
    int failures = 0;
    const auto check = [&](bool good, const std::string& what) {
        if (!good)
            std::fprintf(stderr, "FAILED: %s\n", what.c_str()), ++failures;
    };
    // Tells what is wrong with a state, in one line. Rain needs `closed` of clouds above it at every step of a change.
    const auto wrong = [](const skies::State& s, float closed) -> std::string {
        try {
            render::validateOpenSky(s.sky);
            render::weather::validate(s.weather);
            render::weather::validate(s.ground);
        } catch (const std::exception& e) {
            return e.what();
        }
        if (!std::isfinite(s.stops) || std::abs(s.stops) > 4)
            return "its exposure is out of reach";
        const bool storm = s.sky.clouds.storms[0].radius > 0;
        return s.weather.precipitation > 0 && s.sky.clouds.cover < closed && !storm ? "the sun shines through its rain" : "";
    };
    std::set<std::string> names;
    for (const auto& n : skies::all) {
        const auto s = n.make();
        const std::string name = n.name;
        check(names.insert(name).second, "two skies are called " + name);
        const float closed = s.sky.clouds.heaps > .5f ? .3f : .45f; // Rain below single clouds, with the sun out.
        check(wrong(s, closed).empty(), name + ": " + wrong(s, closed));
        auto sky = s.sky;
        sky.tier = render::SkyTier::medium;
        for (const auto& note : render::weather::inspect(s.weather, sky))
            check(false, name + ": " + note);
        // Snow stays white, and nothing else strays far from what the meter says. It must reach what it has to measure.
        const bool night = s.sky.sun.y < -.1f, snow = s.ground.snowWater > 0;
        check(snow ? s.stops >= 1.5f && s.stops <= 3 : std::abs(s.stops) <= 2, name + ": odd exposure");
        check(s.darkest >= -12 && s.darkest <= -4, name + ": the meter goes too far");
        // What a frame gets: the same day, and a night within reach.
        Frame frame;
        skies::show(s, frame, render::SkyTier::medium, 12);
        try {
            render::validateOpenSky(frame.openSky);
        } catch (const std::exception& e) {
            check(false, name + " in a frame: " + e.what());
        }
        check((frame.openSky.moonlight > 1000 * s.sky.moonlight) == night, name + ": lifts the wrong part of the day");
        check(frame.openSky.tier == render::SkyTier::medium && frame.openSky.time == 12 && frame.exposure.minimum == s.darkest, name + ": not all of it shown");
    }
    check(names.size() == 15, "a sky is missing");
    for (const auto& from : skies::all)
        for (const auto& to : skies::all) {
            const auto a = from.make(), b = to.make();
            const std::string way = std::string(from.name) + " to " + to.name;
            const auto first = skies::blend(a, b, 0), last = skies::blend(a, b, 1);
            check(first.sky == a.sky && first.stops == a.stops && first.weather.precipitation == a.weather.precipitation, way + ": starts elsewhere");
            check(last.sky == b.sky && last.stops == b.stops && last.weather.precipitation == b.weather.precipitation, way + ": ends elsewhere");
            // Most of the clouds that this rain falls from are there before its first drop. A sun shower has few.
            float closed = 1;
            for (const auto* s : {&a, &b})
                if (s->weather.precipitation > 0)
                    closed = std::min(closed, .7f * s->sky.clouds.cover);
            for (int k = 1; k < 40; ++k)
                if (const auto what = wrong(skies::blend(a, b, float(k) / 40), closed); !what.empty()) {
                    check(false, way + " at " + std::to_string(k) + "/40: " + what);
                    break;
                }
        }
    if (!failures)
        std::puts("skies: ok");
    return failures != 0;
}
