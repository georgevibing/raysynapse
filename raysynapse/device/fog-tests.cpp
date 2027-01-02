// CPU contracts for volumetric fog: the froxel depth distribution, the front-to-back column
// the integrate pass walks and the scene's lookup between slices, against the closed forms of
// render/emission.hpp and render/medium.hpp. Also validation, defaults and constant packing.
#include "fog.hpp"
#include "fog-environment.hpp"
#include "../render/emission.hpp"
#include "../render/medium.hpp"
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::gpu;
namespace volume = raysynapse::render::volume;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "fog: FAILED %s\n", what.c_str());
        ++failures;
    }
}
template <class F> void rejects(F&& f, const char* field) {
    try {
        f();
    } catch (const std::invalid_argument& e) {
        expect(std::string(e.what()).find(field) != std::string::npos, std::string("message names ") + field);
        return;
    }
    expect(false, std::string("rejects ") + field);
}

// What the integrate pass stores at the far side of each slice along one column: in-scatter
// and transmittance from the eye. extinction(d) and source(d) are sampled at each slice centre.
struct Column {
    std::vector<double> depth, radiance, transmittance;
};
template <class Extinction, class Source>
Column integrate(double range, unsigned slices, Extinction extinction, Source source) {
    Column c;
    volume::Segment sum{};
    double before = 0;
    for (unsigned z = 0; z < slices; ++z) {
        const double after = detail::fogSliceDepth(double(z + 1) / slices, range);
        const double middle = detail::fogSliceDepth((z + .5) / slices, range);
        sum = volume::frontToBack(sum, volume::integrate(glm::dvec3(source(middle)), extinction(middle), after - before));
        c.depth.push_back(after);
        c.radiance.push_back(sum.radiance.x);
        c.transmittance.push_back(sum.transmission);
        before = after;
    }
    return c;
}
// The scene's lookup at a depth: linear between the far sides of the slices, from no fog at the eye.
std::pair<double, double> lookup(const Column& c, double range, double depth) {
    const auto slices = double(c.depth.size());
    const double z = std::min(detail::fogSliceCoordinate(depth, range) * slices - 1, slices - 1);
    const double below = std::floor(z);
    const int k = int(below);
    const double nearR = k < 0 ? 0 : c.radiance[size_t(k)], nearT = k < 0 ? 1 : c.transmittance[size_t(k)];
    const size_t far = size_t(std::min(k + 1, int(slices) - 1));
    const double f = z - below;
    return {nearR + (c.radiance[far] - nearR) * f, nearT + (c.transmittance[far] - nearT) * f};
}

void depthDistribution() {
    for (const double range : {16., 64., 128., 1000.}) {
        expect(detail::fogSliceDepth(0, range) == 0, "the grid starts at the eye");
        expect(std::abs(detail::fogSliceDepth(1, range) / range - 1) < 1e-12, "the grid ends at Fog::distance");
        double last = 0;
        for (unsigned z = 1; z <= 64; ++z) {
            const double d = detail::fogSliceDepth(z / 64., range);
            expect(d > last, "slices are ordered");
            expect(std::abs(detail::fogSliceCoordinate(d, range) - z / 64.) < 1e-12, "depth and slice round-trip");
            last = d;
        }
        // Thickness grows from about 0.11 D / slices at the eye to 3.5 D / slices at the far end.
        const double first = detail::fogSliceDepth(1 / 64., range), lastSlice = range - detail::fogSliceDepth(63 / 64., range);
        expect(first / (range / 64) > .1 && first / (range / 64) < .12, "first slice about 0.11 of a linear one");
        expect(lastSlice / (range / 64) > 3.4 && lastSlice / (range / 64) < 3.6, "last slice about 3.5 linear ones");
    }
    expect(detail::fogSliceCoordinate(-1, 64) == 0, "points behind the eye clamp to the first slice");
}

