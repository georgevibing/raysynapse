// Offline static-camera lens sample manifest generator built on lens-reference.hpp.
// Portable C++23 + GLM. Writes precision-stable JSON to stdout (no file writes).

#include "lens-reference.hpp"
#include <charconv>
#include <cmath>
#include <exception>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace model_viewer;

constexpr unsigned kMaxEdgePx = 8192u, kMaxSamples = 4096u;

unsigned parseUint(std::string_view s, const char* name, unsigned hi) {
    unsigned v = 0;
    const auto [p, ec] = s.empty() ? std::from_chars_result{nullptr, std::errc::invalid_argument}
                                   : std::from_chars(s.data(), s.data() + s.size(), v, 10);
    if (ec != std::errc{} || p != s.data() + s.size() || v < 1u || v > hi)
        throw std::invalid_argument(std::string(name) + " must be an integer in [1, " + std::to_string(hi) + "]");
    return v;
}

template <typename T>
T parseReal(std::string_view s, const char* name) {
    T v{};
    const auto [p, ec] = s.empty() ? std::from_chars_result{nullptr, std::errc::invalid_argument}
                                   : std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size() || !std::isfinite(v))
        throw std::invalid_argument(std::string("invalid finite number for ") + name);
    return v;
}

bool parseJitter(std::string_view s) {
    if (s == "0" || s == "1")
        return s == "1";
    throw std::invalid_argument("jitter must be 0 or 1");
}

glm::vec3 parseVec3(std::string_view s, const char* name) {
    const std::size_t c1 = s.find(',');
    const std::size_t c2 = (c1 == std::string_view::npos) ? std::string_view::npos : s.find(',', c1 + 1);
    if (c2 == std::string_view::npos || s.find(',', c2 + 1) != std::string_view::npos)
        throw std::invalid_argument(std::string(name) + " must be x,y,z");
    return {parseReal<float>(s.substr(0, c1), name), parseReal<float>(s.substr(c1 + 1, c2 - c1 - 1), name),
            parseReal<float>(s.substr(c2 + 1), name)};
}

double clean(double v) {
    if (!std::isfinite(v))
        throw std::runtime_error("non-finite output value");
    return v == 0.0 ? 0.0 : v;
}

void writeVec2(std::ostream& os, const glm::dvec2& v) { os << '[' << clean(v.x) << ", " << clean(v.y) << ']'; }
void writeVec3(std::ostream& os, const glm::dvec3& v) {
    os << '[' << clean(v.x) << ", " << clean(v.y) << ", " << clean(v.z) << ']';
}

std::string formatManifest(const LensReferenceConfig& cfg, const LensReferenceSequence& seq) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(17);
    os << "{\n"
       << "  \"width\": " << cfg.width << ",\n"
       << "  \"height\": " << cfg.height << ",\n"
       << "  \"sampleCount\": " << cfg.sampleCount << ",\n"
       << "  \"effectiveFovYRad\": " << clean(seq.effectiveFovYRad) << ",\n"
       << "  \"apertureRadiusMeters\": " << clean(seq.apertureRadiusMeters) << ",\n"
       << "  \"manualExposureGain\": " << clean(seq.linearExposureGain) << ",\n"
       << "  \"shutterOpenSeconds\": " << clean(seq.shutterOpenSeconds) << ",\n"
       << "  \"shutterCloseSeconds\": " << clean(seq.shutterCloseSeconds) << ",\n"
       << "  \"conventions\": {\"handedness\": \"RH\", \"depthRange\": \"[0,1]\", "
          "\"units\": \"meters,radians,seconds,px,ndc\", "
          "\"ndcShift\": \"(-P[2][0],-P[2][1]); P=T(shift.x,shift.y,0)*perspectiveRH_ZO(effectiveFovYRad,width/height,near,far)\"},\n"
       << "  \"samples\": [\n";
    for (std::size_t i = 0; i < seq.samples.size(); ++i) {
        const auto& s = seq.samples[i];
        os << "    {\"eyeMeters\": ";
        writeVec3(os, s.eye);
        os << ", \"forward\": ";
        writeVec3(os, {-s.view[0][2], -s.view[1][2], -s.view[2][2]});
        os << ", \"timeSeconds\": " << clean(s.timestampSeconds) << ", \"weight\": " << clean(s.weight)
           << ", \"ndcShift\": ";
        writeVec2(os, {-s.projection[2][0], -s.projection[2][1]});
        os << ", \"apertureOffsetMeters\": ";
        writeVec2(os, s.apertureOffsetMeters);
        os << ", \"subpixelJitterPx\": ";
        writeVec2(os, s.subpixelJitterPx);
        os << '}' << (i + 1u < seq.samples.size() ? ",\n" : "\n");
    }
    os << "  ]\n}\n";
    return os.str();
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && (std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "-h")) {
            std::cout << "Usage: lens-sequence <width> <height> <samples> <focalMm> <focusMeters> <fNumber>\n"
                         "                     <jitter:0|1> <shutterAngleDeg> <eye:x,y,z> <forward:x,y,z>\n"
                         "                     [sensorHeightMm] [manualEV]\n";
            return 0;
        }
        if (argc < 11 || argc > 13)
            throw std::invalid_argument("expected 10 to 12 positional arguments (use --help)");

        LensReferenceConfig cfg{};
        cfg.width = parseUint(argv[1], "width", kMaxEdgePx);
        cfg.height = parseUint(argv[2], "height", kMaxEdgePx);
        cfg.sampleCount = parseUint(argv[3], "samples", kMaxSamples);
        cfg.optics.focalMm = parseReal<float>(argv[4], "focalMm");
        cfg.focusDistanceMeters = parseReal<float>(argv[5], "focusMeters");
        cfg.fNumber = parseReal<float>(argv[6], "fNumber");
        cfg.subpixelJitter = parseJitter(argv[7]);
        cfg.shutter = {0.0, 1.0 / 30.0, parseReal<double>(argv[8], "shutterAngleDeg"), ShutterAlignment::center};
        cfg.baseCamera.eye = parseVec3(argv[9], "eye");
        cfg.baseCamera.forward = parseVec3(argv[10], "forward");
        if (argc > 11)
            cfg.optics.sensorHeightMm = parseReal<float>(argv[11], "sensorHeightMm");
        if (argc > 12)
            cfg.optics.exposureEV = parseReal<float>(argv[12], "manualEV");

        const auto seq = generateLensReferenceSequence(cfg);
        const std::string json = formatManifest(cfg, seq);
        std::cout << json;
        return std::cout ? 0 : 1;
    } catch (const std::invalid_argument& e) {
        std::cerr << "lens-sequence: " << e.what() << '\n';
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "lens-sequence: " << e.what() << '\n';
        return 1;
    }
}
