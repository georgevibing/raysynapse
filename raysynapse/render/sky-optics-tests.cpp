// Angles, colours and intensities of render::skyOptics against observed and published values.
#include "sky-optics.hpp"
#include <cstdio>
#include <string>

namespace {
using namespace raysynapse::render;
namespace optics = detail::optics;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "sky-optics: FAILED %s\n", what.c_str());
        ++failures;
    }
}
void about(double value, double wanted, double error, const std::string& what) {
    expect(std::abs(value - wanted) <= error, what + ": " + std::to_string(value) + ", not " + std::to_string(wanted));
}
double bright(glm::vec3 c) { return .2126 * c.x + .7152 * c.y + .0722 * c.z; }
// The angle at which a channel is brightest between two others.
double peak(const SkyOptics& o, SkyOptics::Row row, int channel, double from, double to) {
    double best = -1e9, at = 0;
    for (double a = from; a <= to; a += .02)
        if (const double v = o.at(row, a)[channel]; v > best)
            best = v, at = a;
    return at;
}

void angles(const SkyOptics& o) {
    // The bow: red outside at 42.3 degrees, blue inside. The second one the other way round, and dark between them.
    about(peak(o, SkyOptics::rain, 0, 40, 45), 42, .35, "red of the bow");
    about(peak(o, SkyOptics::rain, 2, 38, 45), 40.9, .4, "blue of the bow");
    about(peak(o, SkyOptics::rain, 0, 49, 54), 51, .4, "red of the second bow");
    about(peak(o, SkyOptics::rain, 2, 49, 56), 53, .5, "blue of the second bow");
    for (double a = 44; a <= 49; a += .5)
        expect(std::abs(bright(o.at(SkyOptics::rain, a))) < .02 * bright(o.at(SkyOptics::rain, 41.5)), "the dark band at " + std::to_string(a));
    expect(bright(o.at(SkyOptics::rain, 36)) > 5 * bright(o.at(SkyOptics::rain, 47)), "brighter inside the bow than outside");
    const double second = bright(o.at(SkyOptics::rain, 51.6)) / bright(o.at(SkyOptics::rain, 41.6));
    expect(second > .06 && second < .25, "the second bow is about a seventh of the first");
    // The halo: red and sharp inside, then white, half gone after four degrees.
    about(haloAngle(650), 21.7, .15, "halo of red light");
    about(haloAngle(450), 22.3, .15, "halo of blue light");
    expect(bright(o.at(SkyOptics::halo, 20.5)) < .01, "dark inside the halo");
    const auto edge = o.at(SkyOptics::halo, 21.75);
    expect(edge.x > 2 * edge.y && edge.x > .3f, "its inner edge is red");
    about(bright(o.at(SkyOptics::halo, 26)) / bright(o.at(SkyOptics::halo, 22.6)), .5, .12, "it fades outward");
    // Sun dogs move away from the ring while the sun climbs.
    about(sunDogAzimuth(0), 21.9, .15, "sun dogs at the horizon");
    about(sunDogAzimuth(30), 28.8, .3, "sun dogs at 30 degrees");
    about(sunDogAzimuth(50), 51.7, .8, "sun dogs at 50 degrees");
    expect(sunDogAzimuth(62) < 0, "none for a high sun");
    // Rings of 10 micrometre droplets, as others compute them: red at 1.6 and 1.9 degrees.
    about(peak(o, SkyOptics::fogbow, 0, 1, 3), 1.9, .35, "red of the glory");
    about(peak(o, SkyOptics::fogbow, 1, 30, 45), 38, 1.5, "the fogbow");
    const auto ring = o.at(SkyOptics::corona, 1.65);
    expect(ring.x > 1.5f * ring.z, "the corona has a red edge");
}

void amounts() {
    // The scattered energy equals the extinction for a non-absorbing sphere.
    const optics::Ball ball(2 * optics::pi * 3, 1.333);
    double sum = 0;
    constexpr int parts = 20000;
    for (int i = 0; i < parts; ++i) {
        const double a = optics::pi * (i + .5) / parts;
        sum += ball.at(std::cos(a)) * 2 * optics::pi * std::sin(a) * optics::pi / parts;
    }
    about(sum, 1, 1e-3, "a droplet returns all of its light");
    // After one reflection inside, a drop sends 4 percent of its light back, by Fresnel's laws.
    optics::Curve<double> back(0, 180, 3601);
    optics::bow(back, 1.333, 1, 1);
    sum = 0;
    for (std::size_t i = 0; i < back.values.size(); ++i)
        sum += back.values[i] * 2 * optics::pi * std::sin(back.angle(i) * optics::rad) * back.step * optics::rad;
    about(sum, .041, .012, "light of the first bow");
}

void colours() {
    // The table adapts to the colour primaries of the sky and gives the same result for each of them.
    const glm::dmat3 toScene{{1.7, -.03, -.03}, {-.7, 1.03, -.04}, {.07, -.04, 1.03}};
    const auto plain = skyOptics(), other = skyOptics(toScene);
    const auto white = toScene * glm::dvec3(1);
    for (double a : {36., 41.5, 42., 51.}) {
        const glm::dvec3 seen = toScene * glm::dvec3(other.at(SkyOptics::rain, a)), wanted(plain.at(SkyOptics::rain, a));
        expect(bright(seen) > .5 * bright(wanted) * bright(white) - 1e-3, "as bright in other colours at " + std::to_string(a));
    }
    bool refused = false;
    try {
        (void)skyOptics(glm::dmat3(0));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    expect(refused, "a matrix without an inverse is refused");
}
} // namespace

int main() {
    const auto table = skyOptics();
    angles(table);
    amounts();
    colours();
    for (const auto& t : table.texels)
        expect(std::isfinite(t.x + t.y + t.z), "every texel is finite");
    if (!failures)
        std::puts("sky-optics: ok");
    return failures != 0;
}
