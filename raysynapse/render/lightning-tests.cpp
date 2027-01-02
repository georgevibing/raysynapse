// CPU contracts for lightning: deterministic flashes, at most one a second also while the rates change, one rise and one
// decay per flash, bolts that reach the ground, look settings, and light and thunder by distance.
#include "lightning.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::render;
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
        try {
            set(s);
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
    rejects("LightningLook::strength", [](auto& s) { s.look.strength = std::numeric_limits<float>::infinity(); });
    rejects("LightningLook::bolts", [](auto& s) { s.look.bolts = 2; });
    rejects("LightningLook::crawlers", [](auto& s) { s.look.crawlers = -1; });
    rejects("LightningLook::forks", [](auto& s) { s.look.forks = 2; });
    rejects("LightningLook::line", [](auto& s) { s.look.line = -1; });
    rejects("LightningLook::width", [](auto& s) { s.look.width = 0; });
    rejects("LightningLook::glow", [](auto& s) { s.look.glow = std::numeric_limits<float>::infinity(); });
    rejects("LightningLook::branches", [](auto& s) { s.look.branches = 4; });
    rejects("LightningLook::reach", [](auto& s) { s.look.reach = 4; });
    rejects("LightningLook::crooked", [](auto& s) { s.look.crooked = 3; });
    rejects("LightningLook::clouds", [](auto& s) { s.look.clouds = -1; });
    rejects("LightningLook::rain", [](auto& s) { s.look.rain = std::numeric_limits<float>::quiet_NaN(); });
    rejects("LightningLook::ground", [](auto& s) { s.look.ground = -1; });
    rejects("LightningLook::duration", [](auto& s) { s.look.duration = .1f; });
    rejects("Storm::total", [](auto& s) { s.total = 61; });
    rejects("Storm::before", [](auto& s) { s.before = 25, s.total = 30; }); // 25 and the rate of 10 exceed 30.
    rejects("flashes needs times", [](auto& s) { (void)flashes(s, 0, 1e13); });
    rejects("flashes needs times", [](auto& s) { (void)flashes(s, std::numeric_limits<double>::quiet_NaN(), 1); });
    rejects("flashes needs a range", [](auto& s) { (void)flashes(s, 0, 86401); });
    rejects("flashes needs a range", [](auto& s) { (void)thunder(s, {}, 0, 1e9); });
    // The light stays finite at the upper ends of all factors.
    auto bright = storm(mostFlashes);
    bright.look.color = glm::vec3(1e6f), bright.look.strength = 1e6f;
    bright.look.line = bright.look.glow = bright.look.clouds = bright.look.rain = bright.look.ground = 1e6f;
    validateStorm(bright);
    float most = 0;
    for (int i = 0; i < 600; ++i)
        most = std::max(most, flashLights(bright, i / 60.).intensity);
    expect(most > 1e12f && std::isfinite(most * bright.look.color.x * bright.look.ground), "finite light at the upper ends");
}
void expectApart(const std::vector<double>& starts, const std::string& where) {
    for (std::size_t i = 1; i < starts.size(); ++i)
        if (starts[i] - starts[i - 1] < 1 - 1e-6) {
            expect(false, "a second between two flashes " + where);
            return;
        }
}

