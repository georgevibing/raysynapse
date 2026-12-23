// CPU references for the output pass: histogram metering, adaptation, the
// HDR tone curve and the scRGB encoding. The scalar functions come from the
// shader sources. Double-precision references decide each tolerance.
#include "output.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace outputMath {
using std::abs;
using std::clamp;
using std::exp;
using std::exp2;
using std::log2;
using std::max;
using std::min;
using std::pow;
using uint = unsigned;
#include "shaders/output.slang"
} // namespace outputMath

using namespace engine::gpu;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "output: FAILED %s\n", what.c_str());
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

// Exact trimmed mean of log2 luminance over the [low, high] share of the
// voting pixels, as EV100 with K = 12.5 and S = 100.
double referenceEv(std::vector<double> luminance, double low, double high) {
    std::erase_if(luminance, [](double l) { return !(l > std::exp2(detail::meterFloor)); });
    std::sort(luminance.begin(), luminance.end());
    const double n = double(luminance.size()), lo = n * low, hi = n * high;
    double sum = 0, kept = 0;
    for (size_t i = 0; i < luminance.size(); ++i) {
        const double taken = std::max(0., std::min(double(i) + 1, hi) - std::max(double(i), lo));
        sum += taken * std::log2(luminance[i]);
        kept += taken;
    }
    return sum / kept + std::log2(100. / 12.5);
}

// The shader's histogram and trimmed mean, step for step in float.
float meteredEv(const std::vector<double>& luminance, float low, float high) {
    std::vector<unsigned> counts(detail::outputBins), fractions(detail::outputBins);
    for (const double l : luminance) {
        const float position = outputMath::meterPosition(float(l));
        if (position < 0)
            continue;
        const auto bin = unsigned(position);
        ++counts[bin];
        fractions[bin] += unsigned((position - float(bin)) * outputMath::FRACTION_SCALE + .5f);
    }
    float total = 0;
    for (const auto c : counts)
        total += float(c);
    const float lo = total * low, hi = total * high;
    float before = 0, kept = 0, sum = 0;
    for (unsigned i = 0; i < detail::outputBins; ++i) {
        const float count = float(counts[i]);
        if (count == 0)
            continue;
        const float taken = std::max(0.f, std::min(before + count, hi) - std::max(before, lo));
        before += count;
        if (taken > 0) {
            const float inside = float(fractions[i]) / (outputMath::FRACTION_SCALE * count);
            sum += taken * (detail::meterFloor + (float(i) + inside) * (detail::meterSpan / float(detail::outputBins)));
            kept += taken;
        }
    }
    return sum / kept + 3.f;
}

void metering() {
    // A uniform card meters to its own EV100 at any level the bins cover.
    for (const double l : {.001, .05, 1., 18., 2000., 50000.}) {
        const std::vector<double> card(4096, l);
        const double exact = referenceEv(card, .1, .9);
        expect(std::abs(exact - std::log2(l * 8)) < 1e-9, "reference EV100 of a card");
        expect(std::abs(meteredEv(card, .1f, .9f) - exact) < .01, "card meters within 0.01 EV at " + std::to_string(l));
    }
    // A spread of luminances: the histogram tracks the exact trimmed mean.
    std::vector<double> spread;
    unsigned seed = 7;
    for (int i = 0; i < 20000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        spread.push_back(std::exp2(-4 + 12 * double(seed >> 8) / double(1u << 24)));
    }
    for (const auto [low, high] : {std::pair{.1f, .9f}, {0.f, 1.f}, {.5f, .95f}})
        expect(std::abs(meteredEv(spread, low, high) - referenceEv(spread, low, high)) < .05,
               "spread meters within 0.05 EV");
    // 95% black with a small bright emitter. Black is below the floor and does
    // not vote. The emitter is trimmed by the high percentile.
    std::vector<double> scene(20000, 0.);
    for (int i = 0; i < 900; ++i)
        scene[i] = 5;
    for (int i = 900; i < 1000; ++i)
        scene[i] = 1e5;
    const auto withEmitter = meteredEv(scene, .1f, .9f);
    std::vector<double> plain(20000, 0.);
    std::fill(plain.begin(), plain.begin() + 1000, 5.);
    const auto without = meteredEv(plain, .1f, .9f);
    expect(std::abs(withEmitter - without) < .5f, "an emitter in 0.5% of pixels moves the card less than 0.5 EV");
    expect(std::abs(without - std::log2(40.)) < .01, "black pixels do not vote");
    // Log-average for comparison: the emitter drags it far brighter.
    double logSum = 0;
    for (int i = 0; i < 1000; ++i)
        logSum += std::log2(scene[i]);
    expect(logSum / 1000 + 3 - std::log2(40.) > 1, "a plain log average follows the emitter");
}

