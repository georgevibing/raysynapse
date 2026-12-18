#include "transport.hpp"
#include "../render/atmosphere.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
// Exercise the shader's scalar functions here. The hardware checks cover the
// vector operations, texture sampling, history buffers and display encoding.
namespace finishMath {
using std::abs;
using std::clamp;
using std::max;
using std::min;
using std::pow;
#include "shaders/display.slang"
} // namespace finishMath

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void rejects(auto operation) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid device input was accepted");
}

void bindings() {
    using namespace engine::render;
    Scene scene;
    scene.materials.resize(2);
    scene.textures.push_back({"ink", 1, 1, 1, Format::srgb8, {20, 40, 60, 255}});
    scene.materials.front().albedo = 0;
    const auto first = bindMaterials(scene);
    require(first[0] == MaterialMaps{0, 2, 1} && first[1] == MaterialMaps{1, 2, 1}, "Default map slots");
    require(bindMaterials(scene) == first && scene.textures.size() == 3, "A second upload grew the scene");
    const auto images = resolveTextures(scene, std::array{"flat", "ink"});
    require(images[0] == 2 && images[1] == 0, "Resolve named inputs in declaration order");
    rejects([&] { resolveTextures(scene, std::array{"missing"}); });
    scene.materials[1].albedo = 10;
    rejects([&] { bindMaterials(scene); });
}

void bends() {
    using namespace engine::render;
    const Bend field{.pivotScale = {.1f, .2f, .3f, .7f},
                     .reach = {2, -3, .4f, .12f},
                     .top = {.08f, -.04f, .03f, 0},
                     .bottom = {-.04f, .06f, 0, .02f},
                     .collar = .018f};
    Bend last = field;
    last.top.x = -.02f;
    auto job = BendProfile::pose(field, last, 129);
    job.inputBase = 4;
    job.outputBase = 1;
    require(job.priorTop == last.top && job.groups(133, 130) == 2, "Profile staging");
    require(BendProfile::pose(field, last, 1, true).priorTop == field.top &&
                BendProfile::pose(field, Bend{}, 1).priorTop == field.top,
            "Cut and refit discard history");
    rejects([&] { (void)job.groups(132, 130); });
    rejects([&] { (void)job.groups(133, 129); });
    rejects([&] { (void)BendProfile::pose(field, last, 0); });
    rejects([&] { (void)BendProfile::pose(field, last, 65535 * 128 + 1); });
    job.priorTop.x = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)job.groups(133, 130); });
}