void times() {
    for (float rate : {2.f, 10.f, 30.f, 45.f, mostFlashes}) {
        const auto s = storm(rate);
        const auto all = flashes(s, 0, 1000);
        std::vector<double> starts;
        for (const auto& f : all)
            starts.push_back(f.start);
        expectApart(starts, "at " + std::to_string(rate));
        const double wanted = rate * 1000. / 60;
        expect(std::abs(double(all.size()) - wanted) < 4 * std::sqrt(wanted) + 1, "about as many as asked at " + std::to_string(rate));
        // Evaluation per frame, or from any start time, gives the same flashes.
        std::size_t n = 0;
        for (int f = 0; f < 60000; ++f)
            for (const auto& one : flashes(s, f / 60., (f + 1) / 60.)) {
                expect(n < all.size() && one.start == all[n].start && one.place == all[n].place && one.seed == all[n].seed, "frame by frame");
                ++n;
            }
        expect(n == all.size(), "none lost and none twice");
    }
    expect(flashes(storm(), 1e9, 1e9 + 600).size() > 50 && flashes(storm(), -1e6, -1e6 + 600).size() > 50, "far from the start as well");
    // The longest range is complete.
    const auto day = flashes(storm(), 0, 86400);
    expect(day.size() > 13500 && day.size() < 15300 && day[0].start == flashes(storm(), 0, 100)[0].start, "all flashes of a day");
    auto other = storm();
    other.seed = 8;
    expect(!std::ranges::equal(flashes(storm(), 0, 1000), flashes(other, 0, 1000), {}, &Flash::start, &Flash::start), "another seed, other times");
    expect(flashes(storm(), 0, 100)[0].place != flashes(other, 0, 100)[0].place, "and other places");
    // Flashes move with the storm.
    auto moved = storm();
    moved.centre = {5000, -3000};
    const auto a = flashes(storm(), 0, 100), b = flashes(moved, 0, 100);
    expect(a.size() == b.size() && glm::distance(b[0].place - a[0].place, glm::dvec2(5000, -3000)) < 1e-6, "it moves as a whole");
    for (const auto& f : flashes(storm(), 0, 1000))
        expect(glm::length(f.place) <= 8000 && (f.kind == FlashKind::crawler ? f.height == 1140 : f.height > 1200 && f.height < 9000), "inside of the cloud, or just below it");
}

void turns() {
    std::vector<double> starts;
    for (const auto& rates : {std::array{15.f, 15.f, 15.f, 15.f}, std::array{10.f, 20.f, 2.5f, 27.5f}}) {
        starts.clear();
        float before = 0;
        for (std::uint32_t i = 0; i < 4; ++i) {
            auto s = storm(rates[i]);
            s.seed = 40 + i, s.before = before, s.total = 60;
            before += rates[i];
            const auto mine = flashes(s, -400, 600);
            const double wanted = rates[i] * 1000. / 60;
            expect(std::abs(double(mine.size()) - wanted) < 4 * std::sqrt(wanted) + 1, "each storm keeps its rate: " + std::to_string(mine.size()));
            for (const auto& f : mine)
                starts.push_back(f.start);
        }
        // 60 a minute use all places, one second apart, and each belongs to exactly one storm.
        expect(starts.size() == 1000, "60 a minute for all: " + std::to_string(starts.size()));
        std::sort(starts.begin(), starts.end());
        expectApart(starts, "from four storms");
    }
    // A sum that rounding lifts above the limit keeps the spacing.
    starts.clear();
    for (std::uint32_t i = 0; i < 2; ++i) {
        auto s = storm(30);
        s.seed = 40 + i, s.before = 30.f * float(i), s.total = std::nextafter(mostFlashes, 1000.f);
        for (const auto& f : flashes(s, 0, 600))
            starts.push_back(f.start);
    }
    std::sort(starts.begin(), starts.end());
    expectApart(starts, "with a rounded sum");
}