void homogeneous() {
    // Piecewise-constant slices integrate a constant medium exactly, whatever their thickness.
    const double sigma = .02, source = 3.;
    const auto c = integrate(128, 64, [&](double) { return sigma; }, [&](double) { return source; });
    double worstT = 0, worstR = 0;
    for (size_t z = 0; z < c.depth.size(); ++z) {
        const double t = std::exp(-sigma * c.depth[z]), r = source / sigma * (1 - t);
        worstT = std::max(worstT, std::abs(c.transmittance[z] / t - 1));
        worstR = std::max(worstR, std::abs(c.radiance[z] / r - 1));
    }
    expect(worstT < 1e-12 && worstR < 1e-12, "a homogeneous column matches Beer-Lambert and its in-scatter");
    // Between slice boundaries the scene interpolates. The kit-check cards sit at 5, 20 and 80 m.
    for (const double d : {5., 20., 80.}) {
        const auto [r, t] = lookup(c, 128, d);
        const double exact = std::exp(-sigma * d);
        expect(std::abs(t / exact - 1) < .002, "interpolated transmittance within 0.2% at " + std::to_string(d) + " m");
        expect(std::abs(r / (source / sigma * (1 - exact)) - 1) < .002, "interpolated in-scatter within 0.2%");
    }
    // Uniform sun in-scatter: L = albedo E p(cos) (1 - exp(-sigma d)), the kit-check reference.
    const double cosine = .3, g = .2, irradiance = 5;
    const double perMetre = volume::singleScatter(glm::dvec3(irradiance), 0, sigma, 1, cosine, g).x;
    const auto lit = integrate(128, 64, [&](double) { return sigma; }, [&](double) { return perMetre; });
    const auto [r20, t20] = lookup(lit, 128, 20);
    const double closed = irradiance * volume::henyeyGreenstein(cosine, g) * (1 - std::exp(-sigma * 20));
    expect(std::abs(r20 / closed - 1) < .002, "sun in-scatter matches E p (1 - T)");
    (void)t20;
}

void heightLayer() {
    // A ray straight up from below a layer: optical depth sigma0 H (1 - exp(-(h - y0)/H)) above y0.
    Fog fog;
    fog.layerExtinction = .1f;
    fog.layerHeight = 2;
    fog.layerFalloff = 5;
    const double range = 64;
    const auto c = integrate(range, 64,
                             [&](double d) { return detail::fogExtinction(fog, {0, d, 0}); },
                             [&](double) { return 0.; });
    for (const double h : {1., 10., 40.}) {
        const double below = std::min(h, 2.), above = std::max(0., h - 2);
        const double tau = .1 * below + .1 * 5 * (1 - std::exp(-above / 5));
        const auto [r, t] = lookup(c, range, h);
        expect(std::abs(t / std::exp(-tau) - 1) < .005, "height layer transmittance within 0.5% at " +
                                                            std::to_string(h) + " m");
        (void)r;
    }
}

void volumes() {
    Fog fog;
    fog.volumeCount = 2;
    fog.volumes[0] = {FogShape::box, {0, 0, 10}, {1, 1, 1}, .5f, 0};
    fog.volumes[1] = {FogShape::sphere, {0, 0, 20}, {2, 0, 0}, .4f, 1};
    expect(detail::fogExtinction(fog, {0, 0, 10}) == .5, "inside a box");
    expect(detail::fogExtinction(fog, {0, 0, 11.5}) == 0, "outside a box");
    expect(std::abs(detail::fogExtinction(fog, {0, 0, 20}) - .4) < 1e-6, "deep inside a sphere");
    expect(std::abs(detail::fogExtinction(fog, {0, 0, 21.5}) - .2) < 1e-6, "half way through the falloff");
    expect(fog.enabled(), "a volume alone turns fog on");
}

