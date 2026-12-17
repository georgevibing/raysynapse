#include "transport.hpp"
#include "../render/atmosphere.hpp"
#include <bit>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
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
} // namespace

int main() try {
    bindings();
    bends();
    transport();
    opaqueRuns();
    options();
    submission();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