void transport() {
    using namespace engine;
    gpu::Lighting light{.direction = {0, 3, 0}};
    gpu::Effects effects{.center = {.25f, 2, 1}, .extent = 4};
    const auto sun = gpu::lightView(light, effects);
    const auto center = sun.viewProjection * glm::vec4(effects.center, 1);
    require(glm::length(center - glm::vec4(0, 0, .5f, 1)) < .00001f, "Vertical light frustum");
    render::FramePacket<1> packet;
    packet.shadowVP[0] = sun.viewProjection;
    packet.view.sampling = render::Sampling::temporal;
    const auto pack = [&] { return gpu::detail::constants(packet, light, effects, 512, 2); };
    require(pack().temporal.x == 0 && pack().temporal.z < 0,
            "Reset excludes old history and defaults to RGB");
    effects.packedMotion = true;
    packet.view.reset = false;
    packet.view.sample = 23;
    require(pack().temporal == glm::vec4(effects.feedback, 23, 2, 0), "Temporal uniforms");
    packet.instances.resize(5);
    const auto legacy = effects;
    effects.firstPackedDraw = 3;
    require(pack().temporal.z == 3 && !effects.sharesHistory(legacy), "Packed suffix preserves RGBA prefix");
    rejects([&] { (void)effects.motionStart(UINT32_MAX, 5); });
    effects.firstPackedDraw = 1;
    rejects([&] { (void)pack(); });
    effects.firstPackedDraw = 5;
    rejects([&] { (void)pack(); });
    effects.firstPackedDraw = 2;
    effects.packedMotion = false;
    rejects([&] { (void)pack(); });
    effects = legacy;
    packet.view.sampling = render::Sampling::single;
    require(pack().temporal.x == 0, "Single sample excludes history");
    rejects([] { gpu::detail::validateQuality({.shadowResolution = 0}); });
    rejects([] { gpu::detail::validateQuality({.photometric = true, .separateCoverage = true}); });
    gpu::detail::validateQuality({.sceneSamples = 4, .photometric = true, .separateCoverage = true});
    rejects([&] { gpu::lightView(light, {.samples = 0}); });
    rejects([&] { gpu::lightView(light, {.samples = 65}); });
    rejects([&] { gpu::lightView(light, {.feedback = 1}); });
    rejects([&] { gpu::lightView(light, {.extent = 0}); });
    rejects([&] { gpu::lightView(light, {.bias = -1}); });
    rejects([&] { gpu::lightView(light, {.indirect = std::numeric_limits<float>::quiet_NaN()}); });
    light.exposure = .00001f;
    auto values = pack();
    gpu::detail::configurePhotometry(values, effects, true, true);
    require(values.ambientExposure == glm::vec4(0, 0, 0, 1) && values.reserved[0] == glm::vec4(1, 0, 0, 1) &&
                values.reserved[1].x == light.exposure &&
                glm::vec3(values.clear) == glm::vec3(light.clear) * light.exposure,
            "Environment substitutes ambient and gain is applied only once");
    require(values.reserved[3] == glm::vec4(0), "Stock depth and finite receiver volume");
    require(values.reserved[1].w == 1, "Default scene range");
    for (float peak : {1.e-6f, 500.f, 507.8125f, 508.f, 65000.f}) {
        auto bounded = effects;
        bounded.exposedPeak = peak;
        auto settings = pack();
        gpu::detail::configurePhotometry(settings, bounded, true, true);
        const float scale = settings.reserved[1].w;
        require(scale >= 1 && scale <= 65536 && std::has_single_bit(unsigned(scale)) &&
                    peak * scale <= 65000 && (scale == 65536 || peak * scale * 2 > 65000) &&
                    settings.clear == values.clear && bounded != effects,
                "Bounded scale must fit, preserve clear and invalidate history");
        bounded.measurement = gpu::Measurement::illuminance;
        settings = pack();
        gpu::detail::configurePhotometry(settings, bounded, false, false);
        require(settings.reserved[1].w == 1, "Lux uses the two-channel encoding");
    }
    for (unsigned flags = 0; flags < 4; ++flags) {
        auto mode = effects;
        mode.preciseShadowDepth = (flags & 1u) != 0;
        mode.extendSunReceivers = (flags & 2u) != 0;
        auto settings = pack();
        gpu::detail::configurePhotometry(settings, mode, true, true);
        require(settings.reserved[3] == glm::vec4(flags & 1u, flags >> 1u, 0, 0) &&
                    (mode == effects) == (flags == 0),
                "Independent shadow options must invalidate history");
    }
    effects.measurement = gpu::Measurement::illuminance;
    values = pack();
    gpu::detail::configurePhotometry(values, effects, false, false);
    require(values.clear == glm::vec4(0) && values.reserved[0] == glm::vec4(0, 1, 0, 0),
            "No background or stale light list in lux mode");
    render::Scene scene;
    scene.vertices.resize(4);
    scene.draws.resize(2);
    scene.deform.firstVertex = 1;
    rejects([&] { gpu::detail::SkinUpload invalid(scene); });
    scene.deform.firstDraw = 1;
    gpu::detail::SkinUpload upload(scene);
    require(upload.changed().empty(), "Initial pose is already resident");
    require(upload.bindPose().size() == 3, "Read a fixed bind range");
    ++scene.deform.revision;
    rejects([&] { upload.bindPose(); });
    require(upload.offset() == sizeof(render::Vertex) &&
                upload.changed().size() == 3 * sizeof(render::Vertex),
            "Pose byte range");
    upload.committed();
    require(upload.changed().empty(), "Pose submitted once");
    scene.draws.emplace_back();
    rejects([&] { (void)upload.changed(); });
    scene.draws.pop_back();
    scene.deform.firstDraw = 0;
    rejects([&] { upload.changed(); });
    scene.deform.firstDraw = 1;
    scene.vertices.resize(5);
    rejects([&] { upload.changed(); });
}

