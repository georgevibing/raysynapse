// CPU contracts for lightning: the same flashes for the same time, never two within a second, one rise and one fall, a bolt
// that reaches the ground, light and thunder by distance.
#include "lightning.hpp"
#include <cstdio>
#include <functional>
#include <limits>
#include <string>

namespace {
using namespace engine::render;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "lightning: FAILED %s\n", what.c_str());
        ++failures;
    }
}
Storm storm(float rate = 10) {
    Storm s;
    s.flashRate = rate;
    s.seed = 7;
    return s;
}

void settings() {
    validateStorm({});
    expect(flashes({}, 0, 1e4).empty(), "the default never flashes");
    const auto rejects = [](const std::string& field, const std::function<void(Storm&)>& set) {
        Storm s = storm();
        set(s);
        try {
            (void)flashes(s, 0, 1);
        } catch (const std::invalid_argument& e) {
            expect(std::string(e.what()).starts_with(field), "the message names " + field);
            return;
        }
        expect(false, field + " is refused");
    };
    rejects("Storm::flashRate", [](auto& s) { s.flashRate = 61; });
    rejects("Storm::centre", [](auto& s) { s.centre.x = std::numeric_limits<double>::infinity(); });
    rejects("Storm::radius", [](auto& s) { s.radius = -1; });
    rejects("Storm::base", [](auto& s) { s.base = std::numeric_limits<float>::quiet_NaN(); });
    rejects("Storm::top", [](auto& s) { s.top = s.base; });
    rejects("Storm::ground", [](auto& s) { s.ground = 5000; });
    rejects("Storm::bolts", [](auto& s) { s.bolts = 2; });
    rejects("Storm::brightness", [](auto& s) { s.brightness = -1; });
    rejects("Storm::count", [](auto& s) { s.count = 0; });
    rejects("Storm::index", [](auto& s) { s.index = 2, s.count = 2; });
}

void times() {
    for (float rate : {2.f, 10.f, 30.f, 60.f}) {
        const auto s = storm(rate);
        const auto all = flashes(s, 0, 1000);
        double gap = 1e9;
        for (std::size_t i = 1; i < all.size(); ++i)
            gap = std::min(gap, all[i].start - all[i - 1].start);
        expect(gap >= detail::flashLong, "a second between flashes at " + std::to_string(rate));
        const double wanted = std::min(rate, 30.f) * 1000 / 60;
        expect(std::abs(double(all.size()) - wanted) < 4 * std::sqrt(wanted) + 1, "about as many as asked at " + std::to_string(rate));
        // Asking frame by frame, or from the middle, gives the same flashes.
        std::size_t n = 0;
        for (int f = 0; f < 60000; ++f)
            for (const auto& one : flashes(s, f / 60., (f + 1) / 60.)) {
                expect(n < all.size() && one.start == all[n].start && one.place == all[n].place && one.seed == all[n].seed, "frame by frame");
                ++n;
            }
        expect(n == all.size(), "none lost and none twice");
    }
    expect(flashes(storm(), 1e9, 1e9 + 600).size() > 50 && flashes(storm(), -1e6, -1e6 + 600).size() > 50, "far from the start as well");
    auto other = storm();
    other.seed = 8;
    expect(flashes(storm(), 0, 100)[0].start != flashes(other, 0, 100)[0].start, "another seed, another storm");
    // The storm moves and its flashes with it.
    auto moved = storm();
    moved.centre = {5000, -3000};
    const auto a = flashes(storm(), 0, 100), b = flashes(moved, 0, 100);
    expect(a.size() == b.size() && glm::distance(b[0].place - a[0].place, glm::dvec2(5000, -3000)) < 1e-6, "it moves as a whole");
    for (const auto& f : flashes(storm(), 0, 1000))
        expect(glm::length(f.place) <= 8000 && f.height > 1200 && f.height < 9000, "inside of the cloud");
}

void turns() {
    std::vector<double> starts;
    for (std::uint32_t i = 0; i < 4; ++i) {
        auto s = storm(30);
        s.seed = 40 + i, s.index = i, s.count = 4;
        const auto mine = flashes(s, -400, 600); // 500 cells of 2 seconds from a multiple of four on, some before the start.
        expect(mine.size() == 125, "a quarter of 30 a minute for each of four: " + std::to_string(mine.size()));
        for (const auto& f : mine)
            starts.push_back(f.start);
    }
    std::sort(starts.begin(), starts.end());
    double gap = 1e9;
    for (std::size_t i = 1; i < starts.size(); ++i)
        gap = std::min(gap, starts[i] - starts[i - 1]);
    expect(gap >= detail::flashLong, "four storms never flash within the same second: " + std::to_string(gap));
}

void ofSky() {
    OpenSky sky;
    sky.air.seaLevel = -20;
    sky.clouds.storms[1] = {.x = 100, .z = 200, .radius = 3000, .flashes = 12};
    sky.clouds.storms[2] = {.x = 5, .z = 6, .radius = 4000}; // Rain without lightning.
    sky.clouds.storms[3] = {.x = -100, .z = 9000, .radius = 2000, .flashes = 4};
    const auto a = skyStorm(sky, 1), b = skyStorm(sky, 3);
    validateStorm(a), validateStorm(b);
    expect(a.flashRate == 12 && a.centre == glm::dvec2(100, 200) && a.radius == 3000, "where the storm of the sky stands");
    expect(a.ground == -20 && a.base == -20 + sky.clouds.height && a.top == -20 + sky.clouds.ceiling, "between the sea and its top");
    expect(a.index == 0 && b.index == 1 && a.count == 2 && b.count == 2 && a.seed != b.seed, "two that flash take turns");
    for (const std::size_t other : {0u, 2u, 4u})
        expect(skyStorm(sky, other).flashRate == 0 && flashes(skyStorm(sky, other), 0, 600).empty(), "no lightning where there is none");
    expect(!flashes(a, 0, 600).empty() && !flashes(b, 0, 600).empty(), "and both flash");
}