void validation() {
    expect(!Fog{}.enabled(), "the default medium is empty");
    detail::validateFog(Fog{});
    detail::validateFogGrid(0, 64);
    detail::validateFogGrid(8, 64);
    rejects([] { detail::validateFogGrid(2, 64); }, "Quality::fogTile");
    rejects([] { detail::validateFogGrid(8, 4); }, "Quality::fogSlices");
    const auto with = [](auto edit) {
        Fog fog;
        fog.extinction = .1f;
        edit(fog);
        detail::validateFog(fog);
    };
    rejects([&] { with([](Fog& f) { f.extinction = -1; }); }, "Fog::extinction");
    rejects([&] { with([](Fog& f) { f.extinction = NAN; }); }, "Fog::extinction");
    rejects([&] { with([](Fog& f) { f.albedo.y = 1.5f; }); }, "Fog::albedo");
    rejects([&] { with([](Fog& f) { f.anisotropy = 1; }); }, "Fog::anisotropy");
    rejects([&] { with([](Fog& f) { f.layerExtinction = 11; }); }, "Fog::layerExtinction");
    rejects([&] { with([](Fog& f) { f.layerHeight = INFINITY; }); }, "Fog::layerHeight");
    rejects([&] { with([](Fog& f) { f.layerFalloff = 0; }); }, "Fog::layerFalloff");
    rejects([&] { with([](Fog& f) { f.distance = .5f; }); }, "Fog::distance");
    rejects([&] { with([](Fog& f) { f.volumeCount = 9; }); }, "Fog::volumeCount");
    rejects([&] { with([](Fog& f) { f.ambientScale = -.1f; }); }, "Fog::ambientScale");
    rejects([&] { with([](Fog& f) { f.volumeCount = 1; f.volumes[0].size.y = 0; }); }, "Fog::volumes[0].size");
    rejects([&] { with([](Fog& f) { f.volumeCount = 2; f.volumes[1].extinction = -1; }); }, "Fog::volumes[1].extinction");
    rejects([&] { with([](Fog& f) { f.volumeCount = 1; f.volumes[0].falloff = -1; }); }, "Fog::volumes[0].falloff");
    // A sphere reads only x of its size.
    with([](Fog& f) {
        f.volumeCount = 1;
        f.volumes[0] = {FogShape::sphere, {}, {1, 0, 0}, .1f, 0};
    });
}