void opaqueRuns() {
    using namespace engine;
    // Sorted, culled IDs need not match their position in the visible list.
    static constexpr std::array ids{4u, 1u, 3u, 0u, 2u};
    std::array<render::Instance, 6> instances{};
    for (auto& instance : instances)
        instance.surface = glm::vec4(0);
    instances[1].surface.w = .2f;
    instances[3].surface.w = 1.f;
    instances[2].surface.w = .5f;
    const std::optional<unsigned> masked{1u};
    const auto check = [&](std::optional<unsigned> enabled, std::array<unsigned, 5> expected, size_t runCount,
                           const unsigned* joint = nullptr) {
        size_t cursor = 0, runs = 0;
        gpu::detail::drawOpaque(
            ids, instances, 0u, enabled,
            [&](auto run, unsigned state) {
                require(!run.empty() && run.data() == ids.data() + cursor &&
                            run.size() <= ids.size() - cursor,
                        "Runs must borrow adjacent input spans");
                for (size_t i = 0; i < run.size(); ++i)
                    require(expected[cursor++] == state, "Wrong scene pipeline for resolved cutoff");
                ++runs;
            },
            joint);
        require(cursor == ids.size() && runs == runCount, "Unexpected opaque run count");
    };
    check(std::nullopt, {0, 0, 0, 0, 0}, 1);
    check(masked, {0, 1, 1, 0, 1}, 4);
    constexpr unsigned joint = 2;
    check(masked, {2, 1, 1, 2, 1}, 4, &joint);
    check(std::nullopt, {2, 0, 0, 2, 0}, 4, &joint);
    // A live policy edit can remove and add masks without changing topology.
    instances[1].surface.w = 0;
    instances[0].surface.w = .01f;
    check(masked, {0, 0, 1, 1, 1}, 2);
    check(masked, {2, 2, 1, 1, 1}, 2, &joint);
    check(std::nullopt, {2, 2, 0, 0, 0}, 2, &joint);
    for (auto& instance : instances)
        instance.surface.w = .5f;
    check(masked, {1, 1, 1, 1, 1}, 1);
    for (auto id : ids)
        instances[id].surface.w = 0;
    check(masked, {0, 0, 0, 0, 0}, 1);
    gpu::detail::drawOpaque({}, instances, 0u, masked,
                            [](auto, unsigned) { require(false, "An empty pass must issue no draws"); });
}