void adaptation() {
    // After one time constant the output covers 1 - 1/e of the step at any frame rate.
    for (const double hz : {30., 60., 120.})
        for (const auto [rate, step] : {std::pair{3.f, 4.f}, {1.f, -4.f}}) {
            const float seconds = float(1 / hz);
            float ev = 0;
            const int frames = int(std::lround(hz / rate));
            for (int i = 0; i < frames; ++i)
                ev = outputMath::adaptStep(ev, step, seconds, 3, 1);
            const double covered = ev / step, expected = 1 - std::exp(-1.);
            expect(std::abs(covered - expected) / expected < .02,
                   "63% at the time constant at " + std::to_string(int(hz)) + " Hz");
            for (int i = 0; i < 20 * frames; ++i)
                ev = outputMath::adaptStep(ev, step, seconds, 3, 1);
            expect(std::abs(ev - step) < 1e-3 && std::abs(ev) <= std::abs(step) + 1e-6, "converges without overshoot");
        }
    expect(outputMath::adaptStep(2, 5, 0, 3, 1) == 2, "zero seconds holds");
    expect(std::abs(outputMath::adaptStep(0, 1, 1e6f, 3, 1) - 1) < 1e-6, "a long frame reaches the target");
    for (const double ev : {-6., 0., 3.5, 18.})
        expect(std::abs(detail::evOf(detail::gainOf(ev)) - ev) < 1e-12, "gain and EV100 round trip");
    // A card metered at EV100 E and shown at gain(E) lands on 1 / 9.6 linear.
    expect(std::abs(5 * detail::gainOf(std::log2(5 * 8.)) - 1 / 9.6) < 1e-12, "a metered card lands at 1 / 9.6");
}

void curve() {
    for (const float filmic : {0.f, 1.f})
        for (const float contrast : {1.f, 1.1f}) {
            // Headroom 1 is the SDR curve.
            for (float x = 0; x < 20; x += .01f) {
                const float sdr = filmic > .5f ? x * outputMath::shoulderGain(x) : x / (1 + x);
                expect(std::abs(outputMath::outputGrey(x, filmic, contrast, 1) -
                                outputMath::contrastLuma(std::min(sdr, 1.f), contrast)) < 1e-6,
                       "headroom 1 is the SDR curve");
            }
            for (const float headroom : {1.f, 2.f, 1000 / 203.f, 10000 / 203.f}) {
                float last = -1;
                for (float x = 0; x < 2000; x = x * 1.01f + .001f) {
                    const float y = outputMath::outputGrey(x, filmic, contrast, headroom);
                    expect(y >= last - 1e-6f, "grey never reverses");
                    expect(y <= headroom + 1e-5f, "grey stays below the peak");
                    // More headroom never shows a grey darker.
                    expect(outputMath::outputGrey(x, filmic, contrast, headroom * 1.5f) >= y - 1e-5f,
                           "more headroom is never darker");
                    last = y;
                }
                expect(last > headroom * .95f, "the curve approaches the peak");
            }
        }
    // A metered card keeps its SDR value within 1% at a 1000-nit peak.
    for (const float filmic : {0.f, 1.f}) {
        const float card = 1 / 9.6f, sdr = outputMath::outputGrey(card, filmic, 1, 1);
        expect(std::abs(outputMath::outputGrey(card, filmic, 1, 1000 / 203.f) / sdr - 1) < .01,
               "a metered card keeps its SDR level");
    }
    // Paper white in scRGB (display value 1 times paperWhite / 80) is measured on the GPU:
    // kit-check --exposure reads the HDR captures back to one FP16 code.
    // Extended sRGB: 0.5 encodes to about 0.735 and 1 to 1. Values above 1 grow.
    expect(std::abs(outputMath::srgbEncode(1) - 1) < 1e-6f && std::abs(outputMath::srgbEncode(.5f) - .7354f) < 1e-3f,
           "sRGB encoding");
    expect(outputMath::srgbEncode(4) > outputMath::srgbEncode(2), "extended sRGB grows above 1");
    for (float x = 0; x < 8; x += .05f)
        expect(std::abs(outputMath::srgbDecode(outputMath::srgbEncode(x)) - x) < 1e-4f * std::max(1.f, x),
               "sRGB round trip");
}