void constants() {
    const auto grid = detail::fogGrid(1672, 941, 8, 64);
    expect(grid == glm::uvec3(209, 118, 64), "grid of the reference view at 8 pixels");
    expect(detail::fogVolumeBytes(grid) == 209ull * 118 * 64 * 8, "eight bytes per froxel");
    raysynapse::render::Perspective camera{{0, 1, 0}, {0, 0, -1}, std::numbers::pi_v<float> / 3, 16.f / 9, .1f, 100};
    Fog fog;
    fog.extinction = .05f;
    auto f = detail::fogFrame(fog, grid, 8, {1672, 941}, camera, nullptr, glm::vec3(.2f), 1, 3);
    expect(f.temporal.w == 0 && f.previousEye.w == 0, "no history without a previous frame");
    expect(std::abs(glm::length(glm::vec3(f.up)) - std::tan(std::numbers::pi_v<float> / 6)) < 1e-6,
           "up spans half the field at unit depth");
    expect(std::abs(glm::length(glm::vec3(f.right)) / glm::length(glm::vec3(f.up)) - 16.f / 9) < 1e-5,
           "right spans the aspect");
    const auto basis = detail::fogBasis(camera);
    f = detail::fogFrame(fog, grid, 8, {1672, 941}, camera, &basis, glm::vec3(.2f), .5f, 4);
    expect(f.temporal.w == detail::fogHistory && f.previousEye.w == 1 && f.ambient.w == .5f,
           "history with its exposure ratio");
    auto ortho = camera;
    ortho.orthoHeight = 10;
    f = detail::fogFrame(fog, grid, 8, {1672, 941}, ortho, &basis, glm::vec3(.2f), 1, 5);
    expect(f.temporal.w == 0 && f.depth.w == 1, "switching projection starts again");
    for (std::uint64_t i = 0; i < 32; ++i) {
        const auto j = detail::fogJitter(i);
        expect(j.x >= 0 && j.x < 1 && j.y >= 0 && j.y < 1 && j.z >= 0 && j.z < 1, "jitter within a froxel");
    }
    expect(detail::fogJitter(1) != detail::fogJitter(2) && detail::fogJitter(0) == detail::fogJitter(16),
           "16 jitter positions repeat");
}
// Where the parts of the open sky lie behind the froxels.
void parts() {
    const auto none = detail::airTable(0, {});
    expect(none.bits == 0 && none.bytes == detail::fogHeaderWords * 4, "a volume without parts is its header");
    std::array<std::uint64_t, detail::airParts> bytes{};
    bytes[std::size_t(detail::AirPart::clear)] = 100;
    bytes[std::size_t(detail::AirPart::shelter)] = 64;
    const auto two = detail::airTable(800, bytes);
    expect(two.bits == (2u | 8u), "a bit for each part");
    expect(two.at[0] == 8 + 100 && two.at[1] == 0 && two.at[2] == 8 + 100 + 13 && two.bytes == 8 * (8 + 100 + 13 + 8),
           "parts follow the froxels and begin at whole elements");
    // D3D12 binds the raw samples at this byte offset while injection reads the cloud map.
    // The neighbour clamp consumes the samples before integration overwrites the same range.
    expect(detail::fogSampleOffset == 8 * sizeof(std::uint32_t) * 2, "FOG_HEADER occupies eight uint2 elements");
    bytes.fill(0);
    const auto clouds = std::size_t(detail::AirPart::clouds);
    bytes[clouds] = 8192;
    for (const auto size : {glm::uvec2(1), glm::uvec2(1672, 941), glm::uvec2(3840, 2160)}) {
        const auto samples = detail::fogVolumeBytes(detail::fogGrid(size.x, size.y, 8, 64));
        const auto end = detail::fogSampleOffset + samples;
        const auto sky = detail::airTable(samples, bytes);
        expect(detail::airTable(samples, {}).bytes == end, "temporary samples fit in the integrated volume");
        expect(8ull * sky.at[clouds] == end && sky.bytes == end + bytes[clouds],
               "the entire cloud map follows the temporary samples");
    }
}
} // namespace

// The sky's mean radiance: a constant irradiance tile gives that constant, and two halves of
// the sphere with different values give their average, whatever the octahedral area.
void environment() {
    const unsigned size = 128; // At 32 texels the diamond's edge texels alone are 3% of the answer.
    raysynapse::materials::Environment e{4 * size, 3 * size, std::vector<uint16_t>(std::size_t(4 * size) * 3 * size * 4)};
    const auto fill = [&](auto value) {
        for (unsigned y = 0; y < size; ++y)
            for (unsigned x = 0; x < size; ++x) {
                const auto at = raysynapse::materials::ibl::channel(size, 10, x, y);
                const float u = (float(x) - .5f) / float(size - 2) * 2 - 1, v = (float(y) - .5f) / float(size - 2) * 2 - 1;
                const glm::vec3 c = value(std::abs(u) + std::abs(v) < 1);
                for (int k = 0; k < 3; ++k)
                    e.rgba16f[at + k] = glm::packHalf1x16(c[k]);
            }
    };
    fill([](bool) { return glm::vec3(.25f, .5f, 2); });
    const auto flat = detail::environmentMean(e);
    expect(std::abs(flat.x - .25f) < 1e-4f && std::abs(flat.y - .5f) < 1e-4f && std::abs(flat.z - 2) < 1e-3f,
           "constant sky gives its radiance");
    fill([](bool up) { return glm::vec3(up ? 1.f : 0.f); });
    const auto half = detail::environmentMean(e);
    expect(std::abs(half.x - .5f) < .01f, "half a sky gives half its radiance, got " + std::to_string(half.x));
    rejects([] { (void)detail::environmentMean({128, 96, {}}); }, "Quality::environment");
}