void options() {
    using namespace engine;
    gpu::detail::validateQuality({.sceneSamples = 4, .photometric = true, .shadowPages = 224});
    gpu::detail::validateQuality({.sceneSamples = 4, .photometric = true, .sampleCutouts = true});
    gpu::detail::validateQuality({.photometric = true, .jointFiltering = true});
    gpu::detail::validateQuality(
        {.sceneSamples = 4, .photometric = true, .sampleCutouts = true, .jointFiltering = true});
    rejects([] { gpu::detail::validateQuality({.jointFiltering = true}); });
    rejects([] {
        gpu::detail::validateQuality(
            {.tracing = gpu::Tracing::automatic, .photometric = true, .jointFiltering = true});
    });
    rejects([] {
        gpu::detail::validateQuality({.photometric = true, .shadowPages = 1, .jointFiltering = true});
    });
    rejects([] { gpu::detail::validateQuality({.sampleCutouts = true}); });
    rejects([] { gpu::detail::validateQuality({.photometric = true, .sampleCutouts = true}); });
    rejects([] { gpu::detail::validateQuality({.sceneSamples = 4}); });
    rejects([] { gpu::detail::validateQuality({.sceneSamples = 2, .photometric = true}); });
    rejects([] { gpu::detail::validateQuality({.shadowPages = 1}); });
    require(!gpu::Quality{}.directionalRefinement, "Unexpected directional refinement default");
    rejects([] { gpu::detail::validateQuality({.photometric = true, .directionalRefinement = true}); });
    gpu::detail::validateQuality({.photometric = true, .shadowPages = 1, .directionalRefinement = true});
    render::shadows::Options pages;
    pages.directional = true;
    pages.cascades = 1;
    gpu::detail::validatePages(1, 256, false, pages);
    gpu::detail::validatePages(1, 256, true, pages);
    pages.refineDirectional = true;
    rejects([&] { gpu::detail::validatePages(1, 256, false, pages); });
    gpu::detail::validatePages(1, 256, true, pages);
    pages.directional = false;
    rejects([&] { gpu::detail::validatePages(1, 256, false, pages); });
    pages.divisions = 3;
    rejects([&] { gpu::detail::validatePages(1, 256, true, pages); });
    rejects([] { gpu::detail::validateQuality({.photometric = true, .shadowPages = 225}); });
    rejects([] { gpu::detail::validateQuality({.photometric = true, .shadowPages = 57, .pageSize = 512}); });
    rejects([] {
        gpu::detail::validateQuality(
            {.tracing = gpu::Tracing::automatic, .photometric = true, .shadowPages = 1});
    });
    const render::atmosphere::Atlas empty{};
    rejects([&] {
        gpu::detail::validateQuality({.photometric = true, .atmosphere = &empty, .jointFiltering = true});
    });
    rejects([&] { gpu::detail::validateQuality({.atmosphere = &empty}); });
    rejects([&] { gpu::detail::validateQuality({.photometric = true, .atmosphere = &empty}); });
    gpu::detail::Constants f{};
    f.reserved[2].x = 1;
    f.eyeTime.y = 31.25f;
    gpu::detail::configureAtmosphere(f, {.seaLevel = -10, .atmosphereSteps = 16});
    require(f.reserved[2] == glm::vec4(1, 1, 41.25f, 16), "Keep shadow pages and relative sky height");
    f.clear = {.125f, .25f, .5f, 1};
    f.ambientExposure = {1, 2, 3, 16};
    gpu::detail::configurePhotometry(f, {.measurement = gpu::Measurement::exposed}, true, true);
    require(f.ambientExposure == glm::vec4(0, 0, 0, 1) && f.clear == glm::vec4(2, 4, 8, 1) &&
                f.reserved[1].x == 16 && f.reserved[0] == glm::vec4(1, 2, 0, 1),
            "Expose exactly once");
    const render::Perspective c{{0, 0, 3}, {0, 0, -1}, .9f, 1.5f, .01f, 50.f};
    f.vp = c.projection() * c.view();
    const auto previous = f.vp;
    const auto point = [&](float distance) { return glm::vec4(c.eye + c.forward * distance, 1.f); };
    const auto depth = [&](float distance) {
        const auto p = f.vp * point(distance);
        return p.z / p.w;
    };
    gpu::detail::reverseDepth(f, {c.nearClip, c.farClip});
    require(std::abs(depth(c.nearClip) - 1) < 1e-4f && std::abs(depth(c.farClip)) < 1e-6f &&
                depth(11) > depth(11.0002f),
            "D32 reverse depth preserves raised surface");
    for (int col = 0; col < 4; ++col)
        require(f.vp[col].x == previous[col].x && f.vp[col].y == previous[col].y &&
                    f.vp[col].w == previous[col].w,
                "Preserve screen projection and motion");
}

void submission() {
    using namespace engine;
    render::FramePacket<> frame;
    frame.view.screen = {128, 64, 1.f / 128, 1.f / 64};
    frame.view.eyeTime = {1, 2, 3, 4};
    frame.opaque = {0};
    frame.instances.resize(1);
    gpu::Lighting lights;
    lights.direction = {0, 0, 3};
    lights.exposure = .5f;
    const auto submit = [&] { return gpu::makeUniforms(frame, lights, 128, 64, 1); };
    const auto uniforms = submit();
    require(uniforms.eyeTime == frame.view.eyeTime && uniforms.direction.z == 1 &&
                uniforms.ambientExposure.w == .5f,
            "Uniform packing");
    rejects([&] { gpu::makeUniforms(frame, lights, 64, 64, 1); });
    lights.direction = {0, 0, 0};
    rejects(submit);
    lights.direction = {1, 0, 0};
    lights.exposure = std::numeric_limits<float>::quiet_NaN();
    rejects(submit);
    lights.exposure = 1;
    frame.gpuDriven = true;
    rejects(submit);
    frame.gpuDriven = false;
    frame.view.sampling = render::Sampling::progressive;
    rejects(submit);
    frame.view.sampling = render::Sampling::single;
    frame.transparent = {2};
    rejects(submit);
    frame.transparent.clear();
    frame.instances.clear();
    rejects(submit);
}