void glow() {
    const Flash f{.seed = 3};
    // One way up and one way down: what the rule for people who are sensitive to light asks for.
    int turns = 0;
    float last = 0, most = 0;
    bool up = true;
    for (int i = 0; i <= 1000; ++i) {
        const float g = flashGlow(f, i / 1000.);
        expect(g >= 0 && g <= 1, "between 0 and 1");
        if ((g > last) != up && g != last)
            up = !up, ++turns;
        most = std::max(most, g), last = g;
    }
    expect(turns == 1 && most > .95f && last == 0, "one rise and one fall to nothing");
    float quick = 0;
    for (int i = 1; i < 1000; ++i)
        quick = std::max(quick, flashGlow(f, i / 1000., true));
    expect(quick > .9f && flashGlow(f, -1, true) == 0 && flashGlow(f, 2, true) == 0, "with strokes on request");
}

void light() {
    auto s = storm(20);
    s.bolts = 1;
    int lit = 0;
    for (int i = 0; i < 6000; ++i) {
        const auto l = flashLights(s, i / 60.);
        if (l[0].reach > 0) {
            ++lit;
            expect(l[1].reach > 0 && l[1].position.y < s.base && l[0].position.y > s.base, "one light in the cloud and one below it");
            expect(l[0].intensity.x > 0 && l[0].intensity.z > l[0].intensity.x, "blueish white");
        }
    }
    expect(lit > 300 && lit < 3000, "dark most of the time");
    s.brightness = 0;
    for (int i = 0; i < 600; ++i)
        expect(flashLights(s, i / 10.)[0].reach == 0, "a player can switch it off");
}

void path() {
    auto s = storm();
    s.bolts = 1;
    for (const auto& f : flashes(s, 0, 600)) {
        const auto bolt = boltPath(s, f);
        expect(bolt.size() > 200 && bolt.size() < 2048, "some hundred pieces: " + std::to_string(bolt.size()));
        expect(glm::distance(bolt[0].from, glm::vec3(f.place.x, f.height, f.place.y)) < 1, "it begins in the cloud");
        std::size_t main = 0;
        double bend = 0;
        while (main < bolt.size() && bolt[main].main)
            ++main;
        expect(std::abs(bolt[main - 1].to.y - s.ground) < 1, "and ends on the ground");
        for (std::size_t i = 1; i < main; ++i)
            bend += std::acos(std::clamp(double(glm::dot(glm::normalize(bolt[i].to - bolt[i].from), glm::normalize(bolt[i - 1].to - bolt[i - 1].from))), -1., 1.));
        bend *= 180 / std::numbers::pi / double(main - 1);
        expect(bend > 12 && bend < 24, "it bends by about 16 degrees at each step: " + std::to_string(bend));
        double mean = 0;
        for (std::size_t i = 0; i < main; ++i)
            mean += bolt[i].bright / double(main);
        expect(mean > .7 && mean < 1.3, "the channel is about 1 bright: " + std::to_string(mean));
        std::size_t ends = 0;
        for (std::size_t i = main; i < bolt.size(); ++i) {
            expect(!bolt[i].main && bolt[i].bright < .35f && bolt[i].to.y > s.ground - 1, "branches are faint and stay above the ground");
            if (i + 1 == bolt.size() || bolt[i + 1].from != bolt[i].to)
                ++ends, expect(bolt[i].bright < .04f, "and fade away: " + std::to_string(bolt[i].bright));
        }
        expect(ends >= 15, "many of them: " + std::to_string(ends));
        expect(boltPath(s, f)[main / 2].to == bolt[main / 2].to, "the same path each time");
        if (f.start > 60)
            break;
    }
    s.bolts = 0;
    expect(boltPath(s, flashes(s, 0, 600)[0]).empty(), "no channel for a flash in the cloud");
}

void sound() {
    auto s = storm();
    const glm::vec3 ear{0, 2, 0};
    const auto all = thunder(s, ear, 0, 600);
    expect(all.size() > 60, "every flash within reach is heard");
    std::size_t n = 0;
    for (int f = 0; f < 36000; ++f)
        n += thunder(s, ear, f / 60., (f + 1) / 60.).size();
    expect(n == all.size(), "once each, frame by frame");
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& t = all[i];
        expect(!i || t.at >= all[i - 1].at, "in order");
        expect(std::abs(t.at - t.flash.start - t.distance / 343) < 1e-3, "three seconds a kilometre");
        expect(t.loudness > 0 && t.loudness <= 1 && t.rumble > 0 && t.rumble < 40, "loudness and length");
    }
    s.centre = {60000, 0};
    expect(thunder(s, ear, 0, 600).empty(), "silent beyond 25 kilometres");
}
} // namespace

int main() {
    settings();
    times();
    turns();
    ofSky();
    glow();
    light();
    path();
    sound();
    if (!failures)
        std::puts("lightning: ok");
    return failures != 0;
}