// Each signal that starts the fog again, with a change beside it that must not.
void cuts() {
    Fog fog;
    fog.extinction = .05f;
    fog.distance = 40;
    const raysynapse::render::Perspective camera{{0, 1.5f, 0}, {0, 0, -1}, 1.f, 16.f / 9, .1f, 100};
    const auto basis = detail::fogBasis(camera);
    const glm::uvec2 size(960, 540);
    const detail::FogMemory last{true, size, basis, fog, 1};
    const auto cut = [&](bool host, glm::uvec2 s, const raysynapse::render::Perspective& c, const Fog& f, float gain) {
        return detail::fogCut(last, host, s, detail::fogBasis(c), f, gain);
    };
    expect(detail::fogCut({}, false, size, basis, fog, 1) == detail::fogHost, "a new view starts without history");
    expect(cut(false, size, camera, fog, 1) == detail::fogKept, "an unchanged frame keeps history");
    expect(cut(true, size, camera, fog, 1) == detail::fogHost, "a host cut starts again");
    expect(cut(false, {640, 360}, camera, fog, 1) == detail::fogSize, "a resize starts again");
    auto moved = camera;
    moved.eye.x += 2.6f; // 40 m / 16 = 2.5 m.
    expect(cut(false, size, moved, fog, 1) == detail::fogJump, "a jump beyond a sixteenth of the grid starts again");
    moved.eye.x = 2.4f;
    expect(cut(false, size, moved, fog, 1) == detail::fogKept, "a step within it keeps history");
    auto turned = camera;
    turned.forward = glm::normalize(glm::vec3(std::sin(.8f), 0, -std::cos(.8f))); // 46 degrees.
    expect(cut(false, size, turned, fog, 1) == detail::fogJump, "a turn beyond 45 degrees starts again");
    turned.forward = glm::normalize(glm::vec3(std::sin(.76f), 0, -std::cos(.76f))); // 43.5 degrees.
    expect(cut(false, size, turned, fog, 1) == detail::fogKept, "a smaller turn keeps history");
    auto parallel = camera;
    parallel.orthoHeight = 6;
    expect(cut(false, size, parallel, fog, 1) == detail::fogJump, "a change of projection starts again");
    auto zoomed = camera;
    zoomed.fovY = .5f;
    expect(cut(false, size, zoomed, fog, 1) == detail::fogKept, "a zoom is reprojected");
    auto changed = fog;
    changed.anisotropy = .01f;
    expect(cut(false, size, camera, changed, 1) == detail::fogSettings, "a fog setting change starts again");
    changed = fog;
    changed.volumeCount = 1;
    expect(cut(false, size, camera, changed, 1) == detail::fogSettings, "a fog volume change starts again");
    expect(cut(false, size, camera, fog, 2.1f) == detail::fogExposure, "an exposure step above 2 starts again");
    expect(cut(false, size, camera, fog, .45f) == detail::fogExposure, "an exposure step below 1/2 starts again");
    expect(cut(false, size, camera, fog, 1.9f) == detail::fogKept, "a smaller exposure change is rescaled");
    expect(cut(true, {640, 360}, moved, changed, 1) == (detail::fogHost | detail::fogSize | detail::fogSettings),
           "several signals each set their bit");
}

int main() {
    // A 128 MiB binding holds the samples but is 64 bytes short of the scene header.
    constexpr std::uint64_t limit = 128ull << 20;
    const auto full = detail::fogGrid(1024, 1024, 4, 256);
    detail::validateFogStorage(full, limit + 64);
    detail::validateFogStorage(detail::fogGrid(1024, 1024, 4, 255), limit);
    rejects([&] { detail::validateFogStorage(full, limit); }, "Quality::fogTile");
    rejects([&] { detail::validateFogStorage(full, limit + 63); }, "Quality::fogSlices");
    rejects([&] { detail::validateFogStorage(detail::fogGrid(~0u, ~0u, 4, 256), limit); }, "fogTile");
    cuts();
    environment();
    depthDistribution();
    homogeneous();
    heightLayer();
    volumes();
    validation();
    constants();
    parts();
    if (failures)
        return 1;
    std::puts("fog: all checks passed");
    return 0;
}