void finish() {
    using namespace engine;
    static_assert(sizeof(gpu::detail::Constants) == 768 && sizeof(gpu::detail::Constants) % 256 == 0);
    static_assert(offsetof(gpu::detail::Constants, reserved) == 448);
    static_assert(offsetof(gpu::detail::Constants, finishTone) == 512);
    static_assert(offsetof(gpu::detail::Constants, finishBloom) == 528);

    const gpu::Finish off{};
    require(!off.filmic && off.temperature == 0.f && off.contrast == 1.f && off.saturation == 1.f &&
                off.bloom == 0.f && off.debug == 0 && !gpu::detail::finishEnabled(off),
            "Default finish must be disabled");
    gpu::detail::validateFinish(off);

    // Boundary acceptance.
    gpu::detail::validateFinish({.filmic = true,
                                 .temperature = -1.f,
                                 .contrast = .5f,
                                 .saturation = 0.f,
                                 .bloom = 0.f,
                                 .debug = 0});
    gpu::detail::validateFinish({.filmic = true,
                                 .temperature = 1.f,
                                 .contrast = 2.f,
                                 .saturation = 2.f,
                                 .bloom = 1.f,
                                 .debug = 5});

    // Domain validation upfront across validateFinish, lightView and constants.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const gpu::Lighting light{.direction = {0, 1, 0}};
    render::FramePacket<1> packet;
    const auto rejectFinish = [&](const gpu::Finish& bad) {
        rejects([&] { gpu::detail::validateFinish(bad); });
        gpu::Effects e;
        e.finish = bad;
        rejects([&] { (void)gpu::lightView(light, e); });
        rejects([&] { (void)gpu::detail::constants(packet, light, e, 256, UINT32_MAX); });
    };
    for (float bad : {-1.01f, 1.01f, nan, inf, -inf})
        rejectFinish({.temperature = bad});
    for (float bad : {0.49f, 0.f, -1.f, 2.01f, nan, inf, -inf})
        rejectFinish({.contrast = bad});
    for (float bad : {-0.01f, 2.01f, nan, inf, -inf})
        rejectFinish({.saturation = bad});
    for (float bad : {-0.01f, 1.01f, nan, inf, -inf})
        rejectFinish({.bloom = bad});
    for (int bad : {-1, 6, 99})
        rejectFinish({.debug = bad});

    // Disabled vs active packing, equality, and preservation across photometry/atmosphere.
    const gpu::Effects base{};
    const auto baseConstants = gpu::detail::constants(packet, light, base, 512, UINT32_MAX);
    require(baseConstants.finishTone == glm::vec4(0, 0, 1, 1) &&
                baseConstants.finishBloom == glm::vec4(0, 0, 0, 0),
            "Disabled finish must pack inactive identity constants");

    auto stable = base;
    stable.recenter = true;
    const auto centred = gpu::detail::constants(packet, light, stable, 512, UINT32_MAX);
    require(!base.sharesHistory(stable) && centred.finishBloom == glm::vec4(0, 0, 0, 1),
            "Centre correction is independent of grading and invalidates history");

    const std::array<gpu::Finish, 6> singles{{{.filmic = true},
                                              {.temperature = .35f},
                                              {.contrast = 1.25f},
                                              {.saturation = .75f},
                                              {.bloom = .4f},
                                              {.debug = 4}}};
    for (const auto& setting : singles) {
        require(gpu::detail::finishEnabled(setting), "Any non-default finish field must activate finish");
        gpu::Effects active = base;
        active.finish = setting;
        require(active != base && active.sharesHistory(base) && base.sharesHistory(active),
                "A display-only change must preserve linear temporal history");
        gpu::Effects shifted = active;
        shifted.indirect = 0.f;
        require(!shifted.sharesHistory(active) && !shifted.sharesHistory(base),
                "A simultaneous lighting change still invalidates history");
        auto packed = gpu::detail::constants(packet, light, active, 512, UINT32_MAX);
        require(packed.finishTone ==
                        glm::vec4(setting.filmic ? 1.f : 0.f, setting.temperature, setting.contrast,
                                  setting.saturation) &&
                    packed.finishBloom == glm::vec4(setting.bloom, float(setting.debug), 1.f, 0.f),
                "Active finish uniform packing");
        gpu::detail::configurePhotometry(packed, active, true, true);
        gpu::detail::configureAtmosphere(packed, active);
        require(packed.finishBloom.z == 1.f && packed.finishTone.y == setting.temperature &&
                    packed.finishBloom.x == setting.bloom && packed.finishBloom.y == float(setting.debug),
                "Photometry and atmosphere must preserve finish uniforms");
    }
}