void tracking() {
    using Reading = ExposureReading;
    constexpr auto lag = detail::OutputTrack::latency;
    {
        detail::OutputTrack track(3);
        // Manual views always store the host exposure, whatever readings exist.
        expect(track.begin(1, .5f, true, false) == .5f, "manual frame uses the host exposure");
        expect(track.historyScale(1, .5f) == 1, "no history scale before a frame");
        track.read(1, track.generation(1), {0, .1f, 0, 1});
        expect(track.begin(1, .5f, false, false) == .5f, "manual ignores readings");
    }
    {
        // Automatic: frame n stores the reading of frame n - latency, so the stored values
        // do not depend on when readings arrive.
        detail::OutputTrack early(3), late(3);
        std::vector<float> a, b;
        for (std::uint64_t n = 1; n <= 12; ++n) {
            const auto reading = [&](std::uint64_t f) { return Reading{0, 1.f / float(f + 1), 0, f}; };
            a.push_back(early.begin(1, 1, n == 1, true));
            early.read(1, early.generation(1), reading(n)); // Arrives at once.
            b.push_back(late.begin(1, 1, n == 1, true));
            if (n > 2)
                late.read(1, late.generation(1), reading(n - 2)); // Arrives two frames late.
        }
        expect(a == b, "pre-exposure does not depend on reading arrival within the latency");
        for (std::uint64_t n = 1; n <= 12; ++n)
            expect(a[n - 1] == (n <= lag ? 1.f : 1.f / float(n - lag + 1)), "frame n stores the reading of n - latency");
    }
    {
        detail::OutputTrack track(3);
        for (int n = 0; n < 6; ++n)
            (void)track.begin(1, 1, n == 0, true);
        track.read(1, track.generation(1), {0, .25f, 0, 2});
        expect(track.begin(1, 1, false, true) == .25f, "a missing reading falls back to the newest older one");
        (void)track.begin(1, 1, true, true); // Frame 8 cuts.
        for (int n = 0; n < 3; ++n)
            expect(track.begin(1, .5f, false, true) == .5f, "readings before a cut are ignored");
        track.read(1, track.generation(1), {0, .2f, 0, 8});
        expect(track.begin(1, .5f, false, true) == .2f, "the reading of the cut frame is used");
        track.read(1, track.generation(1), {0, .3f, 0, 99});
        expect(track.latest(1)->gain == .2f, "a reading of a frame not drawn yet is dropped");
    }
    {
        // History scale follows every frame, also frames drawn without the output pass.
        detail::OutputTrack track(3);
        (void)track.historyScale(0, .1f);   // Automatic frame at .1.
        (void)track.historyScale(0, .4f);   // Manual SDR frame at .4, no output pass.
        expect(track.historyScale(0, .4f) == 1, "switching on HDR in manual keeps the history scale at 1");
    }
    {
        // A slot given to another view drops readings still on their way.
        detail::OutputTrack track(3);
        const auto old = track.generation(2);
        for (int n = 0; n < 40; ++n)
            (void)track.begin(2, 1, n == 0, true);
        track.forget(2);
        expect(track.generation(2) != old, "forget starts a new generation");
        (void)track.begin(2, 1, true, true);
        track.read(2, old, {9, .001f, 9, 1});
        expect(!track.latest(2), "a reading of the replaced view is dropped");
        track.read(2, track.generation(2), {-3, 16, -3, 1});
        expect(track.latest(2) && track.latest(2)->metered == -3, "a reading of the new view is kept");
    }
    float state[8]{1.5f, .25f, 1.f, 1.f, 0, 0, 0, 0};
    const unsigned frame = 77;
    std::memcpy(state + 4, &frame, 4);
    const auto r = detail::parseReading(state);
    expect(r.ev100 == 1.5f && r.gain == .25f && r.metered == 1 && r.frame == 77, "parse a GPU reading");

    Exposure e{.mode = ExposureMode::automatic, .compensation = 1, .seconds = .02f};
    const auto f = detail::outputFrame(e, {{1, 0, 1.05f, 1.1f}, true}, .25f, true, 2, 640, 360, true, 4.9f, 2.5f, 9);
    expect(f.exposure == glm::vec4(.25f, 1, 1, .02f) && f.adapt.z == 1 && std::abs(f.adapt.w - float(detail::evOf(.25))) < 1e-5f,
           "frame exposure fields");
    expect(f.display == glm::vec4(1, 4.9f, 2.5f, 1) && f.view == glm::uvec4(2, 640, 360, 0) && f.frame.x == 9,
           "frame display and view fields");
    expect(f.frame.w == 0 && detail::outputFrame(e, {}, 1, false, 0, 64, 64, false, 1, 1, 1, true).frame.w == 1,
           "the alpha of a history is a depth");
}