// A blend of two skies changes the rates in every frame. Flashes are evaluated frame by frame with the rates of that
// frame, as the pipeline does. The storms differ in the strength and the kind of their flashes, so a flash that passes
// from one storm to another changes its brightness. More than three flashes in a second can trigger seizures in
// photosensitive viewers. WCAG 2.2, success criterion 2.3.1.
void blends() {
    using Rates = std::array<double, 4>; // Flashes per minute of each storm.
    const std::array looks{LightningLook{.strength = 1, .bolts = 1}, LightningLook{.strength = 3, .bolts = 0, .crawlers = 1},
                           LightningLook{.strength = .5f, .bolts = 0, .crawlers = 0}, LightningLook{.strength = 2}};
    // `passes`: whether flashes pass to another storm.
    const auto drive = [&](const std::string& name, double seconds, bool passes, const std::function<Rates(double)>& rates) {
        int passed = 0;
        for (int run = 0; run < 40; ++run) {
            const double from = 1000. * run + .053 * run; // Another phase of a cell in each run.
            const auto at = [from](int frame) { return from + frame / 60.; };
            std::vector<double> starts, rises;
            std::map<double, std::size_t> owners; // Storm of each flash by its start.
            float lowest = 0, highest = 0;
            double since = from;
            bool bright = false;
            for (int frame = 0; at(frame) < from + seconds; ++frame) {
                const auto now = rates(at(frame) - from);
                float total = 0;
                for (const double rate : now)
                    total += float(rate);
                float before = 0, light = 0;
                for (std::size_t i = 0; i < now.size(); ++i) {
                    auto s = storm(float(now[i]));
                    if (!(s.flashRate > 0))
                        continue;
                    s.seed = 40 + std::uint32_t(i), s.look = looks[i], s.before = before, s.total = total;
                    before += s.flashRate;
                    for (const auto& f : flashes(s, at(frame), at(frame + 1)))
                        starts.push_back(f.start);
                    for (const auto& f : flashes(s, at(frame) - detail::flashLong, at(frame))) {
                        light += s.look.strength * f.strength * flashGlow(f, at(frame) - f.start, s.look);
                        auto& owner = owners.try_emplace(f.start, i).first->second;
                        passed += owner != i, owner = i;
                    }
                }
                // WCAG counts a change of a tenth of the full brightness, which is 1 here. A rise counts from its start.
                light = std::min(light, 1.f);
                if (bright) {
                    highest = std::max(highest, light);
                    if (light < highest - .1f)
                        bright = false, lowest = light, since = at(frame);
                } else {
                    if (light <= lowest)
                        lowest = light, since = at(frame);
                    if (light > lowest + .1f)
                        bright = true, highest = light, rises.push_back(since);
                }
            }
            expect(!starts.empty() && !rises.empty(), "flashes during " + name);
            expectApart(starts, "during " + name);
            for (std::size_t i = 3; i < rises.size(); ++i)
                expect(rises[i] - rises[i - 3] >= 1 - 1e-6, "at most three rises in any second during " + name);
        }
        expect((passed > 0) == passes, std::to_string(passed) + " flashes pass to another storm during " + name);
    };
    const auto part = [](double t, double seconds) { return std::min(1., t / seconds); };
    const auto blend = [&](const Rates& a, const Rates& b, double seconds) {
        return [=](double t) {
            Rates now{};
            for (std::size_t i = 0; i < now.size(); ++i)
                now[i] = a[i] + (b[i] - a[i]) * part(t, seconds);
            return now;
        };
    };
    drive("a steady 60", 8, false, blend({60}, {60}, 1));
    drive("a rise to 60 in 3 s", 6, false, blend({}, {60}, 3));
    drive("a rise to 60 in 15 s", 16, false, blend({}, {60}, 15));
    drive("a fall from 60 in 8 s", 9, false, blend({60}, {}, 8));
    drive("a step from 60 to 15", 6, false, [](double t) { return Rates{t < 2 ? 60. : 15.}; });
    drive("a step from 15 to 60", 6, false, [](double t) { return Rates{t < 2 ? 15. : 60.}; });
    drive("four storms that grow", 6, false, blend({}, {10, 25, 5, 20}, 4));
    drive("four storms that fade", 6, false, blend({10, 25, 5, 20}, {}, 4));
    drive("a second storm at once", 6, true, [](double t) { return Rates{30, t < 2 ? 0. : 30.}; });
    drive("a storm that gives way to another in 4 s", 6, true, blend({60}, {0, 60}, 4));
    drive("a storm that gives way to another in 8 s", 9, true, blend({60}, {0, 60}, 8));
    drive("two of three storms that fade", 9, true, [&](double t) { return Rates{20 * (1 - part(t, 8)), 20, 20 * (1 - part(t, 5))}; });
    drive("four storms that change places", 6, true, blend({30, 0, 20, 10}, {0, 25, 5, 30}, 4));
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
    expect(a.before == 0 && b.before == 12 && a.total == 16 && b.total == 16 && a.seed != b.seed, "two that flash share one sequence");
    for (const std::size_t other : {0u, 2u, 4u})
        expect(skyStorm(sky, other).flashRate == 0 && flashes(skyStorm(sky, other), 0, 600).empty(), "no lightning where there is none");
    expect(!flashes(a, 0, 600).empty() && !flashes(b, 0, 600).empty(), "and both flash");
}