void displayCurves() {
    using namespace finishMath;
    for (float k : {.5f, 1.f, 1.08f, 1.5f, 2.f}) {
        require(contrastLuma(0.f, k) == 0.f && contrastLuma(1.f, k) == 1.f &&
                    std::abs(contrastLuma(.18f, k) - .18f) < 1e-6f,
                "Preserve black, grey pivot and white");
        float previous = 0;
        for (int step = -80; step <= 80; ++step) {
            const double p = .18 * std::exp2(step / 8.);
            const double r = p * (p + .15) / (p * p + .7 * p + .25);
            const double expected =
                r < .18 ? .18 * std::pow(r / .18, k) : 1. - .82 * std::pow((1. - r) / .82, k);
            const float actual = contrastLuma(float(p) * shoulderGain(float(p)), k);
            require(std::abs(actual - expected) < 2e-6 && actual > previous && actual < 1.f,
                    "No reversal or clipped highlights on the twenty-stop grey ramp");
            previous = actual;
        }
    }
    require(highlightFade(1.f) == 0 && highlightFade(2.f) > 0 && highlightFade(65000.f) < .51f,
            "Highlight chroma gradually approaches half strength above unity");
    for (auto rgb : {glm::vec3(.98f, .2f, .05f), glm::vec3(.02f, .9f, .6f), glm::vec3(.8f, .1f, 1.f)}) {
        const glm::vec3 weights(.2126f, .7152f, .0722f);
        const float y = glm::dot(rgb, weights);
        const float low = std::min({rgb.x, rgb.y, rgb.z}), high = std::max({rgb.x, rgb.y, rgb.z});
        require(chromaGain(y, y, low, high, 0) == 0, "Saturation zero yields grey");
        for (float contrast : {.5f, 1.f, 2.f}) {
            const float target = contrastLuma(y, contrast);
            const float scale = chromaGain(y, target, low, high, 2.f);
            const glm::vec3 result = target + (rgb - y) * scale;
            require(scale > 0 && glm::all(glm::greaterThanEqual(result, glm::vec3(-1e-6f))) &&
                        glm::all(glm::lessThanEqual(result, glm::vec3(1.f + 1e-6f))) &&
                        std::abs(glm::dot(result, weights) - target) < 1e-6f,
                    "Chroma scale must preserve the target luminance and stay in gamut");
        }
    }
}

void bloomKernel() {
    using namespace finishMath;
    require(bloomGain(0) == 0 && bloomGain(.5f) == 0 && bloomGain(1.f) > 0 &&
                bloomGain(1e5f) * 1e5f < 8.f,
            "Bloom extraction knee and smooth upper bound");
    // The full kernel is the product of two identical 1D convolutions.
    for (int width : {1, 2, 3, 11}) {
        for (int impulse = 0; impulse < width; ++impulse) {
            float energy = 0, moment = 0;
            for (int x = 0; x < width; ++x) {
                float value = 0, flat = 0;
                for (int tap = -2; tap <= 2; ++tap) {
                    const int sample = bloomIndex(x + tap, width);
                    require(sample >= 0 && sample < width, "Bloom tap outside target");
                    if (sample == impulse)
                        value += bloomWeight(tap);
                    flat += bloomWeight(tap);
                }
                require(flat == 1.f, "Constant field must stay constant at every edge");
                require((value > 0) == (std::abs(x - impulse) <= 2),
                        "An isolated source must have a dense two-pixel footprint");
                energy += value;
                moment += value * (x - impulse);
            }
            require(energy == 1.f && std::abs(moment) <= .5f,
                    "Conserve impulse energy even at an image boundary");
            if (impulse >= 2 && impulse + 2 < width)
                require(moment == 0, "Interior impulse centre must be stationary");
        }
    }
}
} // namespace

int main() try {
    bindings();
    bends();
    transport();
    opaqueRuns();
    options();
    submission();
    finish();
    displayCurves();
    bloomKernel();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