// The sharpened middle pixel of a plus of five values from 0 to 1.
float sharpenPlus(float middle, const std::array<float, 4>& around, float strength) {
    const float sum = around[0] + around[1] + around[2] + around[3];
    const float low = std::min(middle, *std::ranges::min_element(around)), high = std::max(middle, *std::ranges::max_element(around));
    const float noise = high > low ? std::abs(sum / 4 - middle) / (high - low) : 0;
    return outputMath::sharpenMix(middle, sum, outputMath::sharpenWeight(outputMath::sharpenLimit(low, high), noise, strength));
}
void sharpening() {
    unsigned seed = 3;
    const auto chance = [&] { return float((seed = seed * 1664525u + 1013904223u) >> 8) / 16777216.f; };
    float lowest = 1, highest = 0, least = 1;
    for (int i = 0; i < 200000; ++i) {
        // Values crowd toward black and white, where a filter would leave the range first.
        const auto value = [&] { const float v = chance(); return i % 3 ? v : v < .5f ? 2 * v * v * v * v : 1 - 2 * (1 - v) * (1 - v) * (1 - v) * (1 - v); };
        const std::array around{value(), value(), value(), value()};
        const float middle = value(), out = sharpenPlus(middle, around, 1);
        const float mean = (around[0] + around[1] + around[2] + around[3]) / 4;
        lowest = std::min(lowest, out), highest = std::max(highest, out);
        // The pixel moves away from its neighbours, never toward them.
        least = std::min(least, (out - middle) * (middle > mean ? 1.f : -1.f));
        expect(sharpenPlus(middle, around, 0) == middle, "strength 0 keeps the pixel");
        if (failures)
            return;
    }
    expect(lowest > -1e-5f && highest < 1 + 1e-5f, "sharpening stays within 0 to 1: " + std::to_string(lowest) + " to " + std::to_string(highest));
    expect(least > -1e-6f, "sharpening never blurs");
    for (const float v : {0.f, .25f, .7f, 1.f})
        expect(std::abs(sharpenPlus(v, {v, v, v, v}, 1) - v) < 1e-6f, "a flat area stays");
    // A soft edge gains contrast in proportion to the strength.
    const float soft = sharpenPlus(.6f, {.6f, .6f, .6f, .4f}, .5f) - .6f, full = sharpenPlus(.6f, {.6f, .6f, .6f, .4f}, 1) - .6f;
    expect(soft > .005f && full > 1.8f * soft && full < .12f, "strength scales the edge: " + std::to_string(soft) + " and " + std::to_string(full));
    const auto f = detail::outputFrame({}, {{1, 0, 1, 1}, true, 0, .4f}, 1, false, 0, 64, 64, false, 1, 1, 1);
    expect(f.frame.z == std::bit_cast<unsigned>(.4f) && f.frame.y == 0, "frame sharpening field");
}

void validation() {
    detail::validateExposure({});
    detail::validateOutput({});
    rejects([] { detail::validateExposure({.compensation = NAN}); }, "Exposure::compensation");
    rejects([] { detail::validateExposure({.minimum = 5, .maximum = 4}); }, "Exposure::minimum");
    rejects([] { detail::validateExposure({.brighter = 0}); }, "Exposure::brighter");
    rejects([] { detail::validateExposure({.low = .5f, .high = .5f}); }, "Exposure::low");
    rejects([] { detail::validateExposure({.seconds = -1}); }, "Exposure::seconds");
    rejects([] { detail::validateExposure({.mode = ExposureMode(7)}); }, "Exposure::mode");
    rejects([] { detail::validateOutput({.paperWhite = 20}); }, "Output::paperWhite");
    rejects([] { detail::validateOutput({.peak = 100}); }, "Output::peak");
    rejects([] { detail::validateOutput({.hdr = Hdr(9)}); }, "Output::hdr");
}
} // namespace

int main() {
    metering();
    adaptation();
    curve();
    tracking();
    sharpening();
    validation();
    if (failures) {
        std::fprintf(stderr, "output: %d failures\n", failures);
        return 1;
    }
    std::puts("output: metering, adaptation, tone curve, encoding, tracking, sharpening and validation passed");
    return 0;
}