void glow() {
    // One rise and one decay per flash, as required for photosensitive viewers.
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
    std::size_t one = 0, more = 0, full = 0;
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
        // Settings of the host.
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
        expect(!plain.cut, "a bolt without branches is complete");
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
        const auto dense = boltPath(s, f);
        expect(dense.pieces.size() <= boltSegments && (!dense.cut || dense.pieces.size() > boltSegments - 8), "never too many");
        std::size_t channels = 0;
        for (std::size_t i = 0; i < dense.pieces.size(); ++i)
            channels += dense.pieces[i].main && (!i || !dense.pieces[i - 1].main || dense.pieces[i - 1].to != dense.pieces[i].from);
        expect(channels <= boltChannels, "a few channels: " + std::to_string(channels));
        full += dense.cut;
        if (one + more >= 200)
            break;
    }
    expect(full > 0, "a path reports that segments are missing");
    expect(float(more) > .3f * float(one + more) && float(more) < .5f * float(one + more), "four in ten strike several places: " + std::to_string(more));
    expect(branches > 0 && bare == 0 && near < .7 * branches && wide > 1.2 * branches, "as many branches as asked, and as long");

    s = storm(), s.look = {.bolts = 0, .crawlers = 1};
    s.anvil = 9000, s.anvilReach = {30000, 0};
    for (const auto& f : flashes(s, 0, 600)) {
        const auto crawler = boltPath(s, f);
        double far = 0;
        float late = 0;
        for (const auto& p : crawler.pieces) {
            expect(p.to.y > 4500 && p.to.y < 9000, "below the anvil: " + std::to_string(p.to.y));
            far = std::max(far, double(glm::distance(p.to, crawler.pieces[0].from))), late = std::max(late, p.after);
        }
        expect(far > 1500 && far < 14000 && late > .03f && late < .8f, "kilometres long, and it takes time to get there: " + std::to_string(far));
        expect(crawler.pieces.size() > 60 && crawler.pieces.size() <= 2048 && crawler.base == crawler.foot, "it stays up there");
    }
    s.look = {.bolts = 0, .crawlers = 0};
    for (const auto& f : flashes(s, 0, 600))
        for (const auto& p : boltPath(s, f).pieces)
            expect(p.to.y > s.base - 1000 && p.to.y < s.top + 500, "a flash inside stays inside, but for some of its branches");
    for (const float radius : {3000.f, 6000.f, 12000.f}) {
        s.radius = radius;
        double farthest = 0;
        for (const auto& f : flashes(s, 0, 1200))
            for (const auto& p : boltPath(s, f).inside)
                farthest = std::max(farthest, glm::distance(glm::dvec2(p.x, p.z), s.centre));
        expect(farthest > .3 * radius && farthest < .8 * radius, "and goes through the towers, not through the clear air beside them");
    }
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

// Reference values of one flash of each kind, to verify identical results across compilers.
void everywhere() {
    struct Shape {
        FlashKind kind;
        float height;
        std::size_t pieces;
        glm::vec3 foot, middle, last;
    };
    const auto s = storm();
    for (const auto& want : {Shape{FlashKind::inside, 3000, 400, {1000, 3000, -2000}, {-103.955f, 3381.447f, -2308.206f}, {2502.892f, 2551.416f, -1435.083f}},
                             Shape{FlashKind::bolt, 3000, 520, {1097.604f, 0, -2064.613f}, {1165.967f, 954.998f, -1980.982f}, {1316.707f, 524.010f, -2201.532f}},
                             Shape{FlashKind::crawler, 1140, 1056, {1000, 1140, -2000}, {3801.464f, 954.958f, -873.829f}, {-1349.260f, 1073.645f, -1788.185f}}}) {
        const auto path = boltPath(s, {.place = {1000, -2000}, .height = want.height, .kind = want.kind, .seed = 7});
        const auto near = [](glm::vec3 a, glm::vec3 b) { return glm::distance(a, b) < .5f; };
        expect(path.pieces.size() == want.pieces && near(path.foot, want.foot) && near(path.pieces[path.pieces.size() / 2].to, want.middle) && near(path.pieces.back().to, want.last),
               "the same path on every platform: " + std::to_string(path.pieces.size()) + " pieces");
    }
}

int main() {
    settings();
    times();
    turns();
    blends();
    ofSky();
    glow();
    kinds();
    light();
    path();
    everywhere();
    sound();
    if (!failures)
        std::puts("lightning: ok");
    return failures != 0;
}
