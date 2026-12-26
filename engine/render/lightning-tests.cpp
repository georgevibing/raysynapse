// CPU contracts for lightning: the same flashes for the same time, never two within a second, one rise and one fall, a bolt
// that reaches the ground, the settings of its look, light and thunder by distance.
#include "lightning.hpp"
#include <array>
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
    rejects("Storm::anvil", [](auto& s) { s.anvil = 1e6; });
    rejects("LightningLook::color", [](auto& s) { s.look.color.g = -1; });
    rejects("LightningLook::strength", [](auto& s) { s.look.strength = 11; });
    rejects("LightningLook::bolts", [](auto& s) { s.look.bolts = 2; });
    rejects("LightningLook::crawlers", [](auto& s) { s.look.crawlers = -1; });
    rejects("LightningLook::forks", [](auto& s) { s.look.forks = 2; });
    rejects("LightningLook::line", [](auto& s) { s.look.line = -1; });
    rejects("LightningLook::width", [](auto& s) { s.look.width = 0; });
    rejects("LightningLook::glow", [](auto& s) { s.look.glow = 11; });
    rejects("LightningLook::branches", [](auto& s) { s.look.branches = 4; });
    rejects("LightningLook::reach", [](auto& s) { s.look.reach = 4; });
    rejects("LightningLook::crooked", [](auto& s) { s.look.crooked = 3; });
    rejects("LightningLook::clouds", [](auto& s) { s.look.clouds = -1; });
    rejects("LightningLook::rain", [](auto& s) { s.look.rain = std::numeric_limits<float>::quiet_NaN(); });
    rejects("LightningLook::ground", [](auto& s) { s.look.ground = 11; });
    rejects("LightningLook::duration", [](auto& s) { s.look.duration = .1f; });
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
        expect(glm::length(f.place) <= 8000 && (f.kind == FlashKind::crawler ? f.height == 1140 : f.height > 1200 && f.height < 9000), "inside of the cloud, or just below it");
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
    expect(a.anvil == -20 + sky.clouds.ceiling && glm::dot(a.anvilReach, sky.clouds.wind) > 0, "its anvil spreads where the wind goes");
    sky.clouds.storms[1].age = .2f, sky.lightning.bolts = .7f;
    expect(skyStorm(sky, 1).anvil == 0 && skyStorm(sky, 1).look == sky.lightning, "a young one has none, and it looks as the sky says");
    expect(a.index == 0 && b.index == 1 && a.count == 2 && b.count == 2 && a.seed != b.seed, "two that flash take turns");
    for (const std::size_t other : {0u, 2u, 4u})
        expect(skyStorm(sky, other).flashRate == 0 && flashes(skyStorm(sky, other), 0, 600).empty(), "no lightning where there is none");
    expect(!flashes(a, 0, 600).empty() && !flashes(b, 0, 600).empty(), "and both flash");
}

void glow() {
    // One way up and one way down: what the rule for people who are sensitive to light asks for.
    for (const auto kind : {FlashKind::bolt, FlashKind::crawler})
        for (const float duration : {.3f, 1.f, 2.f}) {
            int turns = 0;
            float last = 0, most = 0;
            bool up = true;
            for (int i = 0; i <= 1000; ++i) {
                const float g = flashGlow({.kind = kind, .seed = 3}, i / 1000., {.duration = duration});
                expect(g >= 0 && g <= 1, "between 0 and 1");
                if ((g > last) != up && g != last)
                    up = !up, ++turns;
                most = std::max(most, g), last = g;
            }
            expect(turns == 1 && most > .95f && last == 0, "one rise and one fall to nothing within a second");
        }
    const Flash f{.kind = FlashKind::bolt, .seed = 3};
    const auto sum = [&](float duration) {
        double all = 0;
        for (int i = 0; i < 1000; ++i)
            all += flashGlow(f, i / 1000., {.duration = duration}) / 1000;
        return all;
    };
    expect(std::abs(sum(1) - .24) < .02 && sum(.4f) < .5 * sum(1) && sum(2) > 1.4 * sum(1), "a quarter of a second of light, as asked");
    float quick = 0;
    for (int i = 1; i < 1000; ++i)
        quick = std::max(quick, flashGlow(f, i / 1000., {.flicker = true}));
    expect(quick > .9f && flashGlow(f, -1, {.flicker = true}) == 0 && flashGlow(f, 2, {.flicker = true}) == 0, "with strokes on request");
}

void kinds() {
    auto s = storm(30);
    const auto count = [&s] {
        std::array<double, 3> n{};
        const auto all = flashes(s, 0, 20000);
        for (const auto& f : all)
            n[std::size_t(f.kind)] += 1. / double(all.size());
        return n;
    };
    auto n = count();
    expect(std::abs(n[1] - .25) < .02 && std::abs(n[2] - .06) < .02, "a quarter strikes the ground and few run along the cloud");
    s.look.bolts = 0, s.look.crawlers = 1;
    n = count();
    expect(n[2] > .999, "crawlers alone");
    s.look.crawlers = 0;
    expect(count()[0] > .999, "or none that is seen below the cloud");
}

