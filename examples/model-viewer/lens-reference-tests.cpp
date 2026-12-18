#include "lens-reference.hpp"
#include <array>
#include <iostream>
#include <limits>
#include <numbers>

namespace {
using namespace model_viewer;

void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void nearEnough(double actual, double expected, double tolerance, const char* message) {
    if (!(std::abs(actual - expected) <= tolerance)) {
        std::cerr << message << " measured " << actual << ", expected " << expected << '\n';
        throw std::runtime_error(message);
    }
}

void reject(auto call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid input accepted");
}

LensReferenceConfig fixture() {
    LensReferenceConfig cfg;
    cfg.baseCamera.eye = {1.2f, .8f, 3.5f};
    cfg.baseCamera.forward = glm::normalize(glm::vec3{.25f, -.15f, -.95f});
    cfg.optics = {50, 24, .5f};
    cfg.focusDistanceMeters = 2.5f;
    cfg.fNumber = 2;
    return cfg;
}

void signedRadius() {
    const auto cfg = fixture();
    const auto radius = [&](double z, float aperture = 2) {
        return signedCircleOfConfusionRadiusPx(cfg.optics, 2.5, aperture, z, cfg.height);
    };
    constexpr double f = .05, h = .024, focus = 2.5, n = 2;
    for (double z : {.5, 1.5, 2.5, 3.5, 10., 100.}) {
        // Direct substitution into docs/qualification.md, using metres.
        const double expected = cfg.height * f * f * (focus - z) / (2 * n * h * z * (focus - f));
        nearEnough(radius(z), expected, 1e-9, "Signed blur radius");
        check(radius(z, 0) == 0, "Nonzero pinhole radius");
    }
    check(radius(1.5) > 0 && radius(focus) == 0 && radius(3.5) < 0, "Near/far sign");
    nearEnough(radius(1.5) / -radius(3.5), 3.5 / 1.5, 1e-12, "Near/far asymmetry");
    nearEnough(radius((std::numeric_limits<double>::max)()),
               -double(cfg.height) * f * f / (2 * n * h * (focus - f)), 1e-9, "Far asymptote");
}

void parallax() {
    struct Lens {
        float mm, focus, aperture;
        double nearZ, farZ;
    };
    double worst = 0;
    for (const Lens lens :
         {Lens{50, 2.5f, 2, 1.5, 3.5}, Lens{85, .6f, 2.8f, .4, .8}, Lens{35, 1.5f, 4, .5, 2.5}}) {
        auto cfg = fixture();
        cfg.optics.focalMm = lens.mm;
        cfg.focusDistanceMeters = lens.focus;
        cfg.fNumber = lens.aperture;
        // Portrait output deliberately differs from the original camera aspect.
        if (lens.mm == 35)
            std::swap(cfg.width, cfg.height);
        auto pin = cfg;
        pin.fNumber = 0;
        pin.sampleCount = 1;
        const auto control = generateLensReferenceSequence(pin);
        const auto seq = generateLensReferenceSequence(cfg);
        check(seq.samples.size() == 64 && seq.effectiveFovYRad == control.effectiveFovYRad,
              "Pinhole FOV or sample count");
        const auto& camera = cfg.baseCamera;
        const glm::dvec3 eye(camera.eye), forward = glm::normalize(glm::dvec3(camera.forward));
        const auto right = glm::normalize(glm::cross(forward, glm::dvec3(camera.up)));
        const auto up = glm::cross(right, forward);
        const auto point = [&](double z, double x, double y) {
            return eye + forward * z + right * x + up * y;
        };
        const auto project = [&](const LensSample& s, glm::dvec3 p) {
            return projectWorldToPixel(s.viewProjection, p, cfg.width, cfg.height);
        };
        for (auto p : {point(lens.focus, 0, 0), point(lens.focus, .25, -.15), point(lens.focus, -.2, .18)}) {
            const auto nominal = project(control.samples[0], p);
            for (const auto& s : seq.samples)
                worst = (std::max)(worst, glm::length(project(s, p) - nominal));
        }

        double nearRadius = 0;
        for (double z : {lens.nearZ, lens.farZ}) {
            const auto p = point(z, .12, -.08);
            const auto nominal = project(control.samples[0], p);
            const double radius =
                signedCircleOfConfusionRadiusPx(cfg.optics, lens.focus, lens.aperture, z, cfg.height);
            double maximum = 0;
            for (const auto& s : seq.samples) {
                const auto delta = project(s, p) - nominal;
                nearEnough(delta.x, -s.apertureDisc.x * radius, 1e-8, "Horizontal parallax");
                nearEnough(delta.y, s.apertureDisc.y * radius, 1e-8, "Vertical parallax");
                maximum = (std::max)(maximum, glm::length(delta));
            }
            check(maximum <= std::abs(radius) + 1e-8 && maximum >= std::abs(radius) * .95,
                  "Aperture rim coverage");
            if (z == lens.nearZ)
                nearRadius = maximum;
            else
                check(nearRadius > maximum, "Near parallax did not exceed far parallax");
        }
    }
    std::cout << "Worst focus drift " << worst << " px\n";
    check(worst < 1e-8, "Focus drift");
}

// A 4 mm wide vertical slat at 1 m obscures a strip of a circular pupil.
// Intersect rays through each source's projected pixel with the slat. Compare
// integrated visibility with the area left by the two circular segments.
void fence() {
    auto cfg = fixture();
    cfg.baseCamera = LensReferenceConfig{}.baseCamera;
    cfg.sampleCount = 16384;
    constexpr std::array<double, 3> depth{1.5, 2.5, 5};
    constexpr double slatHalfWidth = .002, pupil = .05 / (2 * 2);
    LinearHdrAccumulator hdr(3, 1);
    const auto seq = generateLensReferenceSequence(cfg);
    for (const auto& s : seq.samples) {
        const auto inverse = glm::inverse(s.viewProjection);
        std::array<glm::vec3, 3> rgb{};
        for (std::size_t k = 0; k < depth.size(); ++k) {
            const auto pixel =
                projectWorldToPixel(s.viewProjection, {0, 0, -depth[k]}, cfg.width, cfg.height);
            const auto p =
                inverse * glm::dvec4(2 * pixel.x / cfg.width - 1, 1 - 2 * pixel.y / cfg.height, 0, 1);
            const auto ray = glm::dvec3(p) / p.w - s.eye;
            const double x = s.eye.x - ray.x / ray.z;
            rgb[k] = glm::vec3(std::abs(x) > slatHalfWidth ? 16.f : 0.f);
        }
        hdr.accumulate(rgb, s.weight);
    }
    const auto light = hdr.resolve();
    for (std::size_t k = 0; k < depth.size(); ++k) {
        const double a = slatHalfWidth / (pupil * (1 - 1 / depth[k]));
        const double visible = 2 * (std::acos(a) - a * std::sqrt(1 - a * a)) / std::numbers::pi;
        std::cout << "Slat source " << depth[k] << " m, visible " << light[k].r / 16 << " vs " << visible
                  << '\n';
        nearEnough(light[k].r / 16, visible, .002, "Occluded point visibility");
    }
}

void samplingAndSweep() {
    auto cfg = fixture();
    cfg.sampleCount = 256;
    const auto seq = generateLensReferenceSequence(cfg);
    const auto repeat = generateLensReferenceSequence(cfg);
    double x = 0, y = 0, r2 = 0, total = 0;
    unsigned quadrants[4]{}, inner = 0;
    for (unsigned i = 0; i < cfg.sampleCount; ++i) {
        const auto& s = seq.samples.at(i);
        const auto& b = repeat.samples.at(i);
        check(s.apertureDisc == b.apertureDisc && s.timestampSeconds == b.timestampSeconds &&
                  s.viewProjection == b.viewProjection,
              "Sequence changed on replay");
        const auto p = s.apertureDisc;
        const auto r = glm::dot(p, p);
        check(r <= 1 + 1e-12, "Sample outside aperture");
        x += p.x;
        y += p.y;
        r2 += r;
        total += s.weight;
        ++quadrants[(p.x >= 0 ? 0 : 1) + (p.y >= 0 ? 0 : 2)];
        if (r < .5)
            ++inner;
    }
    nearEnough(x / cfg.sampleCount, 0, .03, "Biased x");
    nearEnough(y / cfg.sampleCount, 0, .03, "Biased y");
    nearEnough(r2 / cfg.sampleCount, .5, .03, "Biased radius");
    nearEnough(total, 1, 1e-12, "Weights");
    for (unsigned n : quadrants)
        check(n >= 56 && n <= 72, "Biased quadrants");
    check(inner >= 116 && inner <= 140, "Biased rings");

    std::array<glm::dmat4, 4> shots;
    for (unsigned i = 0; i < 8; ++i) {
        const unsigned k = i < 4 ? i : 7 - i;
        cfg.focusDistanceMeters = float(1u << k);
        const auto vp = generateLensReferenceSequence(cfg).samples.at(33).viewProjection;
        if (i < 4)
            shots[k] = vp;
        else
            check(shots[k] == vp, "Focus reversal changed the projection");
    }
}

void pinholeAndJitter() {
    auto cfg = fixture();
    cfg.fNumber = 0;
    const auto pin = generateLensReferenceSequence(cfg);
    check(pin.apertureRadiusMeters == 0, "Pinhole radius");
    const auto nominal = glm::perspectiveRH_ZO<double>(pin.effectiveFovYRad, double(cfg.width) / cfg.height,
                                                       cfg.baseCamera.nearClip, cfg.baseCamera.farClip);
    cfg.subpixelJitter = true;
    const auto jitter = generateLensReferenceSequence(cfg);
    for (unsigned i = 0; i < cfg.sampleCount; ++i) {
        const auto& p = pin.samples[i];
        const auto& j = jitter.samples[i];
        check(p.eye == glm::dvec3(cfg.baseCamera.eye) && p.apertureOffsetMeters == glm::dvec2(0) &&
                  p.apertureDisc == glm::dvec2(0),
              "Pinhole moved");
        check(p.viewProjection == pin.samples[0].viewProjection, "Pinhole parallax");
        for (int col = 0; col < 4; ++col)
            for (int row = 0; row < 4; ++row)
                nearEnough(p.projection[col][row], nominal[col][row], 1e-12, "Pinhole projection");
        check(j.eye == p.eye && glm::all(glm::lessThan(glm::abs(j.subpixelJitterPx), glm::dvec2(.5))),
              "Invalid jitter");
        const auto pixel = [&](const auto& s) {
            return projectWorldToPixel(s.viewProjection, {0, 0, -1}, cfg.width, cfg.height);
        };
        const auto shift = pixel(j) - pixel(p);
        nearEnough(shift.x, -j.subpixelJitterPx.x, 1e-9, "X jitter sign");
        nearEnough(shift.y, j.subpixelJitterPx.y, 1e-9, "Y jitter sign");
    }
    check(jitter.samples[0].subpixelJitterPx != glm::dvec2(0), "Missing jitter");
}

void shutter() {
    auto cfg = fixture();
    cfg.sampleCount = 32;
    cfg.fNumber = 0;
    constexpr double t0 = 2.5, dt = 1. / 24;
    for (auto align : {ShutterAlignment::start, ShutterAlignment::center, ShutterAlignment::end}) {
        for (double angle : {0., 180., 360.}) {
            cfg.shutter = {t0, dt, angle, align};
            const auto seq = generateLensReferenceSequence(cfg);
            const double duration = dt * angle / 360;
            const double open = t0 - duration * (align == ShutterAlignment::center ? .5
                                                 : align == ShutterAlignment::end  ? 1.
                                                                                   : 0.);
            nearEnough(seq.shutterOpenSeconds, open, 1e-12, "Shutter open");
            nearEnough(seq.shutterCloseSeconds, open + duration, 1e-12, "Shutter close");
            nearEnough(seq.shutterDurationSeconds, duration, 1e-12, "Shutter duration");
            for (unsigned k = 0; k < cfg.sampleCount; ++k)
                nearEnough(seq.samples[k].timestampSeconds, open + (k + .5) * duration / cfg.sampleCount,
                           1e-12, "Shutter stratum");
        }
    }
    // Camera travels at 1 m/s and subject at 3 m/s. Both use the same shutter.
    cfg.shutter = {t0, .25, 360, ShutterAlignment::center};
    auto cameraAt = [](double t) {
        auto camera = LensReferenceConfig{}.baseCamera;
        camera.eye.x = float(t - t0);
        return camera;
    };
    const auto seq = generateLensReferenceSequence(cfg, cameraAt);
    double mean = 0;
    for (const auto& s : seq.samples) {
        const double t = s.timestampSeconds - t0;
        const auto pixel = projectWorldToPixel(s.viewProjection, {3 * t, 0, -2.5}, cfg.width, cfg.height);
        const double expected = cfg.width * .5 + cfg.height * .05 * (2 * t) / (.024 * (2.5 - .05));
        nearEnough(pixel.x, expected, 1e-9, "Moving camera parallax");
        mean += pixel.x * s.weight;
    }
    nearEnough(mean, cfg.width * .5, 1e-9, "Moving exposure centroid");
    cfg.sampleCount = 1;
    check(generateLensReferenceSequence(cfg).samples[0].timestampSeconds == t0,
          "Single sample shutter midpoint");
}

void accumulation() {
    auto cfg = fixture();
    nearEnough(generateLensReferenceSequence(cfg).linearExposureGain, std::sqrt(2.), 1e-6, "Manual exposure");
    LinearHdrAccumulator acc(2, 1);
    std::array<glm::vec3, 2> image{glm::vec3(10), glm::vec3(0)};
    acc.accumulate(image, .25);
    std::swap(image[0], image[1]);
    acc.accumulate(image, .75);
    const auto result = acc.resolve();
    check(result[0].r == 2.5 && result[1].r == 7.5, "Clamped or unweighted HDR");
    reject([&] { acc.accumulate(std::span(image).first(1)); });
    reject([&] { acc.accumulate(image, 0); });
    image[1].r = std::numeric_limits<float>::quiet_NaN();
    reject([&] { acc.accumulate(image); });
    check(acc.resolve() == result && acc.sampleCount() == 2 && acc.totalWeight() == 1,
          "Rejected frame changed the sum");
    acc.reset();
    check(acc.sampleCount() == 0 && acc.totalWeight() == 0, "Reset failed");
    image[1].r = 10;
    const double huge = (std::numeric_limits<double>::max)();
    acc.accumulate(image, huge);
    reject([&] { acc.accumulate(image, huge); });
    check(acc.resolve()[1].r == 10 && acc.sampleCount() == 1, "Extreme weights corrupted the result");
}

void invalid() {
    constexpr float nan = std::numeric_limits<float>::quiet_NaN(),
                    inf = std::numeric_limits<float>::infinity();
    auto invalidConfig = [](auto change) {
        auto c = fixture();
        change(c);
        reject([&] { (void)generateLensReferenceSequence(c); });
    };
    invalidConfig([](auto& c) { c.width = 0; });
    invalidConfig([](auto& c) { c.height = 0; });
    invalidConfig([](auto& c) { c.sampleCount = 0; });
    invalidConfig([](auto& c) { c.optics.focalMm = 0; });
    invalidConfig([](auto& c) { c.optics.sensorHeightMm = -24; });
    invalidConfig([&](auto& c) { c.optics.exposureEV = nan; });
    invalidConfig([](auto& c) { c.baseCamera.forward = {0, 0, -2}; });
    invalidConfig([](auto& c) { c.baseCamera.forward = c.baseCamera.up; });
    invalidConfig([](auto& c) { c.baseCamera.nearClip = 0; });
    invalidConfig([](auto& c) { c.baseCamera.farClip = c.baseCamera.nearClip; });
    invalidConfig([&](auto& c) { c.shutter.frameTimeSeconds = nan; });
    invalidConfig([](auto& c) { c.shutter.frameDurationSeconds = -.01; });
    invalidConfig([](auto& c) { c.shutter.frameTimeSeconds = 1e20; });
    invalidConfig([](auto& c) { c.shutter = {1e308, 1e308, 360, ShutterAlignment::start}; });
    invalidConfig([](auto& c) { c.shutter.alignment = static_cast<ShutterAlignment>(99); });
    for (float n : {-1.f, nan, inf, -inf})
        invalidConfig([&](auto& c) { c.fNumber = n; });
    for (float d : {0.f, -2.f, .05f, .049f, nan, inf})
        invalidConfig([&](auto& c) { c.focusDistanceMeters = d; });
    for (float a : {-1.f, 360.1f, nan, inf})
        invalidConfig([&](auto& c) { c.shutter.shutterAngleDeg = a; });
    reject([] { (void)signedCircleOfConfusionRadiusPx({}, 2, 2, 0, 941); });
    reject([] { (void)signedCircleOfConfusionRadiusPx({}, 2, 2, 1, 0); });
    reject([] { (void)lowDiscrepancyDiscSample(0); });
    reject([] { (void)LinearHdrAccumulator(0, 4); });
    reject([] { (void)LinearHdrAccumulator(UINT32_MAX, UINT32_MAX); });
    reject([&] { (void)projectWorldToPixel(glm::dmat4(1), {nan, 0, 0}, 1, 1); });
}
} // namespace

int main() {
    try {
        signedRadius();
        parallax();
        fence();
        samplingAndSweep();
        pinholeAndJitter();
        shutter();
        accumulation();
        invalid();
        std::cout << "lens-reference-tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << "lens-reference-tests failed: " << e.what() << '\n';
        return 1;
    }
}