void light() {
    auto s = storm(20);
    s.look.bolts = 1;
    int lit = 0;
    for (int i = 0; i < 6000; ++i) {
        const auto l = flashLights(s, i / 60.);
        if (l.intensity > 0) {
            ++lit;
            expect(l.base.y == s.base && l.foot.y == s.ground && l.inside[3] == l.base && l.inside[0].y > s.base, "from the cloud to its base and to the ground");
            expect(std::abs(l.within + l.below - 1) < 1e-5f && l.below > 0, "shares of one light");
        }
    }
    expect(lit > 300 && lit < 3000, "dark most of the time");
    s.look.bolts = 0;
    for (int i = 0; i < 6000; ++i)
        expect(flashLights(s, i / 60.).below == 0, "none below the cloud without a bolt");
    s.look.strength = 0;
    for (int i = 0; i < 600; ++i)
        expect(flashLights(s, i / 10.).intensity == 0, "a player can switch it off");
}

double bends(const BoltPath& path) {
    double sum = 0, count = 0;
    for (std::size_t i = 1; i < path.pieces.size(); ++i) {
        const auto &a = path.pieces[i - 1], &b = path.pieces[i];
        if (a.main && b.main && a.to == b.from)
            sum += std::acos(std::clamp(double(glm::dot(glm::normalize(a.to - a.from), glm::normalize(b.to - b.from))), -1., 1.)), ++count;
    }
    return sum * 180 / std::numbers::pi / std::max(1., count);
}

void path() {
    auto s = storm();
    s.look.bolts = 1;
    std::size_t one = 0, more = 0;
    double branches = 0, bare = 0, near = 0, wide = 0;
    for (const auto& f : flashes(s, 0, 3000)) {
        s.look = {.bolts = 1};
        const auto bolt = boltPath(s, f);
        const auto& all = bolt.pieces;
        expect(all.size() > 60 && all.size() <= 2048, "some hundred pieces: " + std::to_string(all.size()));
        expect(glm::distance(all[0].from, bolt.inside[0]) < 1 && bolt.inside[0].y > s.base && bolt.base.y == s.base, "it begins in the cloud");
        int feet = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            expect(all[i].to.y > s.ground - 40 && all[i].bright < 3 && all[i].bright >= 0, "nothing below the ground"); // Small bends at its foot.
            const bool last = i + 1 == all.size() || all[i + 1].from != all[i].to;
            if (all[i].main && last && std::abs(all[i].to.y - s.ground) < 1)
                ++feet;
            if (!all[i].main && last)
                expect(all[i].bright < .06f, "branches fade away: " + std::to_string(all[i].bright));
        }
        expect(feet >= 1 && feet <= 4 && glm::distance(glm::vec2(bolt.foot.x, bolt.foot.z), glm::vec2(f.place)) < 2 * (s.base - s.ground), "it strikes one place or a few");
        ++(feet > 1 ? more : one);
        const double bend = bends(bolt);
        expect(bend > 10 && bend < 28, "it bends by about 16 degrees at each step: " + std::to_string(bend));
        expect(boltPath(s, f).pieces[all.size() / 2].to == all[all.size() / 2].to, "the same path each time");
        // What the game chooses.
        const auto far = [&](const BoltPath& p) {
            double sum = 0;
            for (const auto& piece : p.pieces)
                sum += piece.main ? 0 : glm::distance(piece.from, piece.to);
            return sum;
        };
        branches += far(bolt);
        s.look.branches = 0;
        const auto plain = boltPath(s, f);
        bare += far(plain);
        std::vector<glm::vec3> with, without; // The channels alone.
        for (const auto& piece : all)
            if (piece.main)
                with.push_back(piece.to);
        for (const auto& piece : plain.pieces)
            without.push_back(piece.to);
        expect(with == without, "the channels stay where they are");
        s.look.branches = 1, s.look.reach = .4f;
        near += far(boltPath(s, f));
        s.look.reach = 2;
        wide += far(boltPath(s, f));
        s.look = {.bolts = 1, .crooked = 0};
        expect(bends(boltPath(s, f)) < 1, "straight without bends");
        s.look.crooked = 1.8f;
        expect(bends(boltPath(s, f)) > 1.4 * bend, "and sharper with more");
        s.look = {.bolts = 1, .branches = 3, .reach = 3, .crooked = 2};
        expect(boltPath(s, f).pieces.size() <= 2048, "never too many");
        if (one + more >= 200)
            break;
    }
    expect(float(more) > .3f * float(one + more) && float(more) < .5f * float(one + more), "four in ten strike several places: " + std::to_string(more));
    expect(branches > 0 && bare == 0 && near < .7 * branches && wide > 1.2 * branches, "as many branches as asked, and as long");

    s = storm(), s.look = {.bolts = 0, .crawlers = 1};
    s.anvil = 9000, s.anvilReach = {30000, 0};
    for (const auto& f : flashes(s, 0, 600)) {
        const auto crawler = boltPath(s, f);
        double far = 0;
        float late = 0;
        for (const auto& p : crawler.pieces) {
            expect(p.to.y > 5500 && p.to.y < 9000, "below the anvil: " + std::to_string(p.to.y));
            far = std::max(far, double(glm::distance(p.to, crawler.pieces[0].from))), late = std::max(late, p.after);
        }
        expect(far > 1500 && far < 14000 && late > .03f && late < .8f, "kilometres long, and it takes time to get there: " + std::to_string(far));
        expect(crawler.pieces.size() > 60 && crawler.pieces.size() <= 2048 && crawler.base == crawler.foot, "it stays up there");
    }
    s.look = {.bolts = 0, .crawlers = 0};
    for (const auto& f : flashes(s, 0, 600))
        for (const auto& p : boltPath(s, f).pieces)
            expect(p.to.y > s.base - 1000 && p.to.y < s.top + 500, "a flash inside stays inside, but for some of its branches");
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
    kinds();
    light();
    path();
    sound();
    if (!failures)
        std::puts("lightning: ok");
    return failures != 0;
}
