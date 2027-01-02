#include "transport.hpp"
#include "d3d12/scene-traits.hpp"
#include "passes/view-constants.hpp"
#include "raster-options.hpp"
#include "tests/temporary-folder.hpp"
#include "diffuse-cache.hpp"
#include "diffuse-material.hpp"
#include "panel.hpp"
#include "lobe-packing.hpp"
#include "scatter.hpp"
#include "../materials/sky.hpp"
#include "../render/atmosphere.hpp"
#include "vulkan/scene-traits.hpp"
#include "webgpu/scene-traits.hpp"
#ifdef __EMSCRIPTEN__
#include "webgpu/scene-pass.hpp"
#endif
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>

#ifdef RAYSYNAPSE_VULKAN
static_assert(RAYSYNAPSE_VULKAN == 1, "RAYSYNAPSE_VULKAN must be exported as 1");
#ifndef RAYSYNAPSE_EXPERIMENTAL_VULKAN
#error "RAYSYNAPSE_EXPERIMENTAL_VULKAN compatibility macro must remain exported alongside RAYSYNAPSE_VULKAN"
#endif
static_assert(RAYSYNAPSE_EXPERIMENTAL_VULKAN == 1, "RAYSYNAPSE_EXPERIMENTAL_VULKAN must be exported as 1");
#elif defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
#error "RAYSYNAPSE_VULKAN must be exported whenever RAYSYNAPSE_EXPERIMENTAL_VULKAN is exported"
#endif

namespace {
// Exercise the shader's scalar functions here. The hardware checks cover the
// vector operations, texture sampling, history buffers and display encoding.
namespace probeMath {
using uint = std::uint32_t;
#include "shaders/field-solid.slang"
} // namespace probeMath
namespace finishMath {
using std::abs;
using std::clamp;
using std::max;
using std::min;
using std::pow;
#include "shaders/display.slang"
} // namespace finishMath
namespace outlineMath {
using std::clamp;
using std::sqrt;
#include "shaders/outline.slang"
} // namespace outlineMath
namespace debugMath {
using std::clamp;
#include "shaders/debug-draw.slang"
} // namespace debugMath
namespace cutawayMath {
using std::clamp;
using std::floor;
using std::max;
#include "shaders/cutaway.slang"
} // namespace cutawayMath

// CPU mirror of parallelView, parallelAxis, spotFalloff and the fog blend in
// shaders/forward.slang. Change both together.
namespace forwardMath {
glm::vec3 unit(glm::vec3 v) {
    return v / std::sqrt(std::max(glm::dot(v, v), 1e-14f));
}
glm::vec3 row(const glm::mat4& m, int r) {
    return {m[0][r], m[1][r], m[2][r]};
}
bool parallelView(const glm::mat4& m) {
    return row(m, 3) == glm::vec3(0);
}
glm::vec3 parallelRow(glm::vec3 r) {
    return unit(r / std::max({std::abs(r.x), std::abs(r.y), std::abs(r.z), 1e-30f}));
}
glm::vec3 parallelAxis(const glm::mat4& m, glm::vec3 toEye) {
    auto axis = glm::cross(parallelRow(row(m, 0)), parallelRow(row(m, 1)));
    if (!(glm::dot(axis, axis) > 1e-12f))
        return unit(toEye);
    axis = unit(axis);
    return glm::dot(axis, toEye) < 0 ? -axis : axis;
}
glm::vec3 view(const glm::mat4& m, glm::vec3 eye, glm::vec3 position) {
    const auto toEye = eye - position;
    return parallelView(m) ? parallelAxis(m, toEye) : unit(toEye);
}
float spot(const raysynapse::gpu::Uniforms& u, glm::vec3 toLight) {
    const float c = glm::dot(-toLight, glm::vec3(u.reserved[0]));
    const float t = std::clamp((c - u.reserved[1].y) * u.reserved[1].z, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
glm::vec3 fog(const raysynapse::gpu::Uniforms& u, glm::vec3 light, float path) {
    const glm::vec3 haze(u.reserved[2]); // HLSL lerp(a, b, t) is a + t * (b - a).
    return haze + std::exp(-u.reserved[2].w * path) * (light - haze);
}
} // namespace forwardMath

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

void widthEdits() {
    using namespace raysynapse;
    render::Scene scene;
    scene.vertices.resize(3);
    scene.draws.resize(1);
    const render::SceneEdit::Range changed{0, 1};
    const std::span ranges(&changed, 1);
    const std::uint32_t image = 0;
    const render::SceneEdit textures{.textures = std::span(&image, 1)};
    const std::array<std::array<unsigned, 4>, 1> cached{gpu::detail::thinRange(scene.draws.front())};
    gpu::detail::checkThinLayout(scene, 0, {.vertices = ranges}, cached);
    scene.thin.resize(3);
    rejects([&] { gpu::detail::checkThinLayout(scene, 0); });
    gpu::detail::checkThinLayout(scene, 3, textures, cached);
    rejects([&] { gpu::detail::checkThinLayout(scene, 3, {.vertices = ranges}, cached); });
    rejects([&] { gpu::detail::checkThinLayout(scene, 3, {.indices = ranges}, cached); });
    gpu::detail::checkThinLayout(scene, 3, {.textures = textures.textures, .draws = ranges}, cached);
    ++scene.draws[0].firstIndex;
    rejects([&] { gpu::detail::checkThinLayout(scene, 3, {.draws = ranges}, cached); });
    --scene.draws[0].firstIndex;
    const render::SceneEdit::Range outside{1, 1};
    rejects([&] { gpu::detail::checkThinLayout(scene, 3, {.draws = std::span(&outside, 1)}, cached); });
    scene.draws.resize(2);
    rejects([&] { gpu::detail::checkThinLayout(scene, 3, {}, cached); });
    scene.thin.clear();
    rejects([&] { gpu::detail::checkThinLayout(scene, 3); });
    rejects([&] { gpu::detail::checkThinLayout(scene, 3, {.draws = ranges}, cached); });
    gpu::detail::checkThinLayout(scene, 0, {.draws = ranges}, cached);
    scene.thin.resize(4);
    rejects([&] { gpu::detail::checkThinLayout(scene, 3); });
    scene.thin.resize(3);
    scene.vertices.resize(4);
    rejects([&] { gpu::detail::checkThinLayout(scene, 3); });
}

void mixedWidths() {
    using namespace raysynapse;
    render::Scene scene;
    scene.materials.resize(1);
    scene.vertices.resize(6);
    scene.thin.resize(6);
    for (unsigned i = 0; i < 3; ++i)
        scene.thin[i].across = {1, 0, 0, .1f};
    scene.indices = {0, 1, 2, 4, 3, 5, 2, 1, 0};
    scene.draws = {{0, 0, 0, 9}, {1, 0, 0, 9}, {2, 0, 3, 3}};
    const gpu::Quality quality{.photometric = true};
    gpu::detail::ThinDraws support;
    require(support.prepare(scene, quality), "Mixed thin mesh");
    const auto indices = support.splitIndices(scene);
    require(indices == std::vector<std::uint32_t>{4, 3, 5, 0, 1, 2, 2, 1, 0},
            "Partition a shared range once without changing winding or order");
    for (unsigned id : {0u, 1u})
        require(support.foreground[id].firstIndex == 3 && support.foreground[id].indexCount == 6 &&
                    support.background[id].firstIndex == 0 && support.background[id].indexCount == 3 &&
                    support.foreground[id].node == id,
                "Preserve instance and material identity across the two layers");
    const unsigned visible[] = {0, 1, 2};
    const auto solids = support.partition(visible, false, scene);
    require(solids.size() == 1 && solids[0] == 2 && support.remainders == std::vector<unsigned>{0, 1} &&
                support.features == std::vector<unsigned>{1, 0},
            "Only marked triangles move to the foreground");
    std::size_t vertices = 0;
    std::vector<std::uint32_t> sent;
    const auto create = [&](gpu::detail::ThinDraws draws, const gpu::Quality& options) {
        vertices = 0, sent.clear();
        const bool made = draws.create(scene, options, [&](auto stream) { vertices = stream.size(); },
                                       [&](auto split) { sent.assign(split.begin(), split.end()); });
        require(made == draws.active, "A scene without thin draws says so");
        return made;
    };
    require(create({}, quality) && vertices == 6 && sent == indices, "The widths and the split indices go to the graphics card");
    require(support.partition(visible, true, scene).size() == 3 && support.remainders.empty() && support.features.empty(),
            "Inspect the original geometry without split ranges");
    auto& material = scene.materials.front();
    material.shader = 0;
    require(support.partition(visible, false, scene).size() == 3 && support.remainders.empty() &&
                support.features.empty(), "Restore whole ranges for a host shader selected after upload");
    material.shader = -1;
    material.wireframe = true;
    rejects([&] { gpu::detail::ThinDraws{}.prepare(scene, quality); });
    require(support.partition(visible, false, scene).size() == 3, "Runtime wireframe keeps its program");
    material.wireframe = false;
    require(support.partition(visible, false, scene).size() == 1, "Restore widths with the original material");
    scene.draws[0].indexCount = scene.draws[1].indexCount = 3;
    gpu::detail::ThinDraws separate;
    require(separate.prepare(scene, quality) && separate.splitIndices(scene).empty(),
            "No extra index storage for pure thin and broad batches");
    require(create({}, quality) && vertices == 6 && sent.empty(), "The widths go alone");
    auto reconstructed = quality;
    reconstructed.temporalScale = gpu::TemporalScale::native;
    scene.thin[1].across.x = -1;
    gpu::detail::ThinDraws strip;
    require(strip.prepare(scene, reconstructed) && !strip.solidFallback && strip.enabled[0],
            "Opposite strip edges use area coverage");
    scene.thin[1].across = {0, 1, 0, .1f};
    gpu::detail::ThinDraws rod;
    require(rod.prepare(scene, reconstructed) && !rod.solidFallback && rod.radialCoverage &&
                rod.partition(visible, false, scene).size() == 1 && rod.features.size() == 2,
            "Fully marked rigid rods use one foreground weight");
    scene.draws[0].indexCount = scene.draws[1].indexCount = 9;
    gpu::detail::ThinDraws capped;
    require(capped.prepare(scene, reconstructed) && capped.solidFallback && !capped.radialCoverage &&
                capped.partition(visible, false, scene).size() == 3 && capped.features.empty(),
            "Turning axes keep the closed rod and cap in the ordinary depth test");
    auto optional = quality;
    optional.upscale = gpu::Upscale{};
    for (const auto mode : {gpu::UpscaleMode::off, gpu::UpscaleMode::quality}) {
        optional.upscale->mode = mode;
        gpu::detail::ThinDraws optionalCapped;
        require(optionalCapped.prepare(scene, optional) && optionalCapped.solidFallback &&
                    optionalCapped.partition(visible, false, scene).size() == 3 && optionalCapped.features.empty(),
                "Optional upscaling keeps a mixed cap and shaft together before any runtime switch");
        scene.draws[0].indexCount = scene.draws[1].indexCount = 3;
        gpu::detail::ThinDraws optionalRod;
        require(optionalRod.prepare(scene, optional) && !optionalRod.solidFallback && optionalRod.radialCoverage &&
                    optionalRod.partition(visible, false, scene).size() == 1 && optionalRod.features.size() == 2,
                "Optional upscaling prepares fully marked radial rods for the output foreground");
        scene.draws[0].indexCount = scene.draws[1].indexCount = 9;
    }
    gpu::detail::ThinDraws nativeCapped;
    require(nativeCapped.prepare(scene, quality) && !nativeCapped.solidFallback && !nativeCapped.radialCoverage,
            "An absent upscale option preserves native thin preparation");
    scene.thin.assign(scene.thin.size(), {});
    gpu::detail::ThinDraws empty;
    require(empty.prepare(scene, reconstructed) && !empty.solidFallback &&
                std::ranges::find(empty.enabled, 1) == empty.enabled.end(),
            "An unmarked width stream leaves both coverage paths disabled");
    require(!create({}, quality) && !vertices && sent.empty(), "Nothing is sent for it");
    gpu::detail::ThinDraws optionalEmpty;
    require(optionalEmpty.prepare(scene, optional) && !optionalEmpty.solidFallback && !optionalEmpty.radialCoverage &&
                optionalEmpty.partition(visible, false, scene).size() == 3 && optionalEmpty.features.empty(),
            "Optional upscaling does not invent a foreground for unmarked geometry");
}

void posedWidths() {
    using namespace raysynapse;
    render::Scene scene;
    scene.vertices.resize(4);
    scene.draws.push_back({0, 0, 0, 6, {}, {}});
    scene.indices = {0, 1, 2, 1, 3, 2};
    scene.materials.resize(1);
    scene.deform.firstDraw = scene.deform.firstVertex = 0;
    std::array<render::Vertex, 4> rest{};
    std::array<render::SkinWeights, 4> weights{};
    for (unsigned i = 0; i < 4; ++i) {
        rest[i].position = {i % 2 ? 1.f : -1.f, i / 2 ? .01f : -.01f, 0};
        rest[i].normal = {0, 0, 1};
        rest[i].tangent = {1, 0, 0, -1};
        weights[i].weights[0] = 1;
    }
    const render::SkinActor actor{rest, weights, 2, 0};
    const render::Skinning skin(scene, std::span(&actor, 1));
    require(render::deriveThinFeatures(scene) == 0, "Do not infer widths from a posed CPU tail");
    require(render::deriveThinFeatures(scene, &skin) == 4, "Read widths from the single-joint rest mesh");
    gpu::Quality quality{.photometric = true};
    gpu::detail::ThinDraws support;
    rejects([&] { (void)support.prepare(scene, quality); });
    quality.skinning = &skin;
    require(support.prepare(scene, quality), "Single-joint thin slot");
    std::vector<render::ThinFeature> packed;
    auto encoded = support.upload(scene, quality, packed);
    require(encoded[0].across == glm::vec4(0, 1, 0, -.02f) && scene.thin[0].across == glm::vec4(0, -1, 0, .02f),
            "The GPU copy carries the signed tangent-frame axis and preserves the source");
    const glm::mat3 quarterTurn(glm::vec3(0, 1, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 0, 1));
    const auto t = quarterTurn * glm::vec3(rest[0].tangent);
    const auto n = quarterTurn * rest[0].normal;
    const auto moved = glm::mat3(t, glm::cross(n, t) * rest[0].tangent.w, n) * glm::vec3(encoded[0].across);
    require(moved == glm::vec3(1, 0, 0), "Posed tangent and handedness rotate the original width");
    weights[1].joints[0] = 1;
    const render::Skinning split(scene, std::span(&actor, 1));
    quality.skinning = &split;
    rejects([&] { (void)support.upload(scene, quality, packed); });
    scene.thin.clear();
    require(render::deriveThinFeatures(scene, &split) == 0, "Skip a strip bent by two joints");
    weights[1].weights[0] = weights[1].weights[1] = .5f;
    const render::Skinning blended(scene, std::span(&actor, 1));
    require(render::deriveThinFeatures(scene, &blended) == 0, "Skip a multi-weight strip");
}

void frontCapture() {
    using namespace raysynapse;
    render::Scene scene;
    scene.materials.resize(2);
    scene.draws.resize(2);
    scene.draws[1].material = 1;
    std::array<render::Instance, 2> instances{};
    for (auto& i : instances)
        i.surface = glm::vec4(1);
    const auto reflects = [&](unsigned id, bool liveMaps = false) {
        return gpu::detail::canReflect(scene, instances[id], id, .5f, liveMaps);
    };
    require(!reflects(0) && !reflects(1), "A matte view can skip all draws of the pass");
    instances[1].surface.x = .2f;
    require(reflects(1) && !reflects(0), "A glossy surface draws, a matte one beside it only hides");
    instances[1].detail.w = 1;
    require(!reflects(1), "Unlit surfaces bypass reflections");
    instances[1].detail.w = 0;
    instances[1].emissive.w = -1;
    require(!reflects(1) && !reflects(1, true), "A draw that opts out never reflects");
    instances[1].emissive.w = 0;
    instances[1].surface.x = .5005f;
    require(reflects(1), "Allow for packed roughness at the threshold");
    instances[1].surface.x = .8f;
    require(!reflects(1) && reflects(1, true), "A live ORM overlay can lower roughness without an original map");
    auto& m = scene.materials[0];
    m.orm = 0;
    require(reflects(0), "A map can lower roughness");
    m.orm = -1;
    m.shader = 0;
    require(reflects(0), "A host surface can lower roughness");
    instances[0].emissive.w = -1;
    require(!reflects(0), "A host surface can opt out too");
    instances[0].emissive.w = 0;
    m.shader = -1;
    m.lobes.anisotropy = .75f;
    require(reflects(0), "Keep the lobe path conservative");
    m.lobes = {};
    m.lobes.hair = 1;
    require(!reflects(0, true), "No strand of hair is a mirror");

    // Draws 0 to 4. Depth alone can stand for 0, 1 and 3. 1, 2 and 3 can reflect.
    gpu::detail::ReceiverDraws draws;
    draws.ahead = {1, 1, 0, 1, 0};
    const std::array opaque{3u, 0u, 4u, 1u, 2u};
    draws.split(opaque, std::array{3u, 1u, 2u});
    require(draws.behind == std::vector{3u, 1u} && draws.depth == std::vector{0u} && draws.whole == std::vector{4u, 2u},
            "Only what reflects runs a program. A draw without one for depth alone always runs its own");
    draws.split(opaque, {});
    require(draws.behind.empty() && draws.depth == std::vector{3u, 0u, 1u} && draws.whole == std::vector{4u, 2u},
            "Matte surfaces still hide what stands behind them");
    draws.split({}, {});
    require(draws.behind.empty() && draws.depth.empty() && draws.whole.empty(), "An empty view draws nothing");
}

void bindings() {
    using namespace raysynapse::render;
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
    // After an edit the device resolves materials without touching the scene.
    scene.materials[1].albedo = -1;
    scene.materials.push_back({.name = "late", .normal = 0});
    const Scene& fixed = scene;
    const auto later = boundMaterials(fixed);
    require(later.size() == 3 && later[0] == first[0] && later[1] == first[1] && later[2] == MaterialMaps{1, 0, 1} &&
                scene.textures.size() == 3,
            "Resolve appended materials against the maps a device added");
    // An edit gets rows only when some material binds another map.
    const auto fallback = fallbackMaps(fixed);
    require(fallback.white == 1 && fallback.flat == 2, "Where the device appended its maps");
    require(reboundMaterials(fixed, later, fallback).empty(), "Nothing changed");
    require(reboundMaterials(fixed, first, fallback) == later, "A material more");
    scene.materials[0].albedo = -1;
    const auto other = reboundMaterials(fixed, later, fallback);
    require(other == boundMaterials(fixed) && other[0][0] == 1, "Another map of the first material");
    scene.materials[0].albedo = 0;
    scene.textures.push_back(scene.textures[1]);
    require(fallbackMaps(fixed, {3, 0}).white == 3 && fallbackMaps(fixed, {3, 0}).flat == 2 && fallbackMaps(fixed).white == 1,
            "A map that stays where it was, and one that is not there any more");
    scene.textures.pop_back();
    scene.materials[2].orm = 3;
    rejects([&] { boundMaterials(fixed); });
    scene.materials[2].orm = -1;
    scene.textures[2].bytes[0] = 127;
    rejects([&] { boundMaterials(fixed); });
}

void bends() {
    using namespace raysynapse::render;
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

void qualityRanges() {
    using namespace raysynapse::gpu;
    Quality q{.photometric = true};
    require(q.anisotropy == 16, "The sharpest filter is the default");
    for (const unsigned n : {1u, 3u, 16u}) {
        q.anisotropy = n;
        detail::validateQuality(q);
    }
    for (const unsigned n : {0u, 17u}) {
        q.anisotropy = n;
        rejects([&] { detail::validateQuality(q); });
    }
    q.anisotropy = 16;
    for (unsigned i = 0; i < 40; ++i) // The list has no fixed length, with and without lobes.
        q.shaders.push_back("look_" + std::to_string(i));
    detail::validateQuality(q);
    q.lobes = true;
    detail::validateQuality(q);
    q.shaders.push_back("look_0");
    rejects([&] { detail::validateQuality(q); });

    // Values that only scale have no upper end. Each error names the field, the value and the range.
    Finish finish{.defocus = 400, .shutter = 20};
    detail::validateFinish(finish);
    const auto names = [&](const char* what) {
        try {
            detail::validateFinish(finish);
        } catch (const std::invalid_argument& e) {
            return std::string(e.what()).contains(what);
        }
        return false;
    };
    finish.maxBlurPixels = 200;
    require(names("Finish::maxBlurPixels is 200. Use 1 to 128 pixels"), "A range names the field, the value and the limits");
    finish = {.shutter = -1};
    require(names("Finish::shutter is -1. Use a finite number of at least 0"), "A scale names its lower end");
    finish = {.contrast = std::numeric_limits<float>::quiet_NaN()};
    require(names("Finish::contrast"), "No number is refused by name");
}

void mirroredViews() {
    using namespace raysynapse::gpu;
    Quality q{.photometric = true};
    require(q.reflectionPlanes.empty() && !q.screenReflections &&
                q.reflectionTechnique == ReflectionTechnique::automatic,
            "Screen and planar reflections require a reservation");
    std::array<ReflectionPlane, 2> planes{};
    planes[1] = {.center = {0, 2, 0}, .halfExtent = {4, 5}, .maxRoughness = .4f};
    q.reflectionPlanes = planes;
    rejects([&] { detail::validateQuality(q); });
    q.screenReflections = true;
    detail::validateQuality(q);
    q.reflectionTechnique = ReflectionTechnique::screen;
    detail::validateQuality(q);
    planes[1].halfExtent.y = 0;
    rejects([&] { detail::validateQuality(q); });
    planes[1].halfExtent.y = 5;
    detail::validateQuality(q);
    q.reflectionTechnique = ReflectionTechnique::planar;
    rejects([&] { detail::validateQuality(q); }); // A reported result, never a request.
    q.reflectionTechnique = ReflectionTechnique::automatic;
    detail::validateQuality(q);

    const detail::Mirror m{1, {480, 270}, planes[1], detail::mirrorTransform(planes[1])};
    detail::Constants frame{};
    frame.vp = frame.previous = glm::mat4(1);
    frame.vp[3].x = .125f;
    frame.previous[3].x = -.25f;
    frame.eyeTime = {1, 5, 3, 10};
    frame.reserved[1] = {2, 0, 0, 4};
    const auto view = detail::mirrorConstants(frame, m);
    const glm::vec4 point(1, 3, 2, 1);
    require(view.vp * point == glm::vec4(-1.125f, 1, 2, 1) &&
                view.previous * point == glm::vec4(-.75f, 1, 2, 1),
            "Mirror current and previous views with their own jitter and restore winding");
    require(view.eyeTime == glm::vec4(1, -1, 3, 10) && view.clear == glm::vec4(0, 1, 0, -2) &&
                view.screen == glm::vec4(480, 270, 1.f / 480, 1.f / 270),
            "Mirror the eye while preserving time and using the selected viewport");
    detail::ReflectionConstants trace{};
    require(trace.mirror.w == 0, "A screen-only trace starts with no mirror weight");
    detail::mirrorTrace(trace, m, frame, .75f);
    require(trace.plane == view.clear && trace.center == glm::vec4(0, 2, 0, .4f) &&
                trace.tangent == glm::vec4(1, 0, 0, 4) && trace.bitangent == glm::vec4(0, 0, -1, 5) &&
                trace.mirror == glm::vec4(480, 270, .125f, .75f),
            "Trace the same rectangle with the mirrored view's inverse exposure and strength");
    detail::mirrorTrace(trace, m, frame, 0);
    require(trace.mirror.w == 0, "Zero strength disables a previously requested mirror");
}

void probeHitPrefix() {
    using namespace probeMath;
    constexpr unsigned centre = 512u | (512u << 10) | (512u << 20);
    constexpr unsigned layout = 1u << 31;
    const auto pose = layout | fieldPartialSweep | centre;
    require(!fieldReplayPhase(0, layout | centre, 31), "An older snapshot contains a shape, not a phase count");
    require(fieldReplayPhase(8, layout | centre, 0), "A mature sweep can reuse all directions");
    for (unsigned reset = 1; reset <= 8; ++reset) {
        unsigned previous = 0, prefix = ~0u;
        for (unsigned attempt = 0; attempt < 5; ++attempt) {
            const unsigned length = attempt < 4 ? reset : 8;
            for (unsigned age = 0; age < length; ++age) {
                prefix = fieldHitPrefix(previous, prefix, pose, age);
                require(fieldReplayPhase(age, pose, prefix) == (attempt && age < reset),
                        "Only previously completed directions can reuse a hit across a rounded step");
                previous = pose;
            }
        }
        for (const auto shift : {1u, 1u << 10, 1u << 20}) {
            const auto next = pose + shift;
            const auto fresh = fieldHitPrefix(pose, prefix, next, 0);
            require(fresh == 1 && !fieldReplayPhase(0, next, fresh), "A real step discards every previous hit");
        }
        require(fieldHitPrefix(layout | centre, ~0u, pose, 0) == 1, "Do not interpret the mature shape as a prefix");
    }
}

void probeSolidity() {
    using probeMath::fieldSolidState;
    constexpr unsigned ready = 1u << 30, solid = 1u << 31;
    // Two observed fixed sites. Alternate phases alone can reject either.
    constexpr unsigned turns[][8]{{5, 5, 7, 8, 6, 5, 9, 3}, {7, 10, 9, 7, 10, 7, 5, 8}};
    for (const auto& counts : turns)
        for (unsigned phase = 0; phase < 8; ++phase) {
            unsigned state = 0;
            for (unsigned i = 0; i < 32; ++i) {
                state = fieldSolidState(state | 0x7ffffu, counts[(phase + i) % 8], true);
                require(!(state & 0x7ffffu), "The sweep cannot overwrite age or relocation");
                if (i >= 7)
                    require((state & (ready | solid)) == ready, "A stationary probe keeps its full-sphere decision");
            }
        }
    for (unsigned last = 0; last < 16; ++last) {
        unsigned state = ready | solid;
        for (unsigned i = 0; i < 7; ++i) {
            state = fieldSolidState(state, 8, true);
            require((state & (ready | solid)) == (ready | solid), "A partial sweep cannot reopen a solid");
        }
        state = fieldSolidState(state, last, true);
        require(state == (ready | (last > 8 ? solid : 0)), "Strictly more than one quarter blocks the site");
    }
    for (unsigned backs = 0; backs <= 32; ++backs) {
        auto stale = fieldSolidState(ready, 10, true);
        require(fieldSolidState(stale, backs, false) == (backs > 8 ? solid : 0),
                "A mover invalidates the partial sweep immediately");
        if (backs >= 16)
            require(fieldSolidState(stale, backs, true) == solid, "Strong evidence of enclosure blocks immediately");
    }
}

void probeColumns() {
    using namespace raysynapse::gpu::detail;
    const glm::vec3 eye{-11.5f, 1.5f, 21.f};
    require(!ProbeColumns::begin(eye, {0, 1, 0}).packed, "A vertical view keeps whole levels");
    for (const int axis : {0, 2}) {
        for (const float sign : {-1.f, 1.f}) {
            glm::vec3 forward(0);
            forward[axis] = sign;
            for (unsigned flip = 1; flip <= 8; ++flip) {
                ProbeLight light;
                light.turn = 16;
                light.columns = ProbeColumns::begin(eye, forward);
                unsigned visits[4][16]{};
                for (unsigned draw = 0; draw < 16; ++draw) {
                    auto schedule = probeSchedule(draw, 0, false, false, 0, light.turn);
                    const bool moved = axis == 2 && draw == flip;
                    const auto facing = axis == 0 && draw == flip ? -forward : forward;
                    const auto flags = light.columns.select(light.turn, facing, moved, schedule.level);
                    advanceProbeLight(light, schedule, false);
                    if (draw >= 2 * flip) {
                        require(!flags && (schedule.level == 0 || schedule.level == 2), "Resume whole pairs after motion");
                        for (unsigned level : {schedule.level, schedule.level + 1})
                            for (auto& visitsHere : visits[level])
                                ++visitsHere;
                        continue;
                    }
                    require(((flags >> 12) & 3) == (axis == 0 ? 1u : 2u), "Freeze the split axis across a reversal");
                    const bool rear = draw >= flip;
                    for (unsigned level = 0; level < 4; ++level) {
                        const unsigned first = (flags >> (16 + 4 * level)) & 15;
                        const float q = eye[axis] / (DIFFUSE_SPACING * float(1u << level)) - (axis == 0 ? .37f : .43f);
                        const unsigned centre = unsigned(int(std::floor(q + .5f)));
                        for (unsigned i = 0; i < 8; ++i) {
                            const unsigned column = (first + i) & 15;
                            ++visits[level][column];
                            const unsigned ahead = sign > 0 ? column - centre : centre - column;
                            require(((ahead & 15) >= 8) == rear, "Select the same eight wrapped columns at every level");
                        }
                    }
                }
                for (const auto& level : visits)
                    for (const unsigned count : level)
                        require(count == 8, "Each column must receive a complete sweep, even across a rapid double turn");
                require(light.retainMovers(16), "A mover can still be waiting on the first ordinary draw");
                advanceProbeLight(light, probeSchedule(16, 0, false, false, 0), false);
                require(!light.retainMovers(24), "Resume normal mover expiry after the sweep");
            }
        }
    }
}

// A blocker first moves on draw 9, just after the front sweep. If a
// second turn starts on draw 24, level 3 next sees it on draw 26.
// Neither a bucket rollover nor the age cutoff may erase it before then.
void probeTurnMover() {
    using namespace raysynapse::gpu::detail;
    ProbeLight light;
    light.turn = 16;
    light.columns = ProbeColumns::begin(glm::vec3(0), {1, 0, 0});
    unsigned age = 0, rotations = 0;
    for (unsigned draw = 0; draw < 26; ++draw) {
        if (draw > 8 && !light.retainMovers(draw)) {
            ++age;
            rotations += draw % 8 == 0;
        }
        if (draw == 23)
            light.turn = 16; // The retained mover keeps this turn on whole levels.
        const auto schedule = probeSchedule(draw, 0, false, false, 0, light.turn);
        if (draw >= 16) {
            require(!light.turn || !light.columns.packed, "A new turn has no stale column flags");
            require((schedule.level + schedule.levels > 3) == (draw == 25), "The distant probe waits for its next visit");
        }
        advanceProbeLight(light, schedule, false);
    }
    require(age <= 16 && rotations < 2, "Keep the mover in the transmitted bounds until the distant update");
}

void probeSunTurn() {
    using namespace raysynapse::gpu::detail;
    static_assert(probeSnapshotBytes(4096) == 4390912);
    const glm::vec3 up(0, 1, 0), side(0, 0, 1);
    ProbeLight light;
    light.observe(up, 40, 44, true, false);
    light.observe(up * 5.f, 40, 44, false, false);
    light.observe({.1f, 1, 0}, 40, 44, false, false);
    require(!light.turn && !light.haste, "Magnitude and gradual motion leave the stagger alone");
    auto next = light;
    next.observe(side, 40, 44, false, false);
    require(next.turn == 16 && !next.haste && !light.turn, "An equal-power turn belongs to the submitted draw");
    unsigned visits[4]{};
    for (unsigned i = 0; i < 16; ++i) {
        const auto work = probeSchedule(i, 0, false, false, 0, next.turn);
        require(work.levels == 2 && work.passes == 1 && (work.level == 0 || work.level == 2),
                "A turn reserves exactly two levels of snapshot space");
        ++visits[work.level];
        ++visits[work.level + 1];
        if (i == 7)
            require(visits[0] == 6 && visits[2] == 2, "Both pairs respond early");
        advanceProbeLight(next, work, false);
        if (i < 15)
            next.observe(i % 2 ? side : up, 40, 44, false, false);
    }
    require(!next.turn && visits[0] == 8 && visits[1] == 8 && visits[2] == 8 && visits[3] == 8,
            "Repeated turns cannot starve the far probes");
    next.observe(up, 0, 4, false, false);
    require(next.haste == 24 && !next.turn, "Power jumps retain the full-field schedule");
    next.observe(side, 1, 40, true, false);
    next.observe(up, 1, 40, false, false);
    require(!next.haste && !next.turn, "A dim source cannot trigger the burst");
    next.observe(side, 1, 40, false, true);
    require(next.haste == 24 && !next.pendingSun, "Late clouds alone do not reset reflection confidence");
    ProbeLight dim;
    dim.observe(up, 0, 4, true, false);
    auto rising = dim;
    rising.observe(up, 40, 44, false, false);
    require(!dim.pendingSun && rising.pendingSun == 8, "An unsubmitted power step cannot change the active view");
    auto restart = rising;
    advanceProbeLight(restart, probeSchedule(0, 0, true, true, 0), true);
    require(!restart.pendingSun, "Replacement discards the old directions");
    advanceProbeLight(rising, probeSchedule(1, 0, false, true, 9), false);
    require(rising.pendingSun == 8, "Four passes on the nearest level cannot clear a stale far direction");
    for (unsigned i = 0; i < 10; ++i) {
        rising.observe(up, 40, 44, false, false);
        advanceProbeLight(rising, probeSchedule(i, 0, false, true, 0), false);
        require(rising.pendingSun == (i < 8 ? 7 - i : 0), "One fresh angular phase per full update");
    }
    rising.observe(up, 100, 104, false, false);
    advanceProbeLight(rising, {.passes = 2, .levels = 4}, false);
    require(rising.pendingSun == 6, "A new solar step counts full passes from the start");
    rising.observe(up, 0, 4, false, false);
    require(!rising.pendingSun, "A power drop cancels the previous rise");
    rising.observe(up, 0, 44, false, false);
    require(rising.haste && !rising.pendingSun, "Ambient power alone does not arm a solar step");
    light.observe(side, 40, 44, false, false);
    const auto refill = probeSchedule(2, 0, false, false, 5, light.turn);
    advanceProbeLight(light, refill, false);
    require(refill.levels == 4 && light.turn == 16, "Refills take priority over a pending turn");
    advanceProbeLight(light, probeSchedule(3, 0, true, false, 0, light.turn), true);
    require(!light.turn, "A replacement discards old directional work");
}

void probeFieldCuts() {
    using raysynapse::gpu::detail::disjointProbeFields;
    using raysynapse::gpu::detail::probeSchedule;
    using raysynapse::gpu::detail::probeSnapshotBytes;
    static_assert(probeSnapshotBytes(0) == 0);
    static_assert(probeSnapshotBytes(2048) == 2195456);
    static_assert(probeSnapshotBytes(4 * 2048) == 8781824);
    const glm::vec3 eye(0);
    require(!disjointProbeFields(eye, {95.9f, -47.9f, 95.9f}, 4), "Overlapping probe volumes keep their history");
    require(disjointProbeFields(eye, {96, 0, 0}, 4) && disjointProbeFields(eye, {0, -48, 0}, 4) &&
                disjointProbeFields(eye, {0, 0, -96}, 4),
            "A cut across any coarsest extent replaces the probes");
    for (float distance : {768.f, 1536.f, 3072.f, 6144.f}) {
        const glm::vec3 from(-distance / 2, 1, 0), to(distance / 2, 1, 0);
        require(disjointProbeFields(from, to, 4) && disjointProbeFields(to, from, 4),
                "A ten-bit probe key wrap cannot preserve light in either direction");
    }
    // The shader consumes a probe after eight complete updates at one position.
    // Start the cut at every phase of the ordinary stagger, including a light change.
    constexpr unsigned levels[]{0, 1, 0, 2, 0, 1, 0, 3};
    for (unsigned phase = 0; phase < 8; ++phase) {
        unsigned visits[4]{}, refill = 0;
        for (unsigned draw = 1; draw <= 10; ++draw) {
            const auto update = phase + draw - 1;
            const auto work = probeSchedule(update, 0, draw == 1, phase == 7, refill);
            require(work.passes * work.levels == 4 && work.level == 0,
                    "Refill spends at most one full field of work per draw");
            if (draw == 1)
                require(work.levels == 4, "Every replacement overwrites every slot before another generation can reuse it");
            for (unsigned k = 0; k < work.levels; ++k)
                visits[k] += work.passes;
            require((visits[0] >= 8) == (draw >= 3), "Stationary near probes finish their first sweep on draw three");
            if (draw == 2 || draw == 8) {
                const auto cut = probeSchedule(update, 0, true, false, refill);
                require(cut.levels == 4 && cut.passes == 1 && cut.refill == 9, "A new cut restarts the bounded refill");
            }
            refill = work.refill;
        }
        require(!refill && visits[0] == 16 && visits[1] == 8 && visits[2] == 8 && visits[3] == 8,
                "Finish the distant levels too, then stop accelerating");
        const auto resumed = probeSchedule(phase + 10, 0, false, false, refill);
        require(resumed.levels == 1 && resumed.level == levels[(phase + 10) % 8] && resumed.passes == 1,
                "A completed refill rejoins the existing stagger");
    }
    for (unsigned passes : {10u, 32u}) {
        const auto settle = probeSchedule(0, passes, true, false, 9);
        require(settle.levels == 4 && settle.passes == passes && !settle.refill, "A full settle supersedes pending work");
        require(settle.reuseHits(true, true, 0) == (passes == 32), "Only the full initial solve can reuse ray hits");
        require(!settle.reuseHits(false, true, 0) && !settle.reuseHits(true, false, 0) && !settle.reuseHits(true, true, 1),
                "Never reuse hits after a jump, with hardware queries or when a mover can refresh a mature plane");
    }
    const auto lighting = probeSchedule(3, 0, false, true, 0);
    require(lighting.levels == 4 && lighting.passes == 1 && !lighting.refill, "A light change still visits all four levels");

    raysynapse::gpu::detail::ProbeView submitted;
    require(submitted.select(UINT32_MAX, 100, eye, false, true), "The window owns a fresh field");
    submitted.refill = 9;
    const glm::vec3 far(768, 0, 0);
    auto skipped = submitted;
    require(skipped.select(UINT32_MAX, 100, {90, 0, 0}, true, false), "Prepare a move inside the previous field");
    skipped.refill = probeSchedule(1, 0, false, false, skipped.refill).refill;
    const glm::vec3 later(180, 0, 0);
    require(!disjointProbeFields(skipped.eye, later, 4) && disjointProbeFields(submitted.eye, later, 4) &&
                submitted.refill == 9 && skipped.refill == 8,
            "A skipped draw cannot move the submitted origin or consume a refill turn");
    require(!submitted.select(1, 400, far, true, false) && submitted.eye == eye && !submitted.idle,
            "A larger target beside an active window must read the window's probes");
    require(submitted.select(1, 400, far, false, false), "A larger target takes over without a window");
    for (unsigned i = 0; i < 8; ++i)
        require(!submitted.select(2, 200, eye, false, false) && submitted.eye == far,
                "A smaller target preserves the leading origin while it waits");
    require(submitted.select(2, 200, eye, false, false) && submitted.eye == eye && !submitted.idle,
            "A smaller target can take over after eight missed lead draws");
}

void diffuseTextureMips() {
    using namespace raysynapse;
    using glm::vec3;
    using render::Format;
    render::Scene scene;
    render::Material material;
    material.albedo = 0;
    material.orm = 1;
    scene.textures.push_back({"paint", 2, 1, 2, Format::srgb8, {0, 0, 0, 255, 255, 255, 255, 255, 188, 0, 255, 255}});
    scene.textures.push_back({"surface", 1, 1, 1, Format::rgba8, {255, 255, 0, 255}});
    const auto value = [&](float metal, bool enabled = true, bool unlit = false) {
        return gpu::detail::diffuseReflectance(scene, material, vec3(1, .2f, .5f), metal, unlit, enabled);
    };
    const vec3 paint(.5028865f, 0.f, .5f);
    require(value(1, false) == vec3(0), "Disabled hits keep the metallic factor");
    require(glm::length(value(1) - paint) < 1.e-5f, "Read the sRGB tail in linear light and the blue channel as metal");
    require(value(1, true, true) == vec3(0), "Unlit paint returns no diffuse light");
    scene.textures[1].bytes[2] = 255;
    require(value(1) == vec3(0) && glm::length(value(.5f) - .5f * paint) < 1.e-5f, "Metallic edits modulate the live factor");
    material.shader = 0;
    require(value(.5f) == value(.5f, false), "A custom material owns its map semantics");
    material.shader = -1;
    scene.textures[1].format = Format::bc7;
    require(value(.5f) == value(.5f, false), "Do not combine a decoded colour with an unknown metallic map");
    material.orm = -1;
    auto& colour = scene.textures[0];
    colour.levels = 1;
    colour.bytes.resize(8);
    require(value(.5f) == value(.5f, false), "A partial mip chain has no representative texel");
    colour.levels = 2;
    require(value(.5f) == value(.5f, false), "A truncated chain cannot be read");
    material.albedo = -1;
    require(value(.5f) == value(.5f, false), "Constant materials keep their exact return");
}

void diffuseReservations() {
    using raysynapse::gpu::detail::DiffuseReservation;
    DiffuseReservation kept;
    kept.fitTrees(kept.trees / 4, 128);
    kept.fitGrid(kept.grid / 4);
    require(kept.bytes() == 320u * 1024, "A small scene needs only the initial tree and grid blocks");
    auto packet = kept;
    packet.fitTrees(kept.trees / 4 + 1, 128);
    require(packet.trees == 2 * kept.trees && packet.grid == kept.grid, "Grow only the part that overflowed");
    packet.fitGrid(kept.grid / 4 + 1);
    require(packet.grid == 2 * kept.grid && kept.bytes() == 320u * 1024, "A dropped packet cannot advance either cursor");
    kept = packet;
    kept.fitTrees(0, 128);
    kept.fitGrid(1);
    require(kept.bytes() == packet.bytes(), "A smaller view or repacking retains the committed space");

    for (unsigned draws : {1u, 128u, 512u, 513u, 1024u, 1025u, 1537u, 2048u}) {
        const auto limit = (12u << 20) * (1 + (draws - 1) / 512);
        DiffuseReservation full;
        full.fitTrees(limit / 4, draws);
        full.fitGrid((4u << 20) / 4);
        require(full.trees == limit && full.grid == (4u << 20), "Keep every previous draw tier, even non-power-of-two caps");
        for (bool grid : {false, true}) {
            try {
                if (grid)
                    full.fitGrid(full.grid / 4 + 1);
                else
                    full.fitTrees(limit / 4 + 1, draws);
                throw std::runtime_error("Diffuse growth exceeded the original limit");
            } catch (const std::length_error&) {
                require(full.bytes() == limit + (4u << 20), "Rejected growth leaves the old layout available");
            }
        }
    }
}

void diffuseTreeRelocation() {
    // Five half-unit triangles point along +X, -X, +Y, -Y and +Z. The
    // missing -Z site stays zero. Area samples land on triangles 2 and 4.
    constexpr unsigned base = 512;
    const auto packed = [](unsigned prefix) {
        const auto p = base + prefix;
        constexpr auto one = std::bit_cast<uint32_t>(1.f);
        std::vector<uint32_t> words(prefix, 0xabcdefu);
        words.insert(words.end(), {
            p + 25, p + 34, p + 51, p + 60, p + 69, 0, p + 34, p + 60, std::bit_cast<uint32_t>(2.5f),
            0, 0, 0, p + 78, one, one, one, 0, // Root at 9
            0, 0, 0, p + 43, 0, one, one, 2,   // Left leaf at 17
            0, 0, 0, 0, one, 0, 0, 0, one,
            0, 0, 0, 0, 0, one, 0, one, 0,
            0, 0, 0, p + 78, one, one, one, 3, // Right leaf at 43
            0, 0, 0, 0, 0, one, one, 0, 0,
            0, 0, 0, one, 0, 0, 0, 0, one,
            0, 0, 0, one, 0, 0, 0, one, 0,
        });
        return words;
    };
    auto old = packed(32);
    old.push_back(0xfedcbau); // The next tree must not be copied.
    for (unsigned prefix : {32u, 57u, 0u}) {
        std::vector<uint32_t> next(prefix, 0xabcdefu);
        const auto root = raysynapse::gpu::detail::copyDiffuseTree(old, base + 41, base, next);
        require(root == base + prefix + 9, "Wrong root after moving a diffuse mesh tree");
        require(next == packed(prefix), "Diffuse mesh relocation changed payloads or left stale addresses");
    }
}

void diffuseChanges() {
    using raysynapse::gpu::detail::ProbeChanges;
    using Box = ProbeChanges::Box;
    const auto box = [](unsigned id, float x, bool blocks = true) {
        const glm::vec3 lo(x, 0, 0);
        return Box{id, blocks, lo, lo + glm::vec3(1)};
    };
    const Box before[]{box(0, 9), box(2, 1), box(3, 5), box(6, 4), box(7, 2), box(8, 1, false)};
    const Box after[]{box(1, 3), box(2, 8), box(4, 6), box(5, 1, false)};
    const auto compare = [&](auto& a, auto& b, unsigned capacity) {
        ProbeChanges result;
        result.select(glm::vec3(0), capacity, unsigned(std::size(a)), [&](unsigned i) { return a[i]; },
                      unsigned(std::size(b)), [&](unsigned i) { return b[i]; });
        return result;
    };
    for (const auto& change : {compare(before, after, 12), compare(after, before, 12)})
        require(change.count == 4 && change.boxes[0].draw == 7 && change.boxes[1].draw == 1 &&
                    change.boxes[2].draw == 6 && change.boxes[3].draw == 3 && change.boxes[0].lo.x == 2,
                "Only the nearest four new or vanished rigid blockers spend mover rays");
    require(!compare(before, before, 12).count && !compare(before, after, 6).count && !compare(after, before, 6).count,
            "An unchanged or capped set never contributes a visibility sweep");
    require(!ProbeChanges::local(glm::vec3(0), glm::vec3(.1f)) && !ProbeChanges::local(glm::vec3(0), glm::vec3(4)) &&
                !ProbeChanges::local(glm::vec3(0), glm::vec3(1, -1, 1)) && ProbeChanges::local(glm::vec3(0), glm::vec3(3)),
            "Visibility sweeps have finite ordered local bounds");
}

// Trees of probe light that an edit leaves valid.
void diffuseEdits() {
    using namespace raysynapse;
    using namespace raysynapse::gpu::detail;
    using Range = render::SceneEdit::Range;
    render::Scene scene;
    scene.vertices.resize(20);
    scene.indices = {0, 1, 2, /* the mesh of draw 1 */ 5, 6, 7, 6, 7, 9, /* a simpler version beside it */ 5, 7, 9, /* another mesh */ 10, 11, 12};
    scene.levelIndices = {5, 6, 9};
    scene.draws = {{0, 0, 0, 3, {}, {}}, {0, 0, 3, 6, {}, {}}, {0, 0, 12, 3, {}, {}}};
    scene.levels = {{1, 0, 3, .2f}};
    const render::MeshLevel simple[]{{9, 3, .1f}};
    const auto of = [&](unsigned id, const DiffuseDetail& detail, float tolerance) {
        return diffuseUse(scene, diffuseSource(scene, id, detail, tolerance), scene.draws[id]);
    };
    const auto whole = of(1, {}, 0), beside = of(1, {simple}, .1f), apart = of(1, {}, .2f);
    const auto probe = [&](unsigned id, const DiffuseDetail& detail, float tolerance) {
        const auto mesh = diffuseSource(scene, id, detail, tolerance);
        return ProbeRange{id, unsigned(mesh.indices.size()), mesh.first, mesh.apart};
    };
    const auto level = probe(1, {}, .2f), style = probe(1, {simple}, .1f);
    std::vector<std::uint32_t> packed;
    const ProbeRange mixed[]{probe(0, {}, 0), level, probe(2, {}, 0)};
    require(packProbeIndices(scene, mixed, packed) && packed == std::vector<std::uint32_t>{0, 1, 2, 5, 6, 9, 10, 11, 12},
            "Probe hit indices preserve the selected levels and primitive order");
    require(level != style && packProbeIndices(scene, {&style, 1}, packed) && packed == std::vector<std::uint32_t>{5, 7, 9},
            "A different mesh selection invalidates the probe hierarchy");
    const ProbeRange duplicate[]{style, level};
    require(!packProbeIndices(scene, duplicate, packed), "Each probe instance needs one mesh");
    for (const ProbeRange invalid : {ProbeRange{1, 3, UINT64_MAX, true}, ProbeRange{1, 4, 0, false},
                                     ProbeRange{1, PROBE_INDEX_LIMIT + 3, 0, true}, ProbeRange{3, 3, 0, false}})
        require(!packProbeIndices(scene, {&invalid, 1}, packed), "Reject an invalid probe span");
    scene.levelIndices[2] = 20;
    require(!packProbeIndices(scene, mixed, packed), "A missing probe vertex rejects the entire selection");
    scene.levelIndices[2] = 9;
    const ProbeRange newLevel[]{mixed[0], style, mixed[2]};
    const ProbeRange differentStream[]{mixed[0], {1, 3, 0, false}, mixed[2]};
    require(sameProbeSelection(mixed, mixed) && !sameProbeSelection(mixed, newLevel) &&
                !sameProbeSelection(mixed, differentStream) && !sameProbeSelection(mixed, {}) &&
                !sameProbeSelection(mixed, std::span(mixed).first(2)),
            "A changed LOD, index stream or blocker set must fall back instead of tracing stale geometry");
    scene.deform.firstDraw = 2;
    require(!packProbeIndices(scene, mixed, packed), "Deforming blockers cannot enter a rigid probe hierarchy");
    scene.deform.firstDraw = UINT32_MAX;
    {
        render::Scene large;
        large.draws.resize(2);
        large.vertices.resize(3);
        large.levelIndices.resize(PROBE_INDEX_LIMIT);
        const ProbeRange fits[]{{0, PROBE_INDEX_LIMIT - 3, 0, true}, {1, 3, 0, true}};
        const ProbeRange over[]{{0, PROBE_INDEX_LIMIT, 0, true}, {1, 3, 0, true}};
        require(packProbeIndices(large, fits, packed) && packed.size() == PROBE_INDEX_LIMIT,
                "The full rigid probe triangle budget fits across draws");
        require(!packProbeIndices(large, over, packed), "One extra triangle rejects all draws even if each range fits");
    }
    require(whole.firstVertex == 5 && whole.lastVertex == 9 && whole.list.first == 3 && whole.list.count == 6 && !whole.apart, "The mesh itself");
    require(beside.list.first == 9 && beside.list.count == 3 && beside.whole.first == 3 && !beside.apart, "A simpler version among the triangles of the scene");
    require(apart.apart && !apart.list.count && apart.whole.count == 6 && apart.lastVertex == 9, "One in the list of its own");
    const auto vertices = [](const DiffuseUse& use, Range r) { return diffuseKept(use, {.vertices = {&r, 1}}, false); };
    const auto indices = [](const DiffuseUse& use, Range r) { return diffuseKept(use, {.indices = {&r, 1}}, false); };
    for (const auto& use : {whole, beside, apart}) {
        require(diffuseKept(use, {}, false), "Materials and places change no tree");
        require(vertices(use, {0, 5}) && vertices(use, {10, 10}) && vertices(use, {7, 0}), "Nor do the vertices of others");
        require(!vertices(use, {0, 6}) && !vertices(use, {9, 1}) && !vertices(use, {7, 1}) && !vertices(use, {0, UINT32_MAX}), "Its own do, up to the first and the last");
        require(indices(use, {0, 3}) && indices(use, {12, 3}) && indices(use, {4, 0}), "The triangles of others leave it alone");
        require(!indices(use, {0, 4}) && !indices(use, {8, 1}), "Those of its mesh do not");
    }
    require(indices(whole, {9, 3}) && !indices(beside, {11, 1}), "A simpler version counts only where it was used");
    require(diffuseKept(whole, {}, true) && diffuseKept(beside, {}, true) && !diffuseKept(apart, {}, true), "Nobody names a change of Scene::levelIndices");
    const Range several[]{{0, 2}, {15, 1}, {6, 1}};
    require(!diffuseKept(whole, {.vertices = several}, false), "Every range counts");
    // Clusters have their own positions. The mesh still determines how round they are.
    const render::clusters::Data data;
    const auto cut = diffuseUse(scene, {{}, &data, .1f, true}, scene.draws[1]);
    require(!cut.apart && !cut.list.count && cut.whole.count == 6 && diffuseKept(cut, {}, true) && !vertices(cut, {5, 1}), "A cut of clusters");
    scene.draws[2].firstIndex = 14;
    const auto lost = diffuseUse(scene, diffuseSource(scene, 2, {}, 0), scene.draws[2]);
    require(diffuseKept(lost, {}, true) && vertices(lost, {0, 20}), "A mesh outside the scene has nothing to follow");
}

// Dynamic diffuse light traces the coarsest level of a mesh within its error limit, from any source of
// levels.
void diffuseMeshes() {
    using namespace raysynapse;
    using namespace raysynapse::gpu::detail;
    render::Scene scene;
    for (const glm::vec3 p : {glm::vec3(0), {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 1}})
        scene.vertices.push_back({.position = p});
    scene.indices = {0, 1, 2, 0, 2, 3, 0, 3, 4, 1, 2, 3, 2, 3, 4, /* a copy of its own */ 4, 3, 2};
    render::Draw draw{0, 0, 0, 15, glm::vec3(0), glm::vec3(1)};
    scene.draws = {draw, draw};
    scene.levelIndices = {0, 1, 3, 1, 3, 4, 0, 3, 4};
    scene.levels = {{1, 0, 6, .05f}, {1, 6, 3, .2f}};
    const auto first = [](const DiffuseSource& s) { return s.indices.empty() ? 99u : s.indices[0] * 100 + s.indices[1] * 10 + s.indices[2]; };
    require(first(diffuseSource(scene, 0, {}, .1f)) == 12 && diffuseSource(scene, 0, {}, .1f).indices.size() == 15,
            "A mesh without simpler versions stands for itself");
    require(first(diffuseSource(scene, 1, {}, .1f)) == 13 && first(diffuseSource(scene, 1, {}, .2f)) == 34 &&
                diffuseSource(scene, 1, {}, .01f).indices.size() == 15 && diffuseSource(scene, 1, {}, 0).indices.size() == 15,
            "Each version waits until its error is allowed");
    const render::MeshLevel mine[]{{0, 3, .02f}, {900, 3, .03f}};
    require(first(diffuseSource(scene, 1, {mine, 15}, .2f)) == 432, "The versions of a DrawStyle come first and stay inside the scene");
    require(!diffuseSource(scene, 1, {mine, 900}, .2f).indices.empty(), "Without them those of the scene follow");
    scene.draws[0].firstIndex = 9;
    require(!diffuseSource(scene, 0, {}, 0).valid, "A mesh outside the scene is left out");
    scene.draws[0].firstIndex = 0;
    // Two triangles, and one that replaces them within .05.
    auto data = std::make_shared<render::clusters::Data>();
    data->head = {.origin = glm::vec3(-1), .step = .5f, .roots = 2, .depth = 1, .pages = 1, .clusters = 2, .triangles = 2};
    data->records = {{.error = .05f, .count = render::clusters::GROUP | 1}, {.error = (std::numeric_limits<float>::max)(), .count = render::clusters::GROUP | 1, .at = 1}};
    const auto cluster = [&](unsigned slot, float error, std::initializer_list<unsigned> triangles, std::initializer_list<glm::uvec3> corners) {
        render::clusters::Cluster c{.error = error, .size = unsigned(triangles.size()) | unsigned(corners.size()) << 16,
                                    .corner = unsigned(data->words.size()), .finer = slot ? 0u : render::clusters::NONE};
        for (const auto n : corners)
            data->words.insert(data->words.end(), {n.x | n.y << 21, n.y >> 11 | n.z << 10, 0, 0, 0, 0, 0});
        c.triangle = unsigned(data->words.size());
        data->words.insert(data->words.end(), triangles);
        std::memcpy(data->words.data() + 16 * slot, &c, sizeof(c));
    };
    data->words.resize(32);
    cluster(0, 0, {0x020100, 0x030200}, {{2, 2, 2}, {4, 2, 2}, {2, 4, 2}, {2, 2, 4}});
    cluster(1, .05f, {0x020001}, {{2, 2, 2}, {4, 2, 2}, {2, 4, 4}});
    data->pages = {0, unsigned(data->words.size())};
    render::clusters::check(*data);
    scene.clusters.meshes = {data};
    scene.clusters.draws = {0, 0};
    const auto corners = [&](float tolerance, bool mirrored = false) {
        const auto source = diffuseSource(scene, 0, {}, tolerance);
        const auto cut = diffuseCut(source);
        const auto out = diffuseCorners(scene, source, cut, mirrored);
        require(out.size() == 3 * diffuseTriangles(source, cut), "Room is counted before the corners are read");
        return out;
    };
    using Corners = std::vector<glm::vec3>;
    require(corners(.04f) == Corners{glm::vec3(0), {1, 0, 0}, {0, 1, 0}, glm::vec3(0), {0, 1, 0}, {0, 0, 1}}, "A cut of the clusters");
    require(corners(.13f) == Corners{{1, 0, 0}, glm::vec3(0), {0, 1, 1}} && corners(.13f, true) == corners(.13f),
            "A coarser cut keeps its winding, also in a mirrored draw");
    require(corners(0).size() == 15 && corners(0, true)[1] == glm::vec3(0, 1, 0), "The indices of a mirrored draw turn back");
    require(diffuseSource(scene, 0, {.clusters = render::clusters::NONE}, .13f).clusters == data.get() &&
                diffuseSource(scene, 0, {}, .13f).error == diffuseSource(scene, 0, {}, .24f).error,
            "Copies of about one size share a cut");
    {
        // The two fine triangles are in a file, so the light uses the resident level.
        struct Nowhere final : render::clusters::Source {
            void ask(std::uint64_t, std::uint32_t) override {}
            State take(std::uint64_t, std::vector<std::uint32_t>&) override { return State::none; }
            void drop(std::uint64_t) override {}
            [[nodiscard]] std::string error() const override { return {}; }
        };
        auto far = std::make_shared<render::clusters::Data>(*data);
        const auto coarse = render::clusters::cluster(data->page(0), 1);
        far->head.pages = 2;
        far->words.assign(data->words.begin() + 16, data->words.begin() + 32);
        far->words.insert(far->words.end(), data->words.begin() + coarse.corner, data->words.end());
        auto moved = coarse;
        moved.corner = 16, moved.triangle = 16 + coarse.triangle - coarse.corner, moved.finer = 1;
        std::memcpy(far->words.data(), &moved, sizeof(moved));
        far->pages = {0, unsigned(far->words.size()), unsigned(far->words.size())};
        far->records[0].to = 1, far->records[1].at = 0;
        far->source = std::make_shared<Nowhere>();
        far->away = {{}, {.at = 4, .words = 60, .clusters = 1}};
        far->above = {.first = {0, 0, 1}, .pages = {0}};
        render::clusters::check(*far);
        scene.clusters.meshes = {far};
        require(!far->here(1) && corners(.04f) == corners(.13f) && corners(.04f).size() == 3,
                "Detail that waits in a file leaves the light the finest version that is here");
        scene.clusters.meshes = {data};
    }
    scene.clusters.draws = {};
    require(diffuseSource(scene, 0, {.clusters = 0}, .13f).clusters == data.get(), "A DrawStyle names the clusters of a draw");
    // Thin walls keep both sides, and a lamp keeps its area. The scale of the draw counts.
    draw.maximum = {4, 3, .1f};
    const glm::mat4 one(1), two = glm::scale(one, glm::vec3(2));
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-6f; };
    static_assert(DIFFUSE_ERROR == .09375f);
    require(near(diffuseTolerance(draw, one, DIFFUSE_ERROR, false), .05f) && near(diffuseTolerance(draw, one, .02f, false), .02f) &&
                near(diffuseTolerance(draw, two, DIFFUSE_ERROR, false), .046875f) && near(diffuseTolerance(draw, one, DIFFUSE_ERROR, true), .0125f) &&
                diffuseTolerance(draw, one, 0, false) == 0,
            "How far a version may stray");
    draw.maximum.z = 0;
    require(near(diffuseTolerance(draw, one, DIFFUSE_ERROR, false), DIFFUSE_ERROR), "A card has no other side");
}

// The two faces must cover exactly the rectangle that the point rays sample.
void panelFaces() {
    using namespace raysynapse;
    using namespace raysynapse::gpu::detail;
    render::Scene scene;
    for (const glm::vec3 p : {glm::vec3(-2, 1, 3), {2, 1, 3}, {-2, 4, 3}, {2, 4, 3}})
        scene.vertices.push_back({.position = p});
    const render::Draw draw{0, 0, 0, 6, {-2, 1, 3}, {2, 4, 3}};
    const glm::mat3 basis(glm::vec3(0, 2, 0), glm::vec3(-3, 0, 0), glm::vec3(0, 0, 1));
    const auto accepts = [&](std::array<std::uint32_t, 6> indices) {
        return rectangularPanel(scene, {indices}, draw, basis, 2);
    };
    require(accepts({0, 1, 3, 0, 3, 2}) && accepts({0, 1, 2, 1, 3, 2}), "Either diagonal can split a panel");
    require(!accepts({0, 1, 3, 0, 1, 2}), "Overlapping halves can have the right total area");
    require(!accepts({0, 1, 3, 0, 2, 3}), "Both panel triangles must face the same way");
    require(!accepts({0, 1, 3, 0, 3, 3}) && !accepts({0, 1, 3, 0, 3, 4}), "Degenerate or missing panel corner");
    const std::uint32_t indices[]{0, 1, 3, 0, 3, 2};
    const DiffuseSource mesh{indices};
    const render::clusters::Data clusters;
    require(!rectangularPanel(scene, {mesh.indices.first(3)}, draw, basis, 2) &&
                !rectangularPanel(scene, {indices, &clusters}, draw, basis, 2) &&
                !rectangularPanel(scene, {indices, nullptr, 0, false}, draw, basis, 2),
            "The selected mesh must supply two valid triangles");
    require(!rectangularPanel(scene, mesh, draw, basis, 3) && !rectangularPanel(scene, mesh, draw, basis, 1),
            "A panel needs a valid axis with zero thickness");
    auto invalid = basis;
    invalid[1].y = .25f;
    require(!rectangularPanel(scene, mesh, draw, invalid, 2), "Sheared panel");
    invalid[1] = glm::vec3(0);
    require(!rectangularPanel(scene, mesh, draw, invalid, 2), "Collapsed panel");
    invalid[1].x = std::numeric_limits<float>::infinity();
    require(!rectangularPanel(scene, mesh, draw, invalid, 2), "Nonfinite panel transform");
    scene.vertices[3].position.x = 1;
    require(!rectangularPanel(scene, mesh, draw, basis, 2), "One corner lies inside the bounding rectangle");
}

void panelTranslation() {
    using namespace raysynapse;
    using gpu::detail::PanelTranslation;
    using glm::vec3;
    render::FrameView view;
    view.reset = false;
    const vec3 centre(4, -5, 6), step(.5f, -1, 0), radius(.25f, .5f, .125f);
    const std::array now{centre - radius, centre + radius};
    const std::array before{now[0] - step, now[1] - step};
    render::Instance box{};
    box.previous = glm::mat4(1);
    box.world = glm::translate(box.previous, step);
    const auto stationary = render::Instance{.world = box.previous, .previous = box.previous};
    const auto moving = [&](PanelTranslation& motion) { motion.observe(1, box, true, true, 3, 3, before, now); };

    // Keep an unrelated shape on either side. The current centre need not coincide with the instance origin.
    constexpr unsigned at = 36 + 48;
    std::array<std::uint32_t, 36 + 3 * 48> grid;
    grid.fill(0x7fc00000u); // A missing bound reads as NaN.
    grid[0] = 3;
    grid[3] = 1;
    grid[7] = grid[11] = grid[12] = 0;
    for (unsigned k = 0; k < 3; ++k)
        grid[at + k] = std::bit_cast<std::uint32_t>(centre[k]);
    PanelTranslation active(view, true);
    active.observe(0, stationary, false, true, 3, 3, now, now);
    moving(active);
    auto stopped = active, two = active;
    active.observe(2, stationary, true, true, 3, 3, now, now);
    auto packed = grid;
    active.write(packed);
    require(packed[11] == 2, "The translated shape uses a one-based slot");
    const auto read = [&](unsigned i) { return std::bit_cast<float>(packed[i]); };
    for (unsigned k = 0; k < 3; ++k) {
        require(read(at + 45 + k) == centre[k] - step[k], "Previous centre of the moving box");
        for (int phase = -2; phase <= 1; ++phase) {
            const float p = centre[k] + float(phase) * step[k];
            require(read(13 + k) < p - radius[k] && read(32 + k) > p + radius[k], "Cull bounds cover all four box poses");
        }
        packed[at + 45 + k] = grid[at + 45 + k];
        packed[13 + k] = grid[13 + k];
        packed[32 + k] = grid[32 + k];
    }
    packed[11] = grid[11];
    require(packed == grid, "Translation left the other shapes and header words intact");

    const auto untouched = [&](const PanelTranslation& motion) {
        auto output = grid;
        motion.write(output);
        return output == grid;
    };
    for (auto mask : {2, 255}) {
        PanelTranslation changed(view, true);
        changed.observe(1, box, true, true, 3, std::uint8_t(mask), before, now);
        require(untouched(changed), "The moving draw just began casting or has no history");
    }
    PanelTranslation open(view, true), posed(view, true), noncaster(view, true);
    open.observe(1, box, false, true, 3, 3, before, now);
    posed.observe(1, box, true, false, 3, 3, before, now);
    noncaster.observe(1, box, true, true, 2, 2, before, now);
    require(untouched(open) && untouched(posed) && untouched(noncaster), "Only a rigid shadow-casting solid can move");
    stopped.observe(2, stationary, true, true, 2, 3, now, now);
    require(untouched(stopped), "A stationary draw stopped casting after the moving box was selected");
    two.observe(2, box, true, true, 3, 3, before, now);
    require(untouched(two), "Two translated boxes");
    PanelTranslation stale(view, true);
    stale.observe(1, box, true, true, 3, 3, now, now);
    require(untouched(stale), "Previous bounds disagree with the translation");
    auto rotated = box;
    rotated.world[0].x = rotated.world[1].y = -1;
    PanelTranslation turning(view, true);
    turning.observe(1, rotated, true, true, 3, 3, before, now);
    require(untouched(turning), "Matching bounds do not prove a pure translation");
    PanelTranslation reset(view, false);
    moving(reset);
    require(untouched(reset), "No box history after a change of resident draws");
    view.reset = true;
    PanelTranslation cut(view, true);
    moving(cut);
    require(untouched(cut), "No box history after a camera cut");
    grid[7] = 1;
    require(untouched(active), "The local light list owns the upper bound words");
    grid[7] = 0;
    grid[3] = 2;
    require(untouched(active), "A second emitter owns the lower bound words");
}

// A scene with more draws than the diffuse light can trace keeps the large ones near the camera, and the walls
// around every light.
void diffuseSets() {
    using namespace raysynapse::gpu::detail;
    std::vector<DiffuseCandidate> all;
    const auto box = [&](glm::vec3 center, glm::vec3 size, float glow = 0) {
        all.push_back({.draw = unsigned(all.size() * 3), .low = center - size * .5f, .high = center + size * .5f, .glow = glow});
        return unsigned(all.size()) - 1;
    };
    const auto has = [](const DiffuseSet& set, unsigned i) { return std::ranges::binary_search(set.taken(), i); };
    const auto dark = [](const DiffuseSet& set, unsigned i) {
        return set.dark(std::size_t(std::ranges::lower_bound(set.taken(), i) - set.taken().begin()));
    };
    // A hundred bolts beside the camera, the ground far below it, and a closed room with a lamp on the ground.
    for (int i = 0; i < 100; ++i)
        box({float(i % 10) * .1f, 18, float(i / 10) * .1f}, glm::vec3(.05f));
    const unsigned ground = unsigned(all.size());
    for (int i = 0; i < 100; ++i)
        box({float(i % 10) * 4 - 18, -.1f, float(i / 10) * -4}, {4, .2f, 4});
    const unsigned lamp = box({30, 1.5f, -30}, glm::vec3(.3f), 5), walls = lamp + 1;
    for (int axis = 0; axis < 3; ++axis)
        for (const float side : {-1.5f, 1.5f}) {
            glm::vec3 at(30, 1.5f, -30), size(3);
            at[axis] += side, size[axis] = .1f;
            box(at, size);
        }
    const glm::vec3 eye(0, 18, 0);
    DiffuseSet set;
    set.choose(all, {}, eye, 1024);
    require(!set.limited() && set.taken().size() == all.size() && set.order().size() == all.size() && !dark(set, lamp), "Everything fits");
    set.choose(all, {}, eye, 128);
    require(set.limited() && set.taken().size() == 128 && std::ranges::is_sorted(set.taken()), "As many as there is room for, in order");
    unsigned seen = 0;
    for (unsigned i = 0; i < 100; ++i)
        seen += has(set, ground + i);
    require(seen == 100, "The ground counts more than what is small and near");
    require(has(set, lamp) && !dark(set, lamp), "A lamp far away shines");
    for (unsigned i = 0; i < 6; ++i)
        require(has(set, walls + i), "And has its walls");
    std::vector<unsigned> order(set.order().begin(), set.order().end());
    std::ranges::sort(order);
    require(order.front() == 0 && order.back() == 127 && std::ranges::adjacent_find(order) == order.end(), "Each has one place in the order");
    // The same selection, unless the camera travels or something moves permanently.
    const std::vector<unsigned> first(set.taken().begin(), set.taken().end());
    all[ground].low.y -= .01f;
    set.choose(all, {}, eye + glm::vec3(1, 0, 0), 128);
    require(std::ranges::equal(first, set.taken()), "A step keeps the choice");
    for (const float reach : {1.4f, 3.f})
        for (int i = 0; i < 200; ++i) {
            set.choose(all, {}, eye + glm::vec3(reach * std::sin(float(i) * .3f), 0, 0), 128);
            require(reach > 2 || std::ranges::equal(first, set.taken()), "A camera that sways changes nothing");
            // A camera that moves back and forth exchanges bolts, never the ground or the walls of
            // the lamp.
            for (unsigned k = ground; k < all.size(); ++k)
                require(has(set, k), "What counts stays");
            require(!dark(set, lamp), "The lamp stays on");
        }
    // Without capacity for its walls the lamp is skipped.
    DiffuseSet small;
    small.choose(all, {}, {30, 1.5f, -28}, 5);
    require(small.taken().size() == 5 && (!has(small, lamp) || dark(small, lamp)), "No light without its walls");
    // The same when the triangles of a wall did not fit, or of something behind it.
    require(!DiffuseSet::walled(std::span(all).subspan(walls, 1), all[lamp]) && DiffuseSet::walled(std::span(all).subspan(ground, 1), all[lamp]) &&
                DiffuseSet::walled({}, all[lamp]),
            "A wall that is missing puts the lamp out");
    all[walls].blocks = false;
    require(DiffuseSet::walled(std::span(all).subspan(walls, 1), all[lamp]), "A pane does not");
    all[walls].blocks = true;
    // A light without a mesh keeps its walls too.
    all[lamp].glow = 0;
    DiffuseSet lights;
    const glm::vec3 place(30, 1.5f, -30);
    lights.choose(all, {&place, 1}, {0, 18, 40}, 24);
    for (unsigned i = 0; i < 6; ++i)
        require(has(lights, walls + i), "The walls of a local light");
}

// Every use of a part must request it. A missing part would omit its light or shadow.
void cameraVersions() {
    using namespace raysynapse::gpu::detail;
    Constants still{};
    still.vp = glm::perspectiveRH_ZO(1.f, 1.f, .1f, 100.f);
    // Two fitted sun cascades of one page. Three lamps have no pages.
    constexpr uint32_t source = 11, stride = 20;
    std::vector<uint32_t> table(source + 12 + 2 * stride, 0);
    table[4] = source;
    table[6] = 3;
    table[7] = stride;
    table[source] = 3;
    table[source + 1] = 2;
    table[source + 4] = 1;
    table[source + 12 + 19] = table[source + 12 + stride + 19] = 1;
    const auto parts = [&](auto&& change, bool bodies = false, bool lamps = false, bool coats = false, bool fog = false,
                           bool probes = false, bool weather = false, bool air = false, bool flash = false) {
        auto frame = still;
        auto words = table;
        change(frame, words);
        const std::span<const uint32_t> pages = words;
        return cameraParts(frame, &pages, bodies, lamps, coats, fog, probes, weather, air, flash);
    };
    const auto one = [&](auto&& change) { return parts([&](Constants& f, std::vector<uint32_t>&) { change(f); }); };
    const auto listed = [&](auto&& change) { return parts([&](Constants&, std::vector<uint32_t>& w) { change(w); }); };
    require(one([](auto&) {}) == 0, "A plain frame needs no optional part");
    require(one([](auto& f) { f.finishBloom.y = 6; }) == PART_RARE, "Inspection view");
    require(one([](auto& f) { f.finishBloom.y = 5; }) == 0, "Finish views read the picture afterwards");
    require(one([](auto& f) { f.finishBloom.y = 9; }) == 0 && one([](auto& f) { f.finishBloom.y = 33; }) == 0,
            "The other layers have programs of their own");
    for (const auto& entry : raysynapse::gpu::pictureLayers()) {
        const auto layer = entry.layer;
        const unsigned parts = raysynapse::gpu::detail::layerParts(PART_ALL, int(layer));
        const bool surface = int(layer) > raysynapse::gpu::Finish::layers && int(layer) < int(raysynapse::gpu::PictureLayer::light);
        const unsigned extra = layer == raysynapse::gpu::PictureLayer::clusters ? PART_CLUSTERS : 0u;
        require(parts == (surface ? PART_RARE | PART_COATS | PART_DETAIL | PART_CUTAWAYS | PART_SURFACE | PART_LAYERS | extra
                          : layer == raysynapse::gpu::PictureLayer::light || layer == raysynapse::gpu::PictureLayer::faults ? PART_ALL | PART_LAYERS : 0u),
                "A layer of the surfaces has no light in its program");
    }
    require((PART_ALL & PART_CLUSTERS) == 0 && (surfaceParts(PART_CLUSTERS) & PART_CLUSTERS) == 0,
            "The finished picture and reflection pass never carry the cluster layer");
    {
        const auto dir = raysynapse::gpu::test::temporaryFolder("raysynapse-cluster-layer-obstacle-tests");
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        raysynapse::gpu::Quality q;
        q.photometric = true;
        q.shadowPages = 1;
        q.virtualGeometry = 16;
        raysynapse::render::Scene empty;
        const auto has = [](const char* text, std::string_view needle) {
            return text && std::string_view(text).find(needle) != std::string_view::npos;
        };
        // Every API gives the same reason for the objects that it cannot test.
        q.occlusionCulling = true;
        const auto hidden = [&](auto change) {
            auto other = q;
            change(other);
            return raysynapse::gpu::detail::cullingObstacle(other, empty, dir);
        };
        for (const auto& [set, name] : {std::pair{&raysynapse::gpu::Quality::directionalRefinement, "Quality::directionalRefinement"},
                                        std::pair{&raysynapse::gpu::Quality::jointFiltering, "Quality::jointFiltering"},
                                        std::pair{&raysynapse::gpu::Quality::differentialMotion, "Quality::differentialMotion"},
                                        std::pair{&raysynapse::gpu::Quality::sampleCutouts, "Quality::sampleCutouts"}})
            require(has(hidden([&](auto& other) { other.*set = true; }), name), "A setting in the way of culling must be named");
        require(has(hidden([](auto& other) { other.shadowPages = 0, other.differentialMotion = true; }), "Quality::shadowPages"),
                "Missing shadow pages come first");
        const auto file = [&](const std::string& name) { return dir / (name + raysynapse::gpu::detail::programEnding); };
        const auto culling = raysynapse::gpu::passes::programs::cullingFiles();
        const auto unstaged = [&] { return has(hidden([](auto&) {}), "raysynapse_stage_occlusion_culling"); };
        for (const auto& name : culling) {
            require(unstaged(), "Missing culling shaders must be named");
            std::ofstream(file(name)) << "";
        }
        require(!hidden([](auto&) {}), "Staged culling shaders pass");
        for (const auto& name : culling) {
            std::filesystem::remove(file(name));
            require(unstaged(), "One missing culling shader must be named");
            std::ofstream(file(name)) << "";
        }
        for (const auto& name : culling)
            std::filesystem::remove(file(name));
        q.occlusionCulling = false;
        // Without any one of its programs nothing draws from clusters, and the reason names the call that stages it. The files have
        // the ending of this build, and their names are those of each API.
        for (const auto& traits : {raysynapse::gpu::d3d12::sceneTraits, raysynapse::gpu::vk::sceneTraits(true), raysynapse::webgpu::sceneTraits})
            for (const bool baked : {false, true}) {
                q.bakedLight = baked;
                const auto missing = [&] { return raysynapse::gpu::detail::geometryObstacle(q, empty, dir, traits); };
                const auto names = raysynapse::gpu::passes::programs::clusterFiles({.quality = q, .traits = traits});
                for (const auto& name : names) {
                    require(has(missing(), "raysynapse_stage_"), "Missing cluster shaders must be refused upfront");
                    std::ofstream(file(name)) << "";
                }
                require(!missing(), "Staged cluster shaders pass");
                for (const auto& name : names) {
                    std::filesystem::remove(file(name));
                    require(has(missing(), name.starts_with("baked-") ? "raysynapse_stage_baked_light" : "raysynapse_stage_virtual_geometry"),
                            "One missing cluster shader must be refused upfront");
                    std::ofstream(file(name)) << "";
                }
                for (const auto& name : names)
                    std::filesystem::remove(file(name));
            }
        std::filesystem::remove_all(dir);
    }
    require(one([](auto& f) { f.reserved[0].y = 1; }) == PART_RARE, "Light meter");
    require(one([](auto& f) { f.reserved[1].z = 1; }) == PART_RARE, "Filtered normals");
    require(one([](auto& f) { f.pointIntensity = {0, 0, .1f, 7}; }) == PART_RARE, "Built-in point light");
    require(one([](auto& f) { f.pointIntensity.w = 7; }) == 0, "The last component is a time, not light");
    require(one([](auto& f) { f.vp = glm::orthoRH_ZO(-1.f, 1.f, -1.f, 1.f, .1f, 100.f); }) == PART_RARE,
            "Parallel camera");
    for (float mode : {-1.f, 2.f, 3.f, 6.f, 7.f})
        require(one([&](auto& f) { f.occlusion.y = mode; }) == PART_REFLECT, "Reflections");
    require(one([](auto& f) { f.occlusion.y = -2; }) == (PART_REFLECT | PART_LAMP_LISTS),
            "The tiles are those of the main eye, not of a mirrored one");
    require(one([](auto& f) { f.reserved[3].z = 1; }) == PART_LAMP_LISTS, "A receiver on its triangle's plane");
    require(parts([](auto&, auto&) {}, false, true) == PART_LAMP_LISTS, "A lamp list without tiles for everyone");
    require(one([](auto& f) { f.occlusion = {1, 1, 64, 64}; }) == PART_EFFECTS, "Ambient occlusion alone has no reflections");
    require(one([](auto& f) { f.fog = {1, 1, 1, .01f}; }) == PART_EFFECTS && one([](auto& f) { f.fog = {1, 1, 1, 0}; }) == 0,
            "Fog by distance");
    require(one([](auto& f) { f.probes.center.w = 1; }) == PART_EFFECTS, "The reflection box of a room");
    require(parts([](auto&, auto&) {}, false, false, true) == PART_COATS, "A surface with a clear coat or grain");
    require(parts([](auto&, auto&) {}, false, false, false, true) == PART_EFFECTS, "Volumetric fog");
    require(parts([](auto&, auto&) {}, false, false, false, false, true) == PART_PROBES, "Probe light");
    require(parts([](auto&, auto&) {}, false, false, false, false, false, true) == (PART_WEATHER | PART_AIR), "Wet or snowy ground");
    require(parts([](auto&, auto&) {}, false, false, false, false, false, false, true) == PART_AIR, "The air of an open sky");
    for (const bool sky : {false, true})
        for (const bool weather : {false, true}) {
            const auto asked = parts([](auto&, auto&) {}, true, true, true, true, true, weather, sky || weather);
            require((asked & ~(PART_ALL | wholeAir(sky, weather))) == 0 && (sky || weather || wholeAir(sky, weather) == 0),
                    "The whole program holds the air and the weather that a frame can ask for, and in a game without them neither");
        }
    require(parts([](auto&, auto&) {}, false, false, false, false, false, false, true, true) == (PART_AIR | PART_FLASH), "A bolt that shines");
    require((PART_ALL & PART_FLASH) == 0 && (surfaceParts(PART_FLASH) & PART_FLASH) == 0, "No other frame pays for it, nor does the reflection pass");
    require((PART_ALL & PART_AIR) == 0 && (surfaceParts(PART_AIR) & PART_AIR) && (layerParts(PART_AIR, 10) & PART_AIR), "A game without a sky never has its air");
    require((PART_ALL & PART_WEATHER) == 0 && (surfaceParts(PART_WEATHER) & PART_WEATHER) && (layerParts(PART_WEATHER, 10) & PART_WEATHER),
            "A dry frame never has the weather, and a wet one shows it in reflections and layers");
    require(one([](auto& f) { f.finishBloom.w = 4; }) == PART_DETAIL && one([](auto& f) { f.finishBloom.w = 3; }) == 0,
            "A view that rebuilds fine detail");
    for (float width : {1.f, -1.f, -2.f})
        require(one([&](auto& f) { f.reserved[3].w = width; }) == PART_DETAIL, "Widened thin features");
    require(one([](auto& f) { f.reserved[0].x = 2; }) == PART_SPOTS && one([](auto& f) { f.reserved[0].x = 1; }) == 0,
            "Spots without shadows have their own loop");
    require(one([](auto& f) { f.bounce = {1, 1.5f, 0, 8}; }) == PART_BOUNCE, "Bounce map");
    require(one([](auto& f) { f.cutaways[0].place.w = 1; }) == PART_CUTAWAYS, "A soft hole");
    require(one([](auto& f) { f.contact = {8, 640, 1, 0}; }) == PART_CONTACT, "Contact shadows of the sun");
    require(one([](auto& f) { f.contact = {8, 640, 0, 360}; }) == PART_CONTACT_LAMPS, "And those of lamps at night");
    require(one([](auto& f) { f.bounce = {1, 1.5f, 0, -40}; }) == 0 && one([](auto& f) { f.bounce = {0, 1.5f, 0, 8}; }) == 0 &&
                one([](auto& f) { f.bounce = {1, 0, 0, 8}; }) == 0,
            "A probe grid, no weight or no radius leaves the bounce map unread");
    raysynapse::gpu::Effects gather;
    gather.diffuseLight = raysynapse::gpu::DiffuseLight::probes;
    require(needsSunMap(table, gather, 0) && !needsSunMap(table, gather, 40),
            "Only an active grid replaces the sun gather. A requested grid can fall back");
    require(needsSunMap({}, gather, 40) && needsSunMap(std::span(table).first(4), gather, 40),
            "Without a sun table the single map still lights surfaces and fog");
    auto lampsOnly = table;
    lampsOnly[4] = 0;
    lampsOnly[5] = 9;
    require(needsSunMap(lampsOnly, gather, 40), "Lamp pages do not replace the sun map");
    gather.bounceRadius = 0;
    require(!needsSunMap(table, gather, 0), "No radius leaves the map unread with sun pages");
    gather.bounceRadius = 1;
    gather.indirect = 0;
    require(!needsSunMap(table, gather, 0), "No indirect lighting leaves the map unread with sun pages");
    require(listed([](auto& w) { w[4] = 0; }) == PART_RARE && listed([](auto& w) { w.clear(); }) == PART_RARE,
            "A sun without pages reads its single map");
    require(listed([](auto& w) { w[5] = 9; }) == PART_LAMP_PAGES && listed([](auto& w) { w[10] = 9; }) == PART_LAMP_PAGES,
            "The point light and the last lamp count");
    require(listed([](auto& w) { w[source + 4] = 0; }) == PART_SUN_PAGES, "Nested cascades use the general lookup");
    require(listed([](auto& w) { w[source + 12 + stride + 19] = 2; }) == PART_SUN_PAGES, "So does a refined last cascade");
    require(listed([](auto& w) { w[source + 1] = 5; }) == PART_SUN_PAGES && listed([](auto& w) { w.pop_back(); }) == PART_SUN_PAGES &&
                listed([](auto& w) { w.resize(source); }) == PART_SUN_PAGES,
            "So does a table that is not what fittedSun reads");
    // Four cascades and the two wide maps are six faces. Without the mark six are too many.
    const auto six = [&](uint32_t mark) {
        return listed([&](auto& w) {
            w[source + 1] = 6, w[source + 4] = mark;
            w.resize(source + 12 + 6 * stride);
            for (uint32_t face = 0; face < 6; ++face)
                w[source + 12 + face * stride + 19] = 1;
        });
    };
    require(six(3) == 0 && six(1) == PART_SUN_PAGES && six(4) == PART_SUN_PAGES, "The wide maps read as two more cascades");
    require(listed([](auto& w) { w[4] = 0; }) == PART_RARE, "Without sun pages there is no lookup to choose");
    require(parts([](auto&, auto&) {}, true) == PART_BODIES, "Bodies");
    require(cameraParts(still, nullptr, false, false, false, false, false) == 0, "A program without pages always has its single map");
    // The reflection pass keeps what finds the surface of a pixel and leaves out all light.
    static_assert((PART_SURFACE & PART_ALL) == 0);
    require(surfaceParts(0) == (PART_REFLECT | PART_SURFACE), "A plain surface");
    require(surfaceParts(PART_ALL) == (PART_RARE | PART_COATS | PART_DETAIL | PART_CUTAWAYS | PART_REFLECT | PART_SURFACE),
            "Filtered normals, coats and widened features change the surface. Lamps, pages and fog do not");
}
void transport() {
    using namespace raysynapse;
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
    gpu::Quality automatic{.tracing = gpu::Tracing::automatic, .photometric = true};
    gpu::detail::resolveShadowFallback(automatic, true);
    require(!automatic.shadowPages, "DXR must not reserve a fallback atlas");
    gpu::detail::resolveShadowFallback(automatic, false);
    require(automatic.shadowPages == 48 && automatic.pageSize == 256, "One point and seven cube shadows");
    gpu::Quality strict{.tracing = gpu::Tracing::required, .photometric = true};
    gpu::detail::resolveShadowFallback(strict, false);
    require(!strict.shadowPages, "Required queries cannot downgrade");
    // The indirect variants use the ordinary camera vertex program and soft pages.
    gpu::Quality patches{.sceneSamples = 4, .photometric = true, .shadowPages = 4};
    patches.indirectSurfaces = patches.ambientOcclusion = true;
    gpu::detail::validateQuality(patches);
    auto glossy = patches;
    glossy.ambientOcclusion = false;
    glossy.screenReflections = true;
    gpu::detail::validateQuality(glossy);
    glossy.shadowPages = 0;
    gpu::detail::validateQuality(glossy);
    const auto incompatible = [&](auto change, std::string_view expected) {
        auto q = patches;
        q.ambientOcclusion = false; // Exercise the indirect refusal in isolation.
        change(q);
        try {
            gpu::detail::validateQuality(q);
        } catch (const std::invalid_argument& error) {
            const std::string_view reason = error.what();
            require(reason.contains("indirectSurfaces") && reason.contains(expected), "Name both settings");
            return;
        }
        throw std::runtime_error("Accepted unsupported indirect program");
    };
    incompatible([](auto& q) { q.photometric = false; }, "photometric");
    incompatible([](auto& q) { q.tracing = gpu::Tracing::automatic; }, "Tracing");
    glossy.shaders = {"custom"};
    glossy.lobes = true;
    gpu::detail::validateQuality(glossy);
    incompatible([](auto& q) { q.alternateRaster = gpu::RasterProfile{}; }, "alternateRaster");
    incompatible([](auto& q) { q.separateCoverage = true; }, "separateCoverage");
    incompatible([](auto& q) { q.materialMaps = true; }, "materialMaps");
    incompatible([](auto& q) { q.computeBend = true; }, "computeBend");
    incompatible([](auto& q) { q.fogTile = 8; }, "fogTile");
    incompatible([](auto& q) { q.differentialMotion = true; }, "differentialMotion");
    incompatible([](auto& q) { q.sampleCutouts = true; }, "sampleCutouts");
    incompatible([](auto& q) { q.jointFiltering = true; }, "jointFiltering");
    incompatible([](auto& q) { q.directionalRefinement = true; }, "directionalRefinement");
    incompatible([](auto& q) { q.pageFilter = gpu::PageFilter::hard; }, "PageFilter");
    incompatible([](auto& q) { static render::atmosphere::Atlas sky{}; q.atmosphere = &sky; }, "atmosphere");
    {
        const auto light = materials::bakeEnvironment(1, 1, std::array{glm::vec3(1)}, 32, 32);
        const auto picture = materials::makeSkyPicture(8, 4, std::vector<glm::vec3>(32, glm::vec3(1)));
        const materials::SkyPicture broken{8, 4, 1, {}};
        gpu::detail::validateQuality({.photometric = true, .environment = &light, .sky = &picture});
        rejects([&] { gpu::detail::validateQuality({.photometric = true, .sky = &picture}); });
        rejects([&] { gpu::detail::validateQuality({.environment = &light, .sky = &picture}); });
        rejects([&] { gpu::detail::validateQuality({.photometric = true, .environment = &light, .sky = &broken}); });
        rejects([&] { gpu::detail::validateQuality({.tracing = gpu::Tracing::automatic, .photometric = true, .environment = &light, .sky = &picture}); });
    }
    {
        using gpu::detail::requireBuffer;
        constexpr std::uint64_t mega = 1u << 20;
        requireBuffer(256 * mega, 256 * mega, "Scene vertices");
        const auto refusal = [](std::uint64_t bytes, std::uint64_t most) {
            try {
                requireBuffer(bytes, most, "Scene vertices");
            } catch (const std::length_error& error) {
                return std::string(error.what());
            }
            throw std::runtime_error("A buffer above the limit was accepted");
        };
        if (refusal(296 * mega, 256 * mega) != "Scene vertices need 296 MB. This device allows 256 MB in one buffer" ||
            refusal(256 * mega + 64, 256 * mega) != "Scene vertices need 257 MB. This device allows 256 MB in one buffer")
            throw std::runtime_error("The refusal of a large scene does not name both sizes");
    }
    {
        using Scale = gpu::TemporalScale;
        using History = gpu::TemporalHistory;
        using gpu::detail::temporalStorage;
        static_assert(temporalStorage(History::automatic, 1920, 1080, 82944000, 165888000) == 82944000);
        static_assert(temporalStorage(History::output, 1920, 1080, 82944000, 165888000) == 16588800);
        static_assert(temporalStorage(History::surface, 1920, 1080, 82944000, 165888000) == 82944000);
        static_assert(temporalStorage(History::surface, 1920, 1080, 82943999, 165888000) == 16588800);
        static_assert(temporalStorage(History::surface, 1920, 1080, 82944000, 165887999) == 16588800);
        gpu::detail::validateQuality({.photometric = true, .temporalScale = Scale::native,
                                      .temporalHistory = History::surface});
        static_assert(temporalStorage(History::automatic, 1920, 1080, 82943999, 165888000) == 16588800);
        static_assert(temporalStorage(History::automatic, 1920, 1080, 82944000, 165887999) == 16588800);
        rejects([] { gpu::detail::validateQuality({.temporalHistory = History(99)}); });
        const auto tooLarge = [](unsigned w, unsigned h, std::uint64_t binding, std::uint64_t headroom) {
            try {
                (void)temporalStorage(History::automatic, w, h, binding, headroom);
            } catch (const std::length_error&) {
                return;
            }
            throw std::runtime_error("An invalid history reservation was accepted");
        };
        using gpu::detail::temporalBytes;
        static_assert(temporalBytes(History::automatic, 1920, 1080, 82944000, 165888000) == 82944000);
        static_assert(temporalBytes(History::automatic, 1920, 1080, 82944000, 165887999) == 16588800);
        static_assert(temporalBytes(History::output, 1920, 1080, 16588800, 33177600) == 16588800);
        // Where not even the smaller pair fits, the view draws the stock resolve instead.
        static_assert(temporalBytes(History::automatic, 1920, 1080, 16588799, 33177600) == 0);
        static_assert(temporalBytes(History::automatic, 1920, 1080, 16588800, 33177599) == 0);
        static_assert(temporalBytes(History::automatic, UINT32_MAX, UINT32_MAX, UINT64_MAX, UINT64_MAX) == 0);
        static_assert(temporalBytes(History::automatic, 0, 1, 16, 32) == 0);
        tooLarge(1920, 1080, 16588799, 33177600);
        tooLarge(1920, 1080, 16588800, 33177599);
        tooLarge(UINT32_MAX, UINT32_MAX, UINT64_MAX, UINT64_MAX);
        tooLarge(0, 1, 16, 16);
        using gpu::detail::temporalViewport;
        using gpu::detail::stockMirror;
        static_assert(stockMirror(Scale::native, 1, true, false, false));
        static_assert(!stockMirror(Scale::native, 1, false, false, false));
        static_assert(!stockMirror(Scale::native, 1, true, true, false));
        static_assert(!stockMirror(Scale::native, 1, true, false, true));
        static_assert(!stockMirror(Scale::native, 4, true, false, false));
        static_assert(!stockMirror(Scale::percent67, 1, true, false, false));
        static_assert(!stockMirror(Scale::percent50, 1, true, false, false));
        static_assert(!stockMirror(Scale::off, 1, true, false, false));
        {
            // Filtered emitters split off, the rest of the ordered run stays together.
            std::vector<render::Instance> instances(6);
            instances[4].detail.w = instances[2].detail.w = 2;
            instances[1].detail.w = 1; // Unlit.
            const std::vector<unsigned> order{0, 1, 4, 2, 3, 5};
            std::vector<std::pair<std::vector<unsigned>, bool>> runs;
            const auto split = [&](std::span<const unsigned> ids) {
                gpu::detail::splitEmitters(ids, std::span<const render::Instance>(instances), [&](auto run, bool emitter) {
                    runs.push_back({{run.begin(), run.end()}, emitter});
                });
            };
            split({});
            if (!runs.empty())
                throw std::runtime_error("An empty blended pass drew something");
            split(order);
            if (runs != decltype(runs){{{0, 1}, false}, {{4, 2}, true}, {{3, 5}, false}})
                throw std::runtime_error("Filtered emitters were split from the wrong draws");
        }
        static_assert(!gpu::TemporalState{}.receiverHistory);
        static_assert(gpu::TemporalState{}.coverage == gpu::TemporalCoverage::none);
        static_assert(gpu::TemporalState{}.identity() == gpu::TemporalIdentity::none);
        static_assert(gpu::TemporalState{.coverage = gpu::TemporalCoverage::samples}.identity() ==
                      gpu::TemporalIdentity::packed);
        static_assert(temporalViewport(Scale::native, 320, 180).coverage == gpu::TemporalCoverage::none);
        for (auto scale : {Scale::off, Scale::native, Scale::percent67, Scale::percent50})
            require(!temporalViewport(scale, 1920, 1080).receiverHistory,
                    "Temporal colour must not enable receiver history");
        static_assert(temporalViewport(Scale::off, 1919, 1079).width == 1919);
        static_assert(temporalViewport(Scale::native, 320, 180).height == 180);
        static_assert(temporalViewport(Scale::percent67, 1920, 1080).width == 1287);
        static_assert(temporalViewport(Scale::percent67, 1920, 1080).height == 724);
        static_assert(temporalViewport(Scale::percent50, 1, 1).height == 1);
        static_assert(temporalViewport(Scale::percent50, 1279, 719).width == 640);
        using gpu::detail::targetViewport;
        using gpu::upscaling::Choice;
        static_assert(targetViewport(Scale::off, 480, 270, false,
                                     Choice{.render = {320, 180}, .output = {480, 270}})
                          .width == 480);
        static_assert(targetViewport(Scale::off, 480, 270, true,
                                     Choice{.active = gpu::UpscaleActive::fsr31, .render = {320, 180}, .output = {480, 270}})
                          .width == 320);
        static_assert(targetViewport(Scale::off, 480, 270, true,
                                     Choice{.active = gpu::UpscaleActive::fsr31, .render = {320, 180}, .output = {480, 270}})
                          .height == 180);
        static_assert(targetViewport(Scale::off, 160, 160, true,
                                     Choice{.active = gpu::UpscaleActive::fsr31, .render = {106, 106}, .output = {160, 160}})
                          .width == 106);
        static_assert(targetViewport(Scale::off, 320, 320, true,
                                     Choice{.active = gpu::UpscaleActive::fsr31, .render = {213, 213}, .output = {320, 320}})
                          .height == 213);
        static_assert(targetViewport(Scale::native, 480, 270, true,
                                     Choice{.active = gpu::UpscaleActive::off, .render = {480, 270}, .output = {480, 270}})
                          .width == 480);
        // Mismatched output extent falls back to the target's stock viewport so stale packets still fail validation.
        static_assert(targetViewport(Scale::off, 480, 270, true,
                                     Choice{.active = gpu::UpscaleActive::fsr31, .render = {213, 213}, .output = {320, 320}})
                          .width == 480);
        rejects([] { gpu::detail::validateQuality({.temporalScale = Scale::native}); });
        rejects([] { gpu::detail::validateQuality({.photometric = true, .temporalScale = Scale(99)}); });
        rejects([] { gpu::detail::validateQuality({.tracing = gpu::Tracing::automatic, .photometric = true,
                                                   .temporalScale = Scale::percent67}); });
        gpu::detail::validateQuality({.sceneSamples = 4, .photometric = true, .outputPass = true,
                                      .diffuseGrid = true, .temporalScale = Scale::percent50});
    }
    gpu::detail::validateQuality({.photometric = true, .diffuseGrid = true, .diffuseDraws = 2048});
    rejects([] { gpu::detail::validateQuality({.photometric = true, .diffuseGrid = true, .diffuseDraws = 0}); });
    rejects([] { gpu::detail::validateQuality({.photometric = true, .diffuseGrid = true, .diffuseDraws = 4096}); });
    gpu::detail::validateQuality({.sceneSamples = 4, .photometric = true, .bakedLight = true});
    rejects([] { gpu::detail::validateQuality({.bakedLight = true}); });
    rejects([] { gpu::detail::validateQuality({.photometric = true, .diffuseGrid = true, .bakedLight = true}); });
    {
        render::Scene baked;
        baked.vertices.resize(3);
        gpu::detail::checkBaked(baked, false); // An empty stream suits every pipeline.
        baked.baked.resize(2);
        gpu::detail::checkBaked(baked, true);
        rejects([&] { gpu::detail::checkBaked(baked, false); });
        baked.baked[1].sky = -.5f;
        rejects([&] { gpu::detail::checkBaked(baked, true); });
        const render::SceneEdit::Range first{0, 1}, both{0, 3};
        gpu::detail::checkBaked(baked, true, std::span(&first, 1)); // An edit checks what it lists.
        rejects([&] { gpu::detail::checkBaked(baked, true, std::span(&both, 1)); });
        baked.baked.assign(4, {});
        rejects([&] { gpu::detail::checkBaked(baked, true); });
    }
    rejects([] { gpu::detail::validateQuality({.shadowResolution = 0}); });
    rejects([] { gpu::detail::validateQuality({.photometric = true, .separateCoverage = true}); });
    gpu::detail::validateQuality({.sceneSamples = 4, .photometric = true, .separateCoverage = true});
    {
        gpu::Quality both{.photometric = true, .ambientOcclusion = true, .screenReflections = true};
        gpu::detail::validateQuality(both);
        both.temporalScale = gpu::TemporalScale::percent67;
        both.fogTile = 8;
        gpu::detail::validateQuality(both);
        both.fogTile = 0;
        both.indirectSurfaces = true;
        gpu::detail::validateQuality(both);
        both.indirectSurfaces = false;
        both.lobes = true;
        gpu::detail::validateQuality(both);
        both.reflectionTechnique = gpu::ReflectionTechnique::screen;
        gpu::detail::validateQuality(both);
        both.reflectionTechnique = gpu::ReflectionTechnique::off;
        rejects([&] { gpu::detail::validateQuality(both); });
    }
    rejects([&] { gpu::lightView(light, {.samples = 0}); });
    {
        const auto solid = [](unsigned side, uint16_t level) {
            materials::Environment atlas{4 * side, 3 * side, std::vector<uint16_t>(48 * side * side, level)};
            for (size_t i = 3; i < atlas.rgba16f.size(); i += 4)
                atlas.rgba16f[i] = 0x3c00;
            return atlas;
        };
        const auto sky = solid(32, 0x3800), other = solid(64, 0x3400);
        auto local = solid(32, 0x3400);
        std::vector<uint16_t> scratch;
        gpu::Quality q{.photometric = true, .environment = &sky};
        const auto single = gpu::detail::environmentUpload(q, scratch);
        require(single.pixels.data() == sky.rgba16f.data() && scratch.empty() && single.height == sky.height,
                "The distant environment alone must not allocate a second atlas");
        q.probeEnvironment = &local;
        gpu::detail::validateQuality(q);
        const auto pair = gpu::detail::environmentUpload(q, scratch);
        require(pair.width == sky.width && pair.height == 2 * sky.height &&
                    pair.pixels.size() == 2 * sky.rgba16f.size() &&
                    std::ranges::equal(pair.pixels.first(sky.rgba16f.size()), sky.rgba16f) &&
                    std::ranges::equal(pair.pixels.last(local.rgba16f.size()), local.rgba16f),
                "Stack the distant atlas before the matching local bake, including all margins");
        q.jointFiltering = q.screenReflections = true;
        gpu::detail::validateQuality(q);
        q.environment = nullptr;
        rejects([&] { gpu::detail::validateQuality(q); });
        q.environment = &other;
        rejects([&] { gpu::detail::validateQuality(q); });
        q.environment = &sky;
        local.rgba16f.pop_back();
        rejects([&] { gpu::detail::validateQuality(q); });
        q.probeEnvironment = nullptr;
        gpu::detail::validateQuality(q);
    }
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
        gpu::detail::configurePhotometry(settings, mode, true, true, false, true);
        require(settings.reserved[3].x == 1, "A scene with hair keeps precise sun depth");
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

// A device follows a scene that grew or moved the start of its tail, and keeps what it
// had not sent yet.
void skinGrowth() {
    using namespace raysynapse;
    using Vertex = render::Vertex;
    render::Scene scene;
    scene.vertices.resize(8);
    scene.draws.resize(2);
    gpu::detail::SkinUpload upload(scene); // No tail yet.
    require(upload.changed().empty() && upload.firstDraw() == UINT32_MAX, "A fixed scene sends no poses");
    scene.vertices.resize(20);
    scene.draws.resize(4);
    scene.deform.firstVertex = 12;
    scene.deform.firstDraw = 3;
    rejects([&] { (void)upload.changed(); });
    upload.rebind();
    require(upload.changed().empty() && upload.firstDraw() == 3 && upload.offset() == 12 * sizeof(Vertex),
            "A new tail is resident after the edit that sent it");
    ++scene.deform.revision;
    require(scene.deform.record(14, 2), "Publish one actor");
    // The tail moves down and the scene grows before the device drew that revision.
    scene.vertices.resize(30);
    scene.draws.resize(6);
    scene.deform.firstVertex = 10;
    scene.deform.firstDraw = 2;
    upload.rebind();
    const auto r = upload.ranges();
    require(r.size() == 1 && r.items[0].offset == 14 * sizeof(Vertex) && r.items[0].bytes.size() == 2 * sizeof(Vertex) &&
                upload.changed().size() == 20 * sizeof(Vertex),
            "An unsent revision survives growth");
    upload.committed();
    require(upload.ranges().empty(), "Sent once");
    scene.vertices.resize(29);
    rejects([&] { upload.rebind(); });
    scene.vertices.resize(30);
    scene.deform.firstDraw = 6;
    rejects([&] { upload.rebind(); });
    scene.deform.firstDraw = UINT32_MAX;
    rejects([&] { upload.rebind(); });
}

// Recorded actor ranges become bounded queued copies; anything unprovable uploads the tail.
void skinRanges() {
    using namespace raysynapse;
    using Vertex = render::Vertex;
    render::Scene scene;
    scene.vertices.resize(40);
    scene.draws.resize(3);
    using History = render::Scene::Deformation;
    constexpr auto HISTORY = static_cast<std::uint32_t>(History::HISTORY);
    // Base fields (16 bytes) plus at most 136 bytes of history on every scene.
    static_assert(sizeof(History::Change) == 8 && sizeof(History) <= 16 + 136, "Compact range history");
    scene.deform = {1, 4, 0}; // Aggregate initialization keeps the empty history.
    require(!scene.deform.record(4, 1) && scene.deform.recorded == 0 &&
                scene.deform.history == History{}.history,
            "Record nothing before a publication");
    gpu::detail::SkinUpload upload(scene), lag(scene);
    const auto publish = [&](std::uint32_t first, std::uint32_t count) {
        ++scene.deform.revision;
        return scene.deform.record(first, count);
    };
    const auto at = [&](const gpu::detail::SkinUpload::Ranges& r, size_t i, size_t first, size_t count) {
        return i < r.size() && r.items[i].offset == first * sizeof(Vertex) &&
               r.items[i].bytes.size() == count * sizeof(Vertex) &&
               r.items[i].bytes.data() == reinterpret_cast<const std::byte*>(scene.vertices.data() + first);
    };
    const auto whole = [&](const gpu::detail::SkinUpload::Ranges& r) {
        return r.size() == 1 && at(r, 0, 4, 36) && r.bytes == 36 * sizeof(Vertex);
    };
    require(upload.ranges().empty() && !upload.ranges().stagingCapacity(36 * sizeof(Vertex)),
            "No copies before a publication");
    gpu::detail::SkinUpload::Ranges one;
    one.bytes = 3 * sizeof(Vertex);
    require(one.stagingCapacity(4096 * 65 * 3 * sizeof(Vertex)) == 256 &&
                one.stagingCapacity(one.bytes) == one.bytes, "One triangle must not reserve a full stream");
    rejects([&] { (void)one.stagingCapacity(1); });

    require(publish(4, 4) && publish(14, 3), "Publish two actors");
    auto r = upload.ranges();
    require(r.size() == 2 && at(r, 0, 4, 4) && at(r, 1, 14, 3) && r.bytes == 7 * sizeof(Vertex) &&
                upload.changed().size() == 36 * sizeof(Vertex) && upload.offset() == 4 * sizeof(Vertex),
            "Separate actor copies preserve the whole-tail view");
    upload.committed();
    require(upload.ranges().empty(), "Committed ranges are not copied again");

    require(publish(8, 2) && publish(4, 4), "Publish adjacent actors in reverse order");
    r = upload.ranges();
    require(r.size() == 1 && at(r, 0, 4, 6), "Adjacent ranges join");
    r = lag.ranges();
    require(r.size() == 2 && at(r, 0, 4, 6) && at(r, 1, 14, 3), "A lagging device unions its own history");
    upload.committed();

    require(publish(4, 1) && scene.deform.record(10, 1), "Record twice under one revision");
    require(scene.deform.recorded == scene.deform.revision &&
                scene.deform.history[History::index(scene.deform.revision)] == History::Change{4, 7},
            "One revision keeps a conservative hull");
    r = upload.ranges();
    require(r.size() == 1 && at(r, 0, 4, 7), "A hull is one copy");
    // A failed submission skips committed(); the retry still contains the earlier range.
    require(publish(20, 1), "Publish after a failed submission");
    r = upload.ranges();
    require(r.size() == 2 && at(r, 0, 4, 7) && at(r, 1, 20, 1), "Retry keeps uncommitted ranges");
    upload.committed();

    // Malformed records poison their revision in either order, so nothing narrower is copied.
    require(publish(4, 1) && !scene.deform.record(3, 1) && !scene.deform.record(4, 0) &&
                !scene.deform.record(UINT32_MAX, 2),
            "Reject empty, foreign and overflowing ranges");
    require(scene.deform.history[History::index(scene.deform.revision)] == History::POISONED &&
                whole(upload.ranges()),
            "Valid then invalid records upload the tail");
    upload.committed();
    ++scene.deform.revision;
    require(!scene.deform.record(3, 1) && !scene.deform.record(4, 1) && whole(upload.ranges()),
            "Invalid then valid records upload the tail");
    upload.committed();
    require(publish(6, 1) && (r = upload.ranges()).size() == 1 && at(r, 0, 6, 1),
            "The next revision after a poisoned one is incremental");
    upload.committed();

    ++scene.deform.revision; // Legacy producer.
    require(whole(upload.ranges()) && whole(lag.ranges()), "Unrecorded revisions upload the tail");
    upload.committed();
    require(publish(39, 5) && whole(upload.ranges()), "Ranges beyond the vertices upload the tail");
    upload.committed();

    for (std::uint32_t v : {4u, 7u, 10u, 13u, 16u, 19u, 22u, 25u, 28u, 30u})
        require(publish(v, 1), "Publish fragmented vertices");
    r = upload.ranges();
    require(r.size() == gpu::detail::SkinUpload::MAX_RANGES && at(r, 0, 4, 4) && at(r, 1, 10, 1) &&
                at(r, 7, 28, 3) && r.bytes == 13 * sizeof(Vertex),
            "Fragmented ranges merge across the smallest gaps");
    upload.committed();
    require(publish(4, 30) && whole(upload.ranges()), "Nearly whole updates use one copy");
    upload.committed();

    for (std::uint32_t i = 0; i < HISTORY + 1; ++i)
        require(publish(5, 1), "Publish beyond the history");
    require(whole(upload.ranges()), "Overwritten history uploads the tail");
    upload.committed();
    for (std::uint32_t i = 0; i < HISTORY; ++i)
        require(publish(5, 1), "Publish a full history");
    r = upload.ranges();
    require(r.size() == 1 && at(r, 0, 5, 1), "A full history stays incremental");
    upload.committed();
    --scene.deform.revision;
    require(whole(upload.ranges()), "A revision moving backwards uploads the tail");
    ++scene.deform.revision;
    require(upload.ranges().empty(), "Restored revision is resident");
    // Rolling back and recording again clears every older entry.
    scene.deform.revision -= 2;
    require(scene.deform.record(5, 1) && whole(lag.ranges()) &&
                scene.deform.history[History::index(scene.deform.revision - 1)] == History::Change{},
            "A rollback forgets stale ranges");
    ++scene.deform.revision;
    require(whole(upload.ranges()), "An unrecorded revision after a rollback uploads the tail");
    upload.committed();

    scene.vertices.emplace_back();
    rejects([&] { (void)upload.ranges(); });
    scene.vertices.pop_back();
    require(upload.ranges().empty(), "Topology guard has no side effects");
}

void fields() {
    using namespace raysynapse::gpu;
    constexpr FieldProgram f{1, 257};
    Quality q{.photometric = true, .field = f};
    detail::validateQuality(q);
    for (const auto invalid :
         {FieldProgram{1, 0}, FieldProgram{0, 1}, FieldProgram{FieldProgram::maxRecords + 1, 1},
          FieldProgram{1, FieldProgram::maxRecords + 1}}) {
        q.field = invalid;
        rejects([&] { detail::validateQuality(q); });
    }
    q.field = f;
    const ResolveProgram other{};
    q.resolve = &other;
    rejects([&] { detail::validateQuality(q); });
    q.resolve = nullptr;
    q.tracing = Tracing::automatic;
    rejects([&] { detail::validateQuality(q); });
    q.tracing = Tracing::raster;
    q.photometric = false;
    rejects([&] { detail::validateQuality(q); });
    std::array values{glm::vec4(0)};
    FieldFrame frame{values, FieldFrame::maxSteps, true};
    frame.validate(f);
    rejects([&] { frame.validate({}); });
    rejects([&] { frame.validate({2, 1}); });
    rejects([&] { FieldFrame{values, 65}.validate(f); });
    rejects([&] { FieldFrame{{}, 1, true}.validate(f); });
    rejects([&] { FieldFrame{{}, 0}.validate(f); });
    FieldFrame{values, 0}.validate(f);
    FieldFrame{}.validate({});
    const auto on = detail::fieldResolve({}, frame, f, glm::vec3(.1f));
    auto off = detail::fieldResolve({}, {}, f, glm::vec3(0));
    require(on.reserved[2] == glm::vec4(1, 257, 64, 1) && off.reserved[2].w == 0, "Field resolve contract");
    values[0].y = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { frame.validate(f); });
}

void fieldGraph() {
    using namespace raysynapse::gpu;
    constexpr FieldProgram program{1, 256, true};
    detail::validateQuality({.photometric = true, .field = program});
    rejects([] { detail::validateQuality({.photometric = true, .field = {0, 0, true}}); });
    std::array values{glm::vec4(0)};
    FieldFrame frame{values};
    frame.validate(program);
    require(detail::fieldSchedule(program, frame).empty(), "Empty graph must pause");
    rejects([&] { FieldFrame{values, 0}.validate(program); });
    for (auto bad : {FieldCopy{1, 0, 0}, FieldCopy{0, 1, 0}, FieldCopy{0, 0, 1}, FieldCopy{1, 255, 2},
                     FieldCopy{1, ~0u, 2}, FieldCopy{1, 1, ~0u}}) {
        frame.copy = bad;
        rejects([&] { frame.validate(program); });
    }
    frame.copy = {1, 0, FieldCopy::maxRecords + 1};
    rejects([&] { frame.validate({1, FieldProgram::maxRecords, true}); });
    frame.copy = {1, 0, FieldCopy::maxRecords};
    frame.validate({1, FieldCopy::maxRecords, true});
    frame.copy = {7, 255, 1};
    frame.validate(program);
    rejects([&] { FieldFrame{.copy = frame.copy}.validate(program); });

    const FieldRange read[]{{0, 8}}, write[]{{7, 1, FieldAccess::write}}, add[]{{4, 4, FieldAccess::atomic}},
        separate[]{{8, 2, FieldAccess::write}};
    const unsigned first[]{0}, second[]{1}, third[]{2}, duplicate[]{1, 1}, missing[]{3};
    FieldNode nodes[]{{22, 3, read, second}, {11, 64, add, third}, {7, 65, write}};
    frame.passes = nodes;
    rejects([&] { frame.validate({1, 256}); });
    const auto plan = detail::fieldSchedule(program, frame);
    require(plan.size() == 3 && plan[0].words == std::array<uint32_t, 4>{1, 256, 7, 65} &&
                plan[1].bindings[0] == std::array<uint32_t, 4>{4, 4, 3, 0} && plan[2].words[2] == 22 &&
                plan[1].bindings[1][1] == 0,
            "Graph order and constants");
    const auto invalid = [&] { rejects([&] { detail::fieldSchedule(program, frame); }); };
    nodes[2].after = first;
    invalid(); // Cycle
    nodes[2].after = {};
    for (auto bad : {std::span<const unsigned>(first), std::span<const unsigned>(duplicate),
                     std::span<const unsigned>(missing), std::span<const unsigned>()}) {
        nodes[0].after = bad;
        invalid();
    }
    nodes[0].bindings = separate;
    require(detail::fieldSchedule(program, frame).size() == 3, "Disjoint writes are independent");
    nodes[1].after = {};
    invalid(); // WAW
    nodes[1].bindings = read;
    invalid(); // WAR
    nodes[2].bindings = read;
    require(detail::fieldSchedule(program, frame).size() == 3, "Readers can share records");
    const FieldRange overlap[]{{1, 3}, {2, 1, FieldAccess::write}};
    nodes[0].bindings = overlap;
    invalid();
    for (auto bad :
         {FieldRange{1, 0}, FieldRange{~0u, 2}, FieldRange{0, ~0u}, FieldRange{1, 1, FieldAccess(99)}}) {
        nodes[0].bindings = {&bad, 1};
        invalid();
    }
    std::array<FieldRange, FieldNode::maxBindings + 1> many;
    many.fill({0, 1});
    nodes[0].bindings = many;
    invalid();
    nodes[0].bindings = {};
    invalid();
    nodes[0].bindings = read;
    nodes[0].lanes = 0;
    invalid();
    nodes[0].lanes = FieldProgram::maxRecords + 1;
    invalid();
    std::array<FieldNode, FieldFrame::maxSteps + 1> chain;
    std::array<unsigned, FieldFrame::maxSteps> parents;
    for (unsigned i = 0; i < parents.size(); ++i) {
        chain[i] = {i, 1, write};
        if (i) {
            parents[i] = i - 1;
            chain[i].after = {&parents[i], 1};
        }
    }
    frame.passes = std::span(chain).first(FieldFrame::maxSteps);
    require(detail::fieldSchedule(program, frame).back().words[2] == 63, "Full 64-pass dependency chain");
    frame.passes = chain;
    invalid();
}

void resolvePrograms() {
    using namespace raysynapse;
    using namespace gpu;
    const ResolveProgram empty{};
    require(!Quality{}.resolve && !Effects{}.resolve.enabled, "Custom resolve must be opt-in");
    detail::validateQuality({.photometric = true, .resolve = &empty});
    detail::validateQuality({.sceneSamples = 4, .photometric = true, .shadowPages = 1, .resolve = &empty});
    rejects([&] { detail::validateQuality({.resolve = &empty}); });
    rejects([&] {
        detail::validateQuality({.tracing = Tracing::automatic, .photometric = true, .resolve = &empty});
    });
    const render::atmosphere::Atlas sky{};
    rejects([&] { detail::validateQuality({.photometric = true, .atmosphere = &sky, .resolve = &empty}); });

    for (bool graph : {false, true}) {
        Quality q{.photometric = true};
        if (graph)
            q.field = {1, 1, true};
        else
            q.resolve = &empty;
        detail::validateQuality(q);
        q.alternateRaster = RasterProfile{4, 512};
        rejects([&] { detail::validateQuality(q); });
        q.alternateRaster.reset();
        q.outputPass = true;
        rejects([&] { detail::validateQuality(q); });
        q.outputPass = false;
        q.temporalScale = TemporalScale::native;
        rejects([&] { detail::validateQuality(q); });
    }

    const auto accept = [](const ResolveProgram& program) {
        detail::validateQuality({.photometric = true, .resolve = &program});
    };
    const auto image = [&](const ResolveTexture& texture) { accept({{&texture, 1}}); };
    const std::array<uint8_t, 4> pixel{0, 100, 255, 255};
    std::array<uint16_t, 4> half{0xfbff, 0x7bff, 0x8000, 0};
    std::array<ResolveTexture, ResolveProgram::maxTextures + 1> textures;
    textures.fill({.width = 1, .height = 1, .rgba8 = pixel});
    textures[1] = {.width = 1, .height = 1, .rgba16f = half};
    using enum ResolveSampler;
    const std::array modes{nearestClamp, linearClamp, linearRepeat, anisotropicRepeat, nearestClamp};
    const ResolveProgram full{std::span(textures).first(ResolveProgram::maxTextures),
                              std::span(modes).first(ResolveProgram::maxSamplers)};
    accept(full);
    rejects([&] { accept({textures}); });
    rejects([&] { accept({{}, modes}); });
    const std::array unknown{ResolveSampler(99)};
    rejects([&] { accept({{}, unknown}); });
    for (auto bad : {uint16_t(0x7c00), uint16_t(0xfc00), uint16_t(0x7e00)}) {
        half.back() = bad;
        rejects([&] { accept(full); });
    }
    half.back() = 0;
    rejects([&] { image({}); });
    rejects([&] { image({{}, 1, 1}); });
    rejects([&] { image({{}, 1, 1, half, pixel}); });
    rejects([&] { image({{}, 1, 1, std::span(half).subspan(1)}); });
    rejects([&] { image({{}, 1, 1, {}, std::span(pixel).subspan(1)}); });
    rejects([&] { image({{}, 0x40000001u, 1, half}); }); // A wrapped byte count could appear valid.
    std::vector<uint8_t> row(8193 * 4);
    image({{}, 8192, 1, {}, std::span(row).first(8192 * 4)});
    rejects([&] { image({{}, 8193, 1, {}, row}); });
    rejects([&] { image({{}, 1, 8193, {}, row}); });

    // A non-square chain has a 2x1 base and one more 1x1 level per layer.
    std::vector<render::Texture> layers(257,
                                        {"ramp", 2, 1, 2, render::Format::srgb8, std::vector<uint8_t>(12)});
    image({std::span(layers).first(1)});
    image({std::span(layers).first(256)});
    rejects([&] { image({layers}); });
    layers.resize(2);
    rejects([&] { image({layers, 1, 1, half}); });
    const auto mismatch = [&](auto change) {
        auto wrong = layers;
        change(wrong.back());
        rejects([&] { image({wrong}); });
    };
    mismatch([](auto& t) { t.height = 2; });
    mismatch([](auto& t) { t.levels = 1; });
    mismatch([](auto& t) { t.format = render::Format::rgba8; });
    mismatch([](auto& t) { t.bytes.pop_back(); });
    mismatch([](auto& t) { t.bytes.push_back(0); });
    render::Texture bad{"zero", 1, 1, 0, render::Format::rgba8, {}};
    rejects([&] { image({{&bad, 1}}); });
    bad.levels = 2;
    bad.bytes.resize(8);
    rejects([&] { image({{&bad, 1}}); });
    bad = {"blocks", 4, 4, 1, render::Format::bc7, std::vector<uint8_t>(16)};
    rejects([&] { image({{&bad, 1}}); });
    for (auto& layer : layers)
        layer.format = render::Format::rgba8;
    image({layers});
    for (auto& layer : layers) {
        layer.format = render::Format::rgba16f;
        layer.bytes.resize(24);
        layer.bytes.back() = 0xfb;
    }
    image({layers});
    layers.back().bytes.back() = 0xfc;
    rejects([&] { image({layers}); });
    accept(full); // Failure did not poison the valid program.
}

void resolveFrames() {
    using namespace raysynapse::gpu;
    Effects effects;
    detail::validateResolve(false, effects);
    auto& request = effects.resolve;
    request.enabled = true;
    require(effects != Effects{}, "Enabling a resolve must invalidate history");
    rejects([&] { detail::validateResolve(false, effects); });
    effects.measurement = Measurement::illuminance;
    rejects([&] { detail::validateResolve(true, effects); });
    effects.measurement = Measurement::exposed;
    const auto prior = effects;
    for (auto& p : request.parameters) {
        p = {1, 2, 3, std::numeric_limits<float>::infinity()};
        rejects([&] { detail::validateResolve(true, effects); });
        p = {1, std::numeric_limits<float>::quiet_NaN(), 3, 4};
        rejects([&] { detail::validateResolve(true, effects); });
        p = {1, -2, 3, 4};
    }
    require(effects != prior, "Parameter edits must invalidate history");
    detail::validateResolve(true, effects);

    // Per-pixel application data must not replace camera or scene constants.
    detail::Constants scene{};
    scene.sun = scene.inverseSun = glm::mat4(1);
    scene.vp = glm::mat4(2);
    scene.reserved[2].x = 1; // Scene shadow pages
    scene.reserved[1].x = .125f;
    scene.ambientExposure = {0, 0, 0, 1};
    scene.eyeTime = {0, 2, 4, 8};
    const glm::vec3 ambient{1, 2, 3};
    const auto post = detail::customResolve(scene, request, ambient);
    require(scene.sun == glm::mat4(1) && scene.inverseSun == glm::mat4(1) && scene.reserved[2].x == 1 &&
                scene.ambientExposure == glm::vec4(0, 0, 0, 1) &&
                post.ambientExposure == glm::vec4(ambient, 1) && post.eyeTime == scene.eyeTime &&
                post.reserved[1].x == .125f && post.vp == scene.vp,
            "The resolve must preserve scene transforms, shadows and pre-exposure");
    scene.screen = {640, 480, 1.f / 640, 1.f / 480};
    const auto resized = detail::customResolve(scene, request, ambient);
    require(resized.screen == scene.screen && resized.reserved[2] == post.reserved[2],
            "Resize must preserve custom parameters");
    request.enabled = false;
    const auto off = detail::customResolve(scene, request, ambient);
    require(off.sun == scene.sun && off.inverseSun == scene.inverseSun &&
                off.reserved[2] == scene.reserved[2] && off.ambientExposure == scene.ambientExposure,
            "Bypass must restore scene lighting");
}

// The table a shadow set hands to the shaders decides whether a frame needs the lamp shadow code.
void localPageWords() {
    using raysynapse::gpu::detail::localPages;
    std::vector<uint32_t> words(8 + 3, 0);
    require(!localPages({}) && !localPages(words), "No pages, no local shadow");
    words[6] = 3;
    words[4] = 11; // The sun alone.
    words.resize(64, 1);
    require(!localPages(words), "Sun pages are not a local shadow");
    words[10] = 40;
    require(localPages(words), "The last lamp has pages");
    words[10] = 0;
    words[5] = 40;
    require(localPages(words), "The point light has pages");
    words[5] = 0;
    words[6] = 1000; // A count past the end reads what is there.
    require(localPages(words), "Bounded by the table");
}

void depthOrder() {
    using namespace raysynapse;
    std::array<render::Draw, 2> draws{};
    draws[0].indexCount = 3 * 700;
    draws[1].indexCount = 3 * 60;
    constexpr std::array one{0u};
    constexpr std::array both{0u, 1u};
    require(gpu::detail::depthPays(one, draws, 40, 25), "700 triangles on 1,000 pixels");
    require(!gpu::detail::depthPays(both, draws, 40, 25), "760 triangles on 1,000 pixels");
    require(gpu::detail::depthPays(both, draws, 80, 50), "The same view with more pixels");
    require(!gpu::detail::depthPays({}, draws, 0, 0), "Nothing to draw");
    require(gpu::detail::depthPays(both, draws, 40, 25, 2), "A higher limit in the browser");
    require(!gpu::detail::depthPays(both, draws, 20, 19, 2), "760 triangles on 380 pixels");
}

void opaqueRuns() {
    using namespace raysynapse;
    // Sorted, culled IDs need not match their position in the visible list.
    static constexpr std::array ids{4u, 1u, 3u, 0u, 2u};
    std::array<render::Instance, 6> instances{};
    for (auto& instance : instances)
        instance.surface = glm::vec4(0);
    instances[1].surface.w = .2f;
    instances[3].surface.w = 1.f;
    instances[2].surface.w = .5f;
    const gpu::detail::Holes masked(instances);
    const auto check = [&](std::array<unsigned, 5> expected, size_t runCount) {
        size_t cursor = 0, runs = 0;
        gpu::detail::splitCoverage(
            ids, masked, 0u, 1u,
            [&](auto run, unsigned state) {
                require(!run.empty() && run.data() == ids.data() + cursor &&
                            run.size() <= ids.size() - cursor,
                        "Runs must borrow adjacent input spans");
                for (size_t i = 0; i < run.size(); ++i)
                    require(expected[cursor++] == state, "Wrong scene pipeline for resolved cutoff");
                ++runs;
            });
        require(cursor == ids.size() && runs == runCount, "Unexpected opaque run count");
    };
    check({0, 1, 1, 0, 1}, 4);
    // A live policy edit can remove and add masks without changing topology.
    instances[1].surface.w = 0;
    instances[0].surface.w = .01f;
    check({0, 0, 1, 1, 1}, 2);
    for (auto& instance : instances)
        instance.surface.w = .5f;
    check({1, 1, 1, 1, 1}, 1);
    for (auto id : ids)
        instances[id].surface.w = 0;
    check({0, 0, 0, 0, 0}, 1);
    // A material run split at two mask boundaries emits three real calls.
    std::array<render::Draw, 3> mesh{};
    for (auto& draw : mesh)
        draw.indexCount = 6;
    constexpr std::array adjacent{0u, 1u, 2u};
    instances[1].surface.w = .5f;
    gpu::FrameStats::Pass pass{};
    unsigned bindings = 0, calls = 0, copies = 0;
    const auto emit = [&](auto run, gpu::FrameStats::Pass* counts) {
        gpu::FrameStats::encode(mesh, run, true, counts, [&](unsigned, unsigned) { ++bindings; },
                                [&](unsigned, unsigned, unsigned, unsigned n) {
                                    ++calls;
                                    copies += n;
                                });
    };
    gpu::detail::splitCoverage(adjacent, masked, 0u, 1u, [&](auto run, unsigned) { emit(run, &pass); });
    require(pass.calls == 3 && pass.binds == 3 && pass.instances == 3 && pass.triangles == 6 &&
                pass.calls == calls && pass.binds == bindings && pass.instances == copies,
            "Mask state changes separate camera batches");
    pass = {};
    emit(adjacent, &pass);
    emit(adjacent, &pass);
    require(pass.calls == 2 && pass.binds == 2 && pass.instances == 6 && pass.triangles == 12,
            "Count blended coverage replays and merged instances");
    const auto before = pass;
    emit(adjacent, nullptr);
    require(pass == before && calls == 6 && copies == 12, "Disabled counting must keep emitted work");
    pass.triangles = gpu::FrameStats::limit;
    emit(adjacent, &pass);
    require(pass.saturated && pass.triangles == gpu::FrameStats::limit, "Refuse overflowing camera counts");
    gpu::detail::splitCoverage({}, masked, 0u, 1u,
                               [](auto, unsigned) { require(false, "An empty pass must issue no draws"); });
}

void options() {
    using namespace raysynapse;
    {
        gpu::Quality off{.sceneSamples = 4, .photometric = true, .upscale = gpu::Upscale{}};
        const auto saved = gpu::detail::startRaster(gpu::detail::prepareQuality(off));
        require(saved == gpu::RasterProfile{4, 1024} && off.sceneSamples == 4 &&
                    off.alternateRaster == gpu::RasterProfile{1, 1024},
                "Prepared off must retain four samples and reserve one sample without a caller spare");
        auto on = off;
        on.alternateRaster.reset();
        on.upscale->mode = gpu::UpscaleMode::quality;
        const auto savedOn = gpu::detail::startRaster(gpu::detail::prepareQuality(on));
        require(savedOn == saved && on.sceneSamples == 1 && on.shadowResolution == 1024 &&
                    on.alternateRaster == saved,
                "Initial-on must start single-sample and retain the original off profile");

        gpu::Quality supplied{.shadowResolution = 512, .sceneSamples = 4, .photometric = true,
                              .alternateRaster = gpu::RasterProfile{1, 2048}, .upscale = gpu::Upscale{}};
        supplied.upscale->mode = gpu::UpscaleMode::quality;
        const auto suppliedOff = gpu::detail::startRaster(gpu::detail::prepareQuality(supplied));
        require(suppliedOff == gpu::RasterProfile{4, 512} && supplied.sceneSamples == 1 &&
                    supplied.shadowResolution == 2048 && supplied.alternateRaster == suppliedOff,
                "Starting on must preserve both complete caller profiles, including shadow sizes");

        gpu::Quality fourPair{.shadowResolution = 512, .sceneSamples = 4, .photometric = true,
                              .alternateRaster = gpu::RasterProfile{4, 2048}, .upscale = gpu::Upscale{}};
        fourPair.upscale->mode = gpu::UpscaleMode::quality;
        fourPair.screenReflections = true;
        const auto fourOff = gpu::detail::startRaster(gpu::detail::prepareQuality(fourPair));
        require(fourOff == gpu::RasterProfile{4, 512} && fourPair.sceneSamples == 4 &&
                    fourPair.alternateRaster == gpu::RasterProfile{4, 2048},
                "Upscaling must not replace a caller pair to reserve a third raster profile");

        auto unsupported = off;
        unsupported.alternateRaster.reset();
        unsupported.sampleCutouts = true;
        const auto single = gpu::detail::startRaster(gpu::detail::prepareQuality(unsupported));
        require(single == gpu::RasterProfile{1, 1024} && unsupported.sceneSamples == 1 &&
                    !unsupported.alternateRaster && !unsupported.sampleCutouts,
                "An unsupported one/four pair must use the single-sample fallback without a spare");
        auto thin = off;
        thin.alternateRaster.reset();
        (void)gpu::detail::prepareQuality(thin, false);
        require(thin.sceneSamples == 1 && !thin.alternateRaster,
                "Scene-owned pair restrictions must prevent an automatically inserted alternate");
        auto absent = off;
        absent.upscale.reset();
        absent.alternateRaster.reset();
        (void)gpu::detail::startRaster(gpu::detail::prepareQuality(absent));
        require(absent.sceneSamples == 4 && !absent.alternateRaster,
                "Absent upscaling must leave the raster profile and spare unchanged");
        auto invalid = off;
        invalid.alternateRaster = gpu::RasterProfile{2, 1024};
        rejects([&] { (void)gpu::detail::prepareQuality(invalid); });
    }
    const gpu::Quality prepared{.shadowResolution = 512, .photometric = true,
                                .shaders = {"toon", "dissolve"},
                                .alternateRaster = gpu::RasterProfile{4, 2048}};
    gpu::detail::validateQuality(prepared);
    auto variant = prepared;
    variant.alternateRaster = gpu::RasterProfile{1, 2048};
    gpu::detail::validateQuality(variant); // Shadow-only change.
    variant.alternateRaster = gpu::RasterProfile{4, 512};
    gpu::detail::validateQuality(variant); // Coverage-only change.
    const auto invalidProfile = [&](auto edit) {
        auto q = prepared;
        edit(q);
        rejects([&] { gpu::detail::validateQuality(q); });
    };
    invalidProfile([](auto& q) { q.alternateRaster = gpu::RasterProfile{1, 512}; });
    invalidProfile([](auto& q) { q.alternateRaster->sceneSamples = 2; });
    invalidProfile([](auto& q) { q.alternateRaster->shadowResolution = 31; });
    invalidProfile([](auto& q) { q.alternateRaster->shadowResolution = 8193; });
    invalidProfile([](auto& q) { q.photometric = false; });
    invalidProfile([](auto& q) { q.tracing = gpu::Tracing::automatic; });
    invalidProfile([](auto& q) { q.screenReflections = true; }); // One sample beside four.
    variant.alternateRaster = gpu::RasterProfile{1, 2048};
    variant.screenReflections = true;
    gpu::detail::validateQuality(variant); // Reflections with a second light map size.
    auto withPages = prepared;
    withPages.shadowPages = 4;
    gpu::detail::validateQuality(withPages);
    invalidProfile([](auto& q) { q.layerInspection = true; });
    invalidProfile([](auto& q) { q.materialMaps = true; });
    invalidProfile([](auto& q) { q.computeBend = true; });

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
    gpu::detail::validateQuality({.layerInspection = true});
    gpu::detail::validateQuality({.sceneSamples = 4, .photometric = true, .sampleCutouts = true,
                                  .layerInspection = true});
    rejects([] { gpu::detail::validateQuality({.tracing = gpu::Tracing::automatic, .layerInspection = true}); });
    rejects([] {
        gpu::detail::validateQuality(
            {.sceneSamples = 4, .photometric = true, .separateCoverage = true, .layerInspection = true});
    });
    rejects([] { gpu::detail::validateQuality({.sampleCutouts = true}); });
    rejects([] { gpu::detail::validateQuality({.photometric = true, .sampleCutouts = true}); });
    rejects([] { gpu::detail::validateQuality({.sceneSamples = 4}); });
    rejects([] { gpu::detail::validateQuality({.sceneSamples = 2, .photometric = true}); });
    rejects([] { gpu::detail::validateQuality({.shadowPages = 1}); });
    require(!gpu::Quality{}.directionalRefinement, "Unexpected directional refinement default");
    rejects([] { gpu::detail::validateQuality({.photometric = true, .directionalRefinement = true}); });
    gpu::detail::validateQuality({.photometric = true, .shadowPages = 1, .directionalRefinement = true});
    const gpu::Quality hard{.photometric = true, .shadowPages = 1, .pageFilter = gpu::PageFilter::hard};
    gpu::detail::validateQuality(hard);
    auto compact = hard;
    compact.pageFilter = gpu::PageFilter::compact;
    gpu::detail::validateQuality(compact);
    require(std::string_view(gpu::detail::pageProgram(hard)) == "hard-pages" &&
                std::string_view(gpu::detail::pageProgram(compact)) == "compact-pages" &&
                std::string_view(gpu::detail::pageProgram({})) == "center-pages",
            "Unexpected page receiver program");
    rejects([] { gpu::detail::validateQuality({.photometric = true, .pageFilter = gpu::PageFilter::hard}); });
    rejects([&] {
        auto refined = hard;
        refined.directionalRefinement = true;
        gpu::detail::validateQuality(refined);
    });
    rejects([&] {
        auto cutouts = hard;
        cutouts.sceneSamples = 4;
        cutouts.sampleCutouts = true;
        gpu::detail::validateQuality(cutouts);
    });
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
    f.finishBloom.w = 4;
    f.reserved[2] = {1, 0, 1920, 1080};
    gpu::detail::configureAtmosphere(f, {.seaLevel = -10, .atmosphereSteps = 16});
    require(f.reserved[2] == glm::vec4(1, 1, 1920, 1080) && f.fog.z == 41.25f && f.fog.w == 16,
            "Shared sky keeps the output dimensions");
    f.clear = {.125f, .25f, .5f, 1};
    f.ambientExposure = {1, 2, 3, 16};
    gpu::detail::configurePhotometry(f, {.measurement = gpu::Measurement::exposed}, true, true);
    require(f.ambientExposure == glm::vec4(0, 0, 0, 1) && f.clear == glm::vec4(2, 4, 8, 1) &&
                f.reserved[1].x == 16 && f.reserved[0] == glm::vec4(1, 2, 0, 1),
            "Expose exactly once");
    {
        // The resolve stores its picture twice only where the display differs from the history.
        gpu::detail::Constants plain{};
        gpu::detail::configurePhotometry(plain, {}, true, true);
        require(gpu::detail::showsHistory(plain), "A sharp picture is the history");
        const auto differs = [&](auto change) {
            auto shown = plain;
            change(shown);
            return !gpu::detail::showsHistory(shown);
        };
        require(differs([](auto& p) { p.optics.y = 4; }) && differs([](auto& p) { p.optics.z = .5f; }) &&
                    differs([](auto& p) { p.finishBloom.x = .2f; }) && differs([](auto& p) { p.finishBloom.y = 1; }) &&
                    differs([](auto& p) { p.reserved[0].y = 1; }) && differs([](auto& p) { p.ambientExposure.w = .5f; }),
                "Blur, local bloom, inspection views, measurements and a later exposure need their own image");
    }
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

// The parts of a pipeline packet that the constants of a view read.
struct ViewPacket : raysynapse::render::FramePacket<1> {
    raysynapse::gpu::TemporalState temporal{};
    float memory = 1, upscaleDetailBias = -.75f;
    bool unchangedSurfaces = false, accumulate = false, recoverEdges = false, resetDetail = false;
    bool local = false, reconstructSpots = false, plainSpots = false, layeredLamps = false;
    unsigned shadeOffset = 0, patchOffset = 0, diffuseOffset = 0;
    glm::vec2 clipPlanes{.5f, 100};
    [[nodiscard]] unsigned diffuseBegin() const { return 4096; }
    [[nodiscard]] bool hasLocalLights() const { return local; }
};

void viewConstants() {
    using namespace raysynapse;
    using gpu::detail::ViewState;
    const render::Perspective camera{.eye = {3, 20, 1}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 2, .nearClip = .5f, .farClip = 100};
    const gpu::Lighting light{.direction = {0, 1, 0}};
    gpu::Effects effects;
    effects.finish = {.defocus = 4, .shutter = .25f};
    effects.environmentScale = .5f;
    effects.seaLevel = 5;
    ViewPacket packet;
    packet.shadowVP[0] = gpu::lightView(light, effects).viewProjection;
    packet.view.viewProjection = camera.projection() * camera.view();
    packet.view.eyeTime = glm::vec4(camera.eye, 0);
    packet.view.sampling = render::Sampling::temporal;
    packet.view.reset = false;
    packet.instances.resize(2);
    const auto same = [](const gpu::detail::Constants& a, const gpu::detail::Constants& b) { return !std::memcmp(&a, &b, sizeof(a)); };
    const auto from = [&](auto change) {
        ViewState view{.shadowResolution = 512, .firstDraw = 2, .output = {640, 480}};
        change(view);
        return gpu::detail::viewConstants(packet, light, effects, view);
    };
    const auto plain = [&] { return from([](ViewState&) {}); };

    const auto stock = gpu::detail::constants(packet, light, effects, 512, 2);
    require(stock.temporal.x > .5f && stock.optics.y == 4 && same(plain(), stock), "A plain view keeps the shared constants");
    packet.shadeOffset = 77;
    require(from([](ViewState& view) { view.samples = 4; }).scene.x == 4 && plain().scene.x == 1 && plain().direction.w == 77,
            "Sample count and shade offset");
    packet.shadeOffset = 0;

    packet.memory = .5f;
    require(plain().temporal.x == .5f, "A turning camera shortens its history");
    packet.memory = 1;
    require(plain().temporal.x == stock.temporal.x, "The memory limit lengthened a history");
    require(from([](ViewState& view) { view.history = false; }).temporal.x == 0, "A view without a picture read its history");

    require(from([](ViewState& view) { view.fsr = true; }).spare[0] == glm::vec4(-.75f, 1, 0, 0) && plain().spare[0] == glm::vec4(0),
            "Only FSR takes the detail bias and the mask");
    const auto layered = from([](ViewState& view) { view.defocused = true; });
    require(layered.optics == glm::vec4(stock.optics.x, 0, .25f, stock.optics.w), "Focus layers leave the shutter to the resolve");

    packet.patchOffset = 300;
    require(plain().bounce.w == -300, "Supplied rectangles lost their offset");
    packet.diffuseOffset = 500;
    require(plain().bounce.w == -1024, "The grid of bounced light must win over rectangles");
    packet.patchOffset = 0;
    require(plain().bounce.w == -1024, "The grid of bounced light lost its offset");
    packet.diffuseOffset = 0;

    // The history filter has its own modes and size, and only where a resolve runs.
    const auto fine = [](ViewState& view) { view.supersampled = true; };
    packet.resetDetail = true;
    require(same(from(fine), stock), "A view without a resolve changed or restarted its filter");
    packet.temporal.scale = gpu::TemporalScale::percent50;
    require(plain().temporal.x == 0, "A detail restart kept its history");
    packet.resetDetail = false;
    require(plain().temporal.x == stock.temporal.x && plain().finishBloom.w == stock.finishBloom.w + 4 &&
                plain().reserved[2] == glm::vec4(0, 0, 640, 480) && from(fine).finishBloom.w == stock.finishBloom.w + 12,
            "Resolve mode and size");
    packet.recoverEdges = true;
    require(plain().finishBloom.w == stock.finishBloom.w + 8, "Edge recovery");
    packet.recoverEdges = false;
    packet.accumulate = true;
    require(from(fine).finishBloom.w == stock.finishBloom.w + 28, "Accumulated detail");
    packet.accumulate = false;
    packet.temporal.splitCoverage = packet.unchangedSurfaces = true;
    require(from(fine).finishBloom.w == stock.finishBloom.w + 20, "Unchanged split coverage");

    // Thin draws need one sample and a resolve. Separate coverage wins over them.
    const auto thin = [](ViewState& view) { view.thin = true; };
    const auto lit = [](ViewState& view) { view.photometric = true; };
    require(from(thin).reserved[3].w == -1 && plain().reserved[3].w == 0, "Split thin coverage");
    packet.temporal.splitCoverage = packet.unchangedSurfaces = false;
    require(from(thin).reserved[3].w == -2, "Whole thin coverage");
    require(from([&](ViewState& view) { thin(view), lit(view); }).reserved[3].w == -2, "Photometry erased the coverage word");
    require(from([&](ViewState& view) { thin(view), view.samples = 4; }).reserved[3].w == 0, "Four samples cover thin draws themselves");
    require(from([&](ViewState& view) { thin(view), view.alternate = true; }).reserved[3].w == 1, "Separate coverage lost to thin draws");
    packet.temporal.scale = gpu::TemporalScale::off;
    require(from(thin).reserved[3].w == 0, "Thin draws without a resolve changed coverage");

    packet.local = packet.reconstructSpots = packet.plainSpots = packet.layeredLamps = true;
    require(same(plain(), stock), "A view without photometry took its words");
    require(from(lit).reserved[0].x == 2 && from(lit).reserved[3].z == 1 && from(lit).radiance.w == 1 &&
                from(lit).reserved[1].x == stock.ambientExposure.w,
            "Local lights, reconstructed spots and light layers");
    packet.plainSpots = packet.reconstructSpots = packet.layeredLamps = false;
    require(from(lit).reserved[0].x == 1 && from(lit).reserved[3].z == 0 && from(lit).radiance.w == 0, "General spots");
    packet.local = false;
    require(from(lit).reserved[0].x == 0, "A view without lamps lit them");
    require(from(lit).reserved[3].x == 0 && from([&](ViewState& view) { lit(view), view.strands = true; }).reserved[3].x == 1,
            "Hair needs the precise depth of its shadows");
    require(from(lit).reserved[0].w == 0 && from([&](ViewState& view) { lit(view), view.environment = true; }).reserved[0].w == .5f,
            "Light of the environment");

    // The atmosphere takes the words that a resolve leaves free.
    const auto air = [](ViewState& view) { view.photometric = view.atmosphere = view.pages = true; };
    const float steps = float(effects.atmosphereSteps);
    require(from(air).reserved[2] == glm::vec4(1, 1, 15, steps) && from(air).fog == stock.fog, "Atmosphere without a resolve");
    require(from(lit).reserved[2] == glm::vec4(0), "Pages or atmosphere drew while off");
    packet.temporal.scale = gpu::TemporalScale::native;
    const auto resolved = from(air);
    require(resolved.reserved[2] == glm::vec4(1, 1, 640, 480) && resolved.fog.z == 15 && resolved.fog.w == steps,
            "The atmosphere took the size of the resolve");

    auto expected = resolved;
    gpu::detail::reverseDepth(expected, packet.clipPlanes);
    const auto reversed = from([&](ViewState& view) { air(view), view.reversed = true; });
    require(same(reversed, expected) && reversed.vp[2].z != resolved.vp[2].z, "Reversed depth changes the drawn matrix alone");
}

void submission() {
    using namespace raysynapse;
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
    using namespace raysynapse;
    static_assert(sizeof(gpu::detail::Constants) == 1024 && sizeof(gpu::detail::Constants) % 256 == 0);
    static_assert(offsetof(gpu::detail::Constants, reserved) == 448);
    static_assert(offsetof(gpu::detail::Constants, finishTone) == 512);
    static_assert(offsetof(gpu::detail::Constants, finishBloom) == 528);

    static_assert(offsetof(gpu::detail::Constants, fog) == 544);
    static_assert(offsetof(gpu::detail::Constants, optics) == 560);
    static_assert(offsetof(gpu::detail::Constants, probes) == 576);

    const gpu::Finish off{};
    require(!off.filmic && !off.luminanceShoulder && off.temperature == 0.f && off.contrast == 1.f && off.saturation == 1.f &&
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
    for (int bad : {-1, 20, 31, 34, 99})
        rejectFinish({.debug = bad});

    for (float bad : {0.f, -1.f, nan, inf, -inf})
        rejectFinish({.focusDistance = bad});
    for (float bad : {-.01f, nan, inf, -inf}) {
        rejectFinish({.shutter = bad});
        rejectFinish({.defocus = bad});
    }
    for (float bad : {-.01f, .99f, 128.01f, nan, inf, -inf})
        rejectFinish({.maxBlurPixels = bad});

    // Disabled vs active packing, equality, and preservation across photometry/atmosphere.
    const gpu::Effects base{};
    const auto baseConstants = gpu::detail::constants(packet, light, base, 512, UINT32_MAX);
    require(baseConstants.finishTone == glm::vec4(0, 0, 1, 1) &&
                baseConstants.finishBloom == glm::vec4(0, 0, 0, 0),
            "Disabled finish must pack inactive identity constants");

    auto room = base;
    room.finish = {.focusDistance = 1.5f, .defocus = 4, .shutter = .25f, .maxBlurPixels = 16};
    require(room.sharesHistory(base), "Lens controls must preserve linear temporal history");
    room.probes = materials::bakeProbes({.lower = {-1,-1,-1}, .upper = {1,1,1}},
                                        [](glm::vec3, glm::vec3) { return glm::vec3(.5f); }, 128);
    auto mist = light;
    mist.fogColor = {.5f, .4f, .1f};
    mist.fogDensity = .01f;
    const auto local = gpu::detail::constants(packet, mist, room, 512, UINT32_MAX);
    require(!room.sharesHistory(base) && local.probes == room.probes &&
                local.fog == glm::vec4(mist.fogColor, mist.fogDensity) &&
                local.optics == glm::vec4(1.5f, 4.f, .25f, 16.f), "Room and lens uniform packing");
    auto fast = room;
    fast.finish.shutter = std::numeric_limits<float>::max();
    gpu::detail::validateFinish(fast.finish);
    require(gpu::detail::constants(packet, mist, fast, 512, UINT32_MAX).optics.z == 1e6f, "The longest shutter keeps streaks finite");
    auto wide = room;
    wide.finish.defocus = std::numeric_limits<float>::max();
    gpu::detail::validateFinish(wide.finish);
    require(gpu::detail::constants(packet, mist, wide, 512, UINT32_MAX).optics.y == 1e6f, "The widest lens keeps its blur finite");

    gpu::Effects normals = base;
    normals.finish.debug = gpu::Finish::shadedNormals;
    auto recovery = base;
    recovery.recoverEdges = true;
    require(!base.recoverEdges && !base.sharesHistory(recovery) && !recovery.sharesHistory(base) &&
                recovery.sharesHistory(recovery), "Changing edge recovery must restart history");
    const auto inspected = gpu::detail::constants(packet, light, normals, 512, UINT32_MAX);
    require(!base.sharesHistory(normals) && !normals.sharesHistory(base) && normals.sharesHistory(normals),
            "Switching in or out of normal inspection must invalidate colour history");
    require(inspected.finishBloom == glm::vec4(0, 6, 1, 0), "Expected shaded normal mode");

    auto mip = base;
    mip.finish.debug = gpu::Finish::albedoMip;
    gpu::detail::validateFinish(mip.finish);
    const auto footprint = gpu::detail::constants(packet, light, mip, 512, UINT32_MAX);
    require(!base.sharesHistory(mip) && !mip.sharesHistory(base) && !normals.sharesHistory(mip) &&
                !mip.sharesHistory(normals) && mip.sharesHistory(mip) && footprint.finishBloom.y == 7,
            "Albedo mip inspection must not reuse normals or scene history");

    auto layers = base;
    layers.finish.debug = gpu::Finish::layers;
    gpu::detail::validateFinish(layers.finish);
    require(!base.sharesHistory(layers) && !layers.sharesHistory(base) && !mip.sharesHistory(layers) &&
                !layers.sharesHistory(normals) && layers.sharesHistory(layers) &&
                gpu::detail::constants(packet, light, layers, 512, UINT32_MAX).finishBloom.y == 8,
            "Layer counts must not enter colour history");
    {
        std::set<std::string_view> names;
        std::set<int> numbers;
        for (const auto& entry : gpu::pictureLayers()) {
            require(names.insert(entry.name).second && numbers.insert(int(entry.layer)).second && *entry.shows,
                    "Every layer has a name and a number of its own");
            require(gpu::pictureLayerNamed(entry.name) == entry.layer &&
                        std::string_view(gpu::pictureLayerName(entry.layer)) == entry.name,
                    "A layer is found by its name");
            auto shown = base;
            shown.finish.layer = entry.layer;
            shown.finish.bloom = .3f;
            shown.finish.defocus = 4;
            shown.finish.sharpen = .5f;
            shown.filterNormals = true;
            render::ViewInput view;
            view.sampling = render::Sampling::temporal;
            gpu::detail::revealLayer(view, shown);
            gpu::detail::validateFinish(shown.finish);
            const bool plain = entry.layer == gpu::PictureLayer::finished, light = entry.layer == gpu::PictureLayer::light;
            const bool surfaces = shown.finish.inspectsSurface(), faults = entry.layer == gpu::PictureLayer::faults;
            require(shown.finish.debug == int(entry.layer) && (shown.finish.bloom > 0) == plain &&
                        (shown.finish.defocus > 0) == plain && (shown.finish.sharpen > 0) == plain,
                    "A layer leaves out what is added to the picture");
            require((view.sampling == render::Sampling::single) == (surfaces || faults) &&
                        bool(shown.filterNormals) == !(surfaces || light || faults),
                    "Values of surfaces are not averaged");
            require(gpu::detail::constants(packet, gpu::Lighting{}, shown, 512, UINT32_MAX).finishBloom.y ==
                        float(int(entry.layer)),
                    "The number of the layer reaches the shaders");
        }
        require(gpu::pictureLayers().front().layer == gpu::PictureLayer::finished && names.size() == 22, "All layers are listed");
        require(gpu::pictureLayerNamed("clusters") == gpu::PictureLayer::clusters &&
                    std::string_view(gpu::pictureLayerName(gpu::PictureLayer::clusters)) == "clusters" &&
                    int(gpu::PictureLayer::clusters) == 19,
                "The clusters layer has its own name and number");
        require(!gpu::pictureLayerNamed("nothing") && !*gpu::pictureLayerName(gpu::PictureLayer(20)), "Unknown layers have no name");
        auto wrong = base;
        wrong.finish.debug = 20;
        rejects([&] { gpu::detail::validateFinish(wrong.finish); });
        auto grey = base, magenta = base;
        grey.finish.debug = int(gpu::PictureLayer::light);
        magenta.finish.debug = int(gpu::PictureLayer::faults);
        require(!grey.sharesHistory(base) && !base.sharesHistory(grey) && !magenta.sharesHistory(grey) && grey.sharesHistory(grey),
                "Light on grey must not enter the history of the picture");
    }
    auto dimmer = base;
    dimmer.reflections = .5f;
    require(!dimmer.sharesHistory(base) && dimmer.sharesHistory(base, true) && !layers.sharesHistory(base, true),
            "Reflection strength keeps colour history only when screen reflections are reserved");
    auto dusk = base, night = base;
    dusk.environmentScale = .5f;
    require(!dusk.sharesHistory(base), "A jump of the environment must restart colour history");
    dusk.continuousLighting = true;
    require(!dusk.sharesHistory(base), "Declaring continuous light restarts colour history once");
    night.environmentScale = .4f;
    night.continuousLighting = true;
    require(night.sharesHistory(dusk), "A smoothly dimmed environment keeps colour history");

    // A turning light lowers the history weight, so that shading does not lag far behind it.
    const auto turned = [](float degrees) {
        const float a = glm::radians(degrees);
        return gpu::detail::turningMemory({0, -2, 0}, {std::sin(a), -std::cos(a), 0});
    };
    require(turned(0) == 1 && turned(.01f) > .99f && turned(1) > base.feedback, "A day keeps its whole history");
    require(std::abs(turned(3) - .7925f) < .001f && turned(90) < .12f, "A fast sun keeps less history");
    // So does lightning, but not by day, at a distance, or while the flash decays.
    raysynapse::render::OpenSky storm;
    storm.tier = raysynapse::render::SkyTier::medium;
    storm.sun = {0, -1, 0};
    storm.clouds.storms[0] = {.radius = 3000, .flashes = 10};
    const auto strikes = raysynapse::render::flashes(raysynapse::render::skyStorm(storm, 0), 0, 600);
    require(!strikes.empty(), "A storm that flashes");
    const auto kept = [&](double from, double to, glm::vec3 eye) {
        auto was = storm, now = storm;
        was.time = strikes[0].start + from, now.time = strikes[0].start + to;
        return gpu::detail::flashMemory(was, now, eye);
    };
    require(kept(-.02, -.005, {}) == 1 && kept(-.005, .03, {}) < .3f, "A strike in the night leaves little of the frame before it");
    require(kept(.2, .216, {}) == 1 && kept(-.005, .03, {60000, 0, 0}) > .95f, "It fades slowly, and far away it changes nothing");
    storm.sun = {0, 1, 0};
    require(kept(-.005, .03, {}) > .95f, "By day it hardly shows");

    // A sun map that follows a walking player moves its footprint every frame. History must survive.
    auto walked = base;
    walked.center += glm::vec3(.07f, 0, -.03f);
    walked.extent = 12;
    require(walked.sharesHistory(base) && base.sharesHistory(walked),
            "Moving the sun map's footprint must preserve linear temporal history");
    walked.bias = .01f;
    require(!walked.sharesHistory(base), "A shadow bias change with the footprint still invalidates history");

    // Packet::hostCut, which automatic exposure and the fog read, ignores Effects::sharesHistory.
    {
        using gpu::ExposureMode;
        const glm::uvec2 size(320, 180);
        const auto manual = ExposureMode::manual, automatic = ExposureMode::automatic;
        require(!walked.sharesHistory(base) && !gpu::detail::hostCut(false, false, size, size, manual, manual),
                "A settings change that cuts colour history must not set Packet::hostCut");
        require(gpu::detail::hostCut(true, false, size, size, manual, manual), "ViewInput::cut sets Packet::hostCut");
        require(gpu::detail::hostCut(false, true, size, size, manual, manual),
                "The first frame or a reset sets Packet::hostCut");
        require(gpu::detail::hostCut(false, false, size, {240, 135}, manual, manual), "A resize sets Packet::hostCut");
        require(gpu::detail::hostCut(false, false, size, size, manual, automatic),
                "An exposure mode change sets Packet::hostCut");
    }

    // Rain over an open sky moves the light in every frame. Only a jump and the host's own changes start history again.
    {
        gpu::Lighting was, now;
        was.direction = {0, 1, 0}, was.radiance = {20, 19, 18}, was.ambient = {1, 1, 1};
        now = was, now.radiance *= .98f, now.ambient += .05f;
        auto compared = was;
        gpu::detail::followSky(compared, now, true);
        require(compared == now, "Weather that comes on must keep the history of an open sky");
        compared = was;
        gpu::detail::followSky(compared, now, false);
        require(compared != now, "Ambient light that the host changed itself starts history again");
        compared = was, now.radiance *= .2f;
        gpu::detail::followSky(compared, now, true);
        require(compared == was, "A jump of the sun starts history again");
    }

    auto stable = base;
    stable.recenter = true;
    const auto centred = gpu::detail::constants(packet, light, stable, 512, UINT32_MAX);
    require(!base.sharesHistory(stable) && centred.finishBloom == glm::vec4(0, 0, 0, 1),
            "Centre correction is independent of grading and invalidates history");

    auto guarded = stable;
    guarded.guardHistory = true;
    const auto both = gpu::detail::constants(packet, light, guarded, 512, UINT32_MAX);
    require(!guarded.sharesHistory(stable) && both.finishBloom == glm::vec4(0, 0, 0, 3),
            "Motion rejection must reset history and keep recentring independent");
    guarded.recenter = false;
    require(gpu::detail::constants(packet, light, guarded, 512, UINT32_MAX).finishBloom.w == 2,
            "Motion rejection alone must not enable recentring");
    auto covered = base;
    covered.finish.coverageBloom = true;
    require(!gpu::detail::finishEnabled(covered.finish) && covered.sharesHistory(base),
            "Coverage extraction is dormant without bloom");
    covered.finish.bloom = .25f;
    require(covered.sharesHistory(base) &&
                gpu::detail::constants(packet, light, covered, 512, UINT32_MAX).finishBloom.z == 2,
            "Coverage extraction is a display-only option");

    const std::array<gpu::Finish, 10> singles{{{.filmic = true},
                                               {.luminanceShoulder = true},
                                               {.filmic = true, .luminanceShoulder = true},
                                              {.temperature = .35f},
                                              {.contrast = 1.25f},
                                              {.saturation = .75f},
                                              {.bloom = .4f},
                                              {.debug = 4}, {.shutter = .25f}, {.defocus = 4}}};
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
                        glm::vec4(setting.luminanceShoulder ? 2.f : setting.filmic ? 1.f : 0.f,
                                  setting.temperature, setting.contrast, setting.saturation) &&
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
            for (float white : {1.f, 4.f})
                require(std::abs(shoulderValue(float(p), float(p), k, white) -
                                 outputGrey(float(p), 1.f, k, white)) < 2e-6f,
                        "The luminance shoulder must preserve neutral cards on both outputs");
            previous = actual;
        }
    }
    require(shoulderChroma(.75f, 1.f) == .75f && shoulderChroma(1.f, 1.f) == .875f &&
                shoulderChroma(100.f, 0.f) == 0.f,
            "Keep the first three quarters of the chroma range linear, soften the rest");
    for (float limit : {.05f, 1.f, 4.f}) {
        float previous = 0;
        for (int step = 1; step <= 256; ++step) {
            const float desired = step * limit / 64;
            const float actual = shoulderChroma(desired, limit);
            require(actual > previous && actual <= desired && actual < limit,
                    "No reversal, boost or hard clipping on the highlight shoulder");
            previous = actual;
        }
    }
    for (auto rgb : {glm::vec3(2.f, .3f, .2f), glm::vec3(.02f, .9f, .6f),
                     glm::vec3(.04f, .1f, 1.5f), glm::vec3(1.f, 0.f, 0.f)}) {
        const glm::vec3 weights(.2126f, .7152f, .0722f);
        const float y = glm::dot(rgb, weights);
        const float low = std::min({rgb.x, rgb.y, rgb.z}), high = std::max({rgb.x, rgb.y, rgb.z});
        for (float white : {1.f, 4.f}) {
            float previous = 0;
            for (int step = -80; step <= 80; ++step) {
                const float light = std::exp2(step / 8.f);
                const float target = shoulderValue(light * y, light * high, 1.25f, white);
                const float desired = std::min(1.2f * target / y, target / (y - low));
                const float scale = shoulderChroma(desired, (white - target) / (high - y));
                const glm::vec3 result = target + (rgb - y) * scale;
                require(target > previous && scale > 0 &&
                            glm::all(glm::greaterThanEqual(result, glm::vec3(-1e-6f))) &&
                            glm::all(glm::lessThanEqual(result, glm::vec3(white + 1e-6f))) &&
                            std::abs(glm::dot(result, weights) - target) < 1e-6f,
                        "Coloured light must brighten continuously and stay in gamut");
                previous = target;
            }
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
    // The knee is evaluated on covered radiance, regardless of footprint.
    // Integrate a one-pixel emitter over two neighbours at every eighth-pixel offset.
    for (int phase = 0; phase <= 8; ++phase) {
        const float u = phase / 8.f;
        const float energy = 8 * u * coveredGain(8 * u, u) + 8 * (1 - u) * coveredGain(8 * (1 - u), 1 - u);
        require(std::abs(energy - 56.f / 15.f) < 1e-5f, "Coverage cannot change integrated light");
    }
    require(coveredGain(0, 0) == 0 && coveredGain(.125f, .25f) == 0 &&
                coveredGain(4, 1) == bloomGain(4) && coveredGain(4, .5f) == bloomGain(8),
            "Dark, translucent and opaque samples must remain distinguishable");
    require(historySupport(0) == 1 && historySupport(.5f) == 1 && historySupport(.75f) == .5f &&
                historySupport(1) == 0 && historySupport(2) == 0,
            "Uncertain history must fade to zero before the hard discontinuity");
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

// Forward spot cone, homogeneous fog and the parallel view vector.
void forwardLighting() {
    using namespace raysynapse;
    namespace fm = forwardMath;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    render::FramePacket<> frame;
    frame.view.screen = {64, 32, 1.f / 64, 1.f / 32};
    frame.opaque = {0};
    frame.instances.resize(1);
    const auto pack = [&](const gpu::Lighting& l) { return gpu::makeUniforms(frame, l, 64, 32, 1); };
    const auto plain = pack({});
    for (const auto& slot : plain.reserved)
        require(slot == glm::vec4(0), "Default lighting leaves every reserved slot zero");

    // Spot packing. A nearly unit axis is accepted and normalized.
    const float inner = std::cos(glm::radians(18.f)), outer = std::cos(glm::radians(26.f));
    const gpu::Lighting torch{.pointPosition = {0, 2, 0},
                              .pointIntensity = {40, 36, 30},
                              .spotDirection = {0, -1.0004f, 0},
                              .spotInnerCos = inner,
                              .spotOuterCos = outer};
    const auto cone = pack(torch);
    require(cone.reserved[0] == glm::vec4(glm::normalize(torch.spotDirection), 1) &&
                std::abs(glm::length(glm::vec3(cone.reserved[0])) - 1) < 1e-6f &&
                cone.reserved[1] == glm::vec4(inner, outer, 1 / (inner - outer), 0) &&
                cone.reserved[2] == glm::vec4(0) && !(torch == gpu::Lighting{}),
            "Spot packing");
    (void)gpu::lightView(torch, {}); // Shared validation accepts it. Pipeline::draw still refuses it.

    // Spot falloff against the cone angle on a floor two units below the source.
    const glm::vec3 source = torch.pointPosition;
    const auto weight = [&](float degrees) {
        const glm::vec3 receiver{2 * std::tan(glm::radians(degrees)), 0, 0};
        return fm::spot(cone, fm::unit(source - receiver));
    };
    for (float degrees : {0.f, 10.f, 17.5f})
        require(weight(degrees) == 1, "Full intensity inside the inner cone");
    for (float degrees : {26.5f, 45.f, 80.f})
        require(weight(degrees) == 0, "No light outside the outer cone");
    float last = 1;
    for (float degrees = 0; degrees <= 35; degrees += .25f) {
        const float w = weight(degrees);
        require(w >= 0 && w <= 1 && w <= last, "Cone falloff is bounded and monotonic");
        last = w;
    }
    const float middle = .5f * (inner + outer);
    const glm::vec3 toMiddle{-std::sqrt(1 - middle * middle), middle, 0}; // Cosine to -Y is middle.
    require(std::abs(fm::spot(cone, toMiddle) - .5f) < 1e-3f, "Half weight halfway between the cosines");
    require(fm::spot(cone, {0, -1, 0}) == 0, "No light behind the source");
    auto wide = torch;
    wide.spotInnerCos = .999f;
    wide.spotOuterCos = -.999f;
    require(pack(wide).reserved[0].w == 1, "A cone wider than a hemisphere is valid");

    // Fog packing and Beer-Lambert blending.
    const gpu::Lighting misty{.fogColor = {.3f, .35f, .4f}, .fogDensity = .08f};
    const auto fogged = pack(misty);
    require(fogged.reserved[2] == glm::vec4(.3f, .35f, .4f, .08f) && fogged.reserved[0] == glm::vec4(0) &&
                fogged.reserved[1] == glm::vec4(0),
            "Fog packing");
    require(pack({.fogColor = {1, 1, 1}}).reserved[2] == glm::vec4(0), "Zero density disables fog");
    const glm::vec3 surface{2, .5f, .1f}, haze{.3f, .35f, .4f};
    require(glm::length(fm::fog(fogged, surface, 0) - surface) < 1e-6f, "No fog at the eye");
    require(glm::length(fm::fog(fogged, surface, 1000) - haze) < 1e-6f,
            "Distant surfaces reach the fog colour");
    require(glm::length(fm::fog(fogged, surface, std::log(2.f) / .08f) - .5f * (surface + haze)) < 1e-5f,
            "Half transmittance at ln 2 over density");
    for (float a : {.5f, 3.f, 12.25f})
        for (float b : {.25f, 7.f}) {
            const auto twice = fm::fog(fogged, fm::fog(fogged, surface, a), b);
            require(glm::length(twice - fm::fog(fogged, surface, a + b)) < 1e-5f,
                    "Consecutive fog segments compose like one homogeneous segment");
        }

    // Invalid input is refused by both entry points.
    const auto refuse = [&](const gpu::Lighting& bad) {
        rejects([&] { (void)pack(bad); });
        rejects([&] { (void)gpu::lightView(bad, {}); });
    };
    const auto spotWith = [&](auto edit) {
        auto bad = torch;
        edit(bad);
        refuse(bad);
    };
    spotWith([&](gpu::Lighting& l) { l.spotOuterCos = inner; });
    spotWith([&](gpu::Lighting& l) { l.spotOuterCos = inner + .01f; });
    spotWith([](gpu::Lighting& l) { l.spotInnerCos = 1.0001f; });
    spotWith([](gpu::Lighting& l) { l.spotOuterCos = -1.0001f; });
    spotWith([&](gpu::Lighting& l) { l.spotInnerCos = nan; });
    spotWith([&](gpu::Lighting& l) { l.spotOuterCos = inf; });
    spotWith([](gpu::Lighting& l) { l.spotDirection = {0, 0, 0}; });
    spotWith([](gpu::Lighting& l) { l.spotDirection = {0, -2, 0}; });
    spotWith([&](gpu::Lighting& l) {
        l.spotDirection = {nan, -1, 0};
        l.spotOuterCos = -1;
    });
    spotWith([](gpu::Lighting& l) {
        l.spotInnerCos = std::numeric_limits<float>::denorm_min();
        l.spotOuterCos = 0;
    });
    // A disabled cone still needs cosines in [-1, 1].
    for (float bad : {-1.0001f, -2.f, -inf, nan})
        refuse({.spotInnerCos = bad});
    refuse({.spotInnerCos = 1.5f});
    require(pack({.spotInnerCos = -1, .spotOuterCos = -1}).reserved[0] == glm::vec4(0),
            "Both cosines at -1 are a valid disabled cone");
    for (float density : {-.01f, nan, inf})
        refuse({.fogColor = {1, 1, 1}, .fogDensity = density});
    for (glm::vec3 colour : {glm::vec3(-.1f, 0, 0), glm::vec3(inf, 0, 0), glm::vec3(0, nan, 0)})
        refuse({.fogColor = colour, .fogDensity = .1f});
    require(pack({.spotDirection = {0, -2, 0}}).reserved[0] == glm::vec4(0),
            "An inactive cone keeps a stored direction without validation of its length");

    // Parallel view in the forward Device. Perspective keeps the exact per-pixel eye vector.
    const glm::vec3 eye{1.5f, 4, -2};
    const glm::vec3 forward = glm::normalize(glm::vec3(.3f, -.8f, .52f));
    const render::Perspective lens{eye, forward, .9f, 1.6f, .1f, 80.f, glm::normalize(glm::vec3(.2f, 1, 0))};
    const auto right = glm::normalize(glm::cross(forward, lens.up));
    const auto vertical = glm::cross(right, forward);
    const auto at = [&](float depth, float x, float y) {
        return eye + forward * depth + right * x + vertical * y;
    };
    const auto perspective = lens.projection() * lens.view();
    const auto lateral = at(9, 2.5f, -1);
    require(!fm::parallelView(perspective) && fm::view(perspective, eye, lateral) == fm::unit(eye - lateral),
            "Perspective lighting is unchanged");
    require(glm::dot(fm::unit(eye - lateral), -forward) < .97f, "Eye vectors fan out away from the axis");

    std::vector<glm::mat4> parallels;
    for (float height : {12.f, 1e-19f, 1e30f}) {
        auto ortho = lens;
        ortho.orthoHeight = height;
        require(ortho.valid(), "Valid parallel lens");
        parallels.push_back(ortho.projection() * ortho.view());
        auto shifted = ortho.projection();
        shifted[3][0] += .37f;
        shifted[3][1] -= .21f;
        parallels.push_back(shifted * ortho.view());
    }
    for (const auto& matrix : parallels) {
        require(fm::parallelView(matrix), "Detect a constant clip W with and without a lens shift");
        const auto axis = fm::view(matrix, eye, at(.1f, 0, 0));
        require(glm::length(axis + forward) < 1e-5f, "Parallel view vector points back along forward");
        for (const auto& p : {at(.1f, 0, 0), at(9, 2.5f, -1), at(80, -7, 5)}) {
            const auto toEye = eye - p;
            const float path = glm::dot(fm::view(matrix, eye, p), toEye);
            require(fm::view(matrix, eye, p) == axis &&
                        std::abs(path - glm::dot(p - eye, forward)) <= 2e-5f * glm::length(toEye) + 1e-6f,
                    "One view vector for every pixel and fog path measured from the eye plane");
        }
    }
    glm::mat4 degenerate(1);
    degenerate[0][1] = 1;
    degenerate[1][1] = 0;
    require(fm::parallelView(degenerate) && fm::view(degenerate, eye, lateral) == fm::unit(eye - lateral),
            "A singular parallel matrix falls back to the eye vector");
}
} // namespace

void hostShaders() {
    using namespace raysynapse;
    using gpu::detail::validateQuality;
    const auto quality = [](std::vector<std::string> names) {
        gpu::Quality q;
        q.photometric = true;
        q.shaders = std::move(names);
        return q;
    };
    validateQuality(quality({"toon", "dissolve_2"}));
    auto pages = quality({"toon"});
    pages.sceneSamples = 4;
    pages.shadowPages = 8;
    pages.pageFilter = gpu::PageFilter::hard;
    validateQuality(pages);
    validateQuality(quality(std::vector<std::string>{}));
    for (const auto& names : std::vector<std::vector<std::string>>{
             {""}, {"Toon"}, {"a-b"}, {"../x"}, {"toon", "toon"}, {std::string(33, 'a')}})
        rejects([&] { validateQuality(quality(names)); });
    std::vector<std::string> many;
    for (int i = 0; i < 17; ++i)
        many.push_back("s" + std::to_string(i));
    validateQuality(quality(many));
    auto lobes = quality(many);
    lobes.lobes = true;
    validateQuality(lobes);
    const auto unsupported = [&](auto change) {
        auto q = quality({"toon"});
        change(q);
        rejects([&] { validateQuality(q); });
    };
    unsupported([](auto& q) { q.photometric = false; });
    unsupported([](auto& q) { q.tracing = gpu::Tracing::automatic; });
    unsupported([](auto& q) { q.sceneSamples = 4, q.sampleCutouts = true; });
    unsupported([](auto& q) { q.shadowPages = 1, q.directionalRefinement = true; });
    unsupported([](auto& q) { q.jointFiltering = true; });
    unsupported([](auto& q) { q.differentialMotion = true; });
    unsupported([](auto& q) { q.sceneSamples = 4, q.separateCoverage = true; });

    render::Scene scene;
    scene.materials.resize(3);
    scene.materials[1].shader = 0;
    scene.materials[2].shader = 1;
    for (unsigned material : {0u, 0u, 1u, 1u, 2u, 0u})
        scene.draws.push_back({.node = 0, .material = material});
    const std::array<unsigned, 6> ids{0, 1, 2, 3, 4, 5};
    std::vector<std::pair<int, size_t>> runs;
    const auto collect = [&](std::span<const unsigned> part, int shader) {
        runs.push_back({shader, part.size()});
    };
    gpu::detail::checkShaders(scene, 2);
    rejects([&] { gpu::detail::checkShaders(scene, 1); });
    rejects([&] { gpu::detail::checkShaders(scene, 0); });
    scene.materials[0].shader = -2;
    rejects([&] { gpu::detail::checkShaders(scene, 2); });
    scene.materials[0].shader = -1;
    gpu::detail::splitShaders(ids, scene, true, collect);
    require(runs == std::vector<std::pair<int, size_t>>{{-1, 2}, {0, 2}, {1, 1}, {-1, 1}}, "Shader runs");
    runs.clear();
    gpu::detail::splitShaders(ids, scene, false, collect);
    require(runs == std::vector<std::pair<int, size_t>>{{-1, 6}}, "Stock scenes stay in one run");
    runs.clear();
    gpu::detail::splitShaders(std::span<const unsigned>{}, scene, true, collect);
    require(runs.empty(), "No draws");
}

// Quality::hostPictures and Pipeline::paint: what is refused, by name, and what a frame has to send.
void hostPictures() {
    using namespace raysynapse::gpu;
    Quality q{.photometric = true};
    q.hostPictures = {{.width = 64, .height = 32}, {.width = 16, .height = 16, .format = Picture::r8}};
    rejects([&] { detail::validateQuality(q); detail::rasterOptions(q).check(); }); // No shader reads them.
    q.shaders = {"soot"};
    detail::validateQuality(q);
    detail::rasterOptions(q).check();
    const auto refusal = [](auto&& call) -> std::string {
        try {
            call();
        } catch (const std::invalid_argument& e) {
            return e.what();
        }
        return {};
    };
    const auto refuses = [&](const char* words, auto change) {
        auto other = q;
        change(other);
        require(refusal([&] { detail::validateQuality(other); }).find(words) != std::string::npos, words);
    };
    refuses("at most 2 pictures, not 3", [](auto& o) { o.hostPictures.push_back({.width = 1, .height = 1}); });
    refuses("hostPictures 0 is 0 by 32", [](auto& o) { o.hostPictures[0].width = 0; });
    refuses("hostPictures 1 is 16 by 8193", [](auto& o) { o.hostPictures[1].height = 8193; });
    refuses("unknown format", [](auto& o) { o.hostPictures[1].format = Picture(7); });

    const std::span<const HostPicture> pictures = q.hostPictures;
    const auto paint = [&](unsigned id, PictureRect r, std::size_t bytes, unsigned stride = 0) {
        return refusal([&] { (void)detail::checkPaint(pictures, id, r, bytes, stride); });
    };
    require(detail::checkPaint(pictures, 0, {0, 0, 64, 32}, 64 * 32 * 4, 0) == 64 &&
                detail::checkPaint(pictures, 1, {15, 15, 1, 1}, 1, 0) == 1 &&
                detail::checkPaint(pictures, 0, {8, 8, 4, 3}, (64 * 2 + 4) * 4, 64) == 64,
            "A whole picture, its last texel and a part of a larger array");
    require(paint(2, {0, 0, 1, 1}, 4).find("picture 2 is not in Quality::hostPictures") != std::string::npos, "Unknown picture");
    for (const PictureRect r : {PictureRect{0, 0, 0, 4}, PictureRect{0, 0, 65, 1}, PictureRect{64, 0, 1, 1}, PictureRect{60, 0, 5, 1},
                                PictureRect{0, 31, 1, 2}, PictureRect{1, 0, UINT32_MAX, 1}})
        require(paint(0, r, 4).find("is empty or lies outside picture 0 of 64 by 32") != std::string::npos, "Outside the picture");
    require(paint(0, {0, 0, 4, 4}, 63).find("got 63 bytes for a rectangle that takes 64") != std::string::npos, "Too few bytes");
    require(!paint(0, {0, 0, 4, 4}, 65).empty() && !paint(1, {0, 0, 4, 4}, 64).empty(), "Too many bytes");
    require(paint(0, {0, 0, 4, 4}, 4096, 3).find("stride of 3 texels") != std::string::npos, "Rows that overlap");
    require(!paint(0, {8, 8, 4, 3}, (64 * 2 + 4) * 4 - 1, 64).empty(), "Too few bytes with a stride");

    detail::PaintedParts parts;
    const auto covers = [&](unsigned x, unsigned y) {
        return std::ranges::any_of(parts.parts(), [&](const PictureRect& r) {
            return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
        });
    };
    parts.add({10, 10, 20, 20}), parts.add({12, 12, 4, 4});
    require(parts.parts().size() == 1, "A part inside another adds nothing");
    parts.add({0, 0, 100, 100});
    require(parts.parts().size() == 1 && covers(99, 99), "A larger part takes the place of what it covers");
    parts.clear();
    require(parts.parts().empty(), "Nothing to send");
    for (unsigned i = 0; i < 400; ++i)
        parts.add({(i * 37) % 1000, (i * 91) % 1000, 1 + i % 9, 1 + i % 5});
    require(parts.parts().size() <= detail::PaintedParts::MOST, "However often a game paints, a frame has few copies");
    for (unsigned i = 0; i < 400; ++i)
        require(covers((i * 37) % 1000, (i * 91) % 1000) && covers((i * 37) % 1000 + i % 9, (i * 91) % 1000 + i % 5), "Every texel is sent");
    parts.clear();
    for (unsigned i = 0; i < 17; ++i)
        parts.add({i == 16 ? 903u : i * 50, 0, 2, 2});
    std::int64_t sent = 0;
    for (const auto& r : parts.parts())
        sent += std::int64_t(r.width) * r.height;
    require(sent < 200, "Parts that are far apart stay apart");
}

// Quality::lobes refuses each unsupported option by name, and routes lobed materials.
void lobes() {
    using namespace raysynapse;
    {
        render::Texture tint{"colour", 2, 1, 2, render::Format::srgb8, {1,2,3,4, 5,6,7,8, 9,10,11,12}};
        render::Texture alpha{"strength", 2, 1, 2, render::Format::rgba8, {0,0,0,21, 0,0,0,42, 0,0,0,63}};
        const auto packed = gpu::detail::packLobePair(&tint, &alpha);
        require(packed.format == render::Format::srgb8 && packed.levels == 2 &&
                    packed.bytes == std::vector<std::uint8_t>{1,2,3,21, 5,6,7,42, 9,10,11,63},
                "Packing changed RGB or lost the scalar mip");
        require(gpu::detail::packLobePair(nullptr, &alpha).bytes[0] == 255 &&
                    gpu::detail::packLobePair(&tint, nullptr).bytes[11] == 255 && tint.bytes[11] == 12,
                "Missing lobe maps must multiply by one without editing source data");
        struct Deferred final : render::TextureSource {
            std::size_t size() const noexcept override { return 12; }
            void read(std::span<std::uint8_t> dst) const override { std::fill(dst.begin(), dst.end(), 27); }
        };
        auto fromFile = alpha;
        fromFile.bytes.clear();
        fromFile.source = std::make_shared<Deferred>();
        const auto mixed = gpu::detail::packLobePair(&tint, &fromFile);
        const auto single = gpu::detail::packLobePair(nullptr, &fromFile);
        const auto coat = gpu::detail::packCoatPair(alpha, fromFile);
        require(mixed.bytes[11] == 27 && single.bytes[0] == 255 && single.bytes[3] == 27 &&
                    !single.source && coat.bytes[9] == 27 && fromFile.bytes.empty(),
                "Deferred channels must keep the original source for the next upload");
        alpha.levels = 1;
        require(!gpu::detail::packable(&tint, &alpha), "Do not replace an independent mip chain");
        alpha.levels = 2;
        alpha.format = render::Format::rgba16f;
        require(!gpu::detail::packable(&tint, &alpha), "Do not quantize high precision maps");
    }
    {
        // A coat's strength in red and roughness in green share one texture.
        render::Texture strength{"strength", 2, 1, 1, render::Format::rgba8, {10,1,2,3, 20,4,5,6}};
        render::Texture gloss{"gloss", 2, 1, 1, render::Format::rgba8, {7,30,8,9, 7,40,8,9}};
        require(gpu::detail::packCoatPair(strength, gloss).bytes == std::vector<std::uint8_t>{10,30,2,3, 20,40,5,6} &&
                    strength.bytes[1] == 1,
                "Packing the coat maps");
        require(gpu::detail::coatPackable(&strength, nullptr) && gpu::detail::coatPackable(nullptr, &gloss) &&
                    gpu::detail::coatPackable(&strength, &strength),
                "One coat image binds as it is");
        gloss.width = 1, gloss.height = 2;
        require(!gpu::detail::coatPackable(&strength, &gloss), "Do not resample a coat map");
        rejects([&] { (void)gpu::detail::packCoatPair(strength, gloss); });
        gloss.width = 2, gloss.height = 1;
        gloss.format = render::Format::bc7;
        require(!gpu::detail::coatPackable(&strength, &gloss), "Do not decode a coat map");
    }
    using gpu::detail::validateQuality;
    const auto refused = [](gpu::Quality q, const std::string& option) {
        q.lobes = true;
        try {
            validateQuality(q);
        } catch (const std::invalid_argument& e) {
            const std::string text = e.what();
            require(text.find("Quality::lobes") != std::string::npos && text.find(option) != std::string::npos,
                    ("Lobe refusal names both options: " + text).c_str());
            return;
        }
        throw std::runtime_error("Quality::lobes accepted " + option);
    };
    validateQuality({.photometric = true, .lobes = true});
    validateQuality({.sceneSamples = 4, .photometric = true, .shadowPages = 8, .outputPass = true, .lobes = true});
    refused({}, "Quality::photometric");
    refused({.tracing = gpu::Tracing::automatic, .photometric = true}, "Tracing::raster");
    const auto air = render::atmosphere::bake();
    refused({.photometric = true, .atmosphere = &air}, "Quality::atmosphere");
    refused({.sceneSamples = 4, .photometric = true, .sampleCutouts = true}, "Quality::sampleCutouts");
    refused({.photometric = true, .shadowPages = 4, .directionalRefinement = true}, "Quality::directionalRefinement");
    refused({.photometric = true, .jointFiltering = true}, "Quality::jointFiltering");
    refused({.photometric = true, .differentialMotion = true}, "Quality::differentialMotion");
    refused({.sceneSamples = 4, .photometric = true, .separateCoverage = true}, "Quality::separateCoverage");
    gpu::Quality compact{.photometric = true, .shadowPages = 4};
    compact.pageFilter = gpu::PageFilter::compact;
    refused(compact, "Quality::pageFilter");
#ifdef RAYSYNAPSE_MATERIAL_MAPS // Otherwise refused earlier for the build.
    refused({.photometric = true, .materialMaps = true}, "Quality::materialMaps");
#endif
    gpu::Quality bend{.photometric = true};
    bend.computeBend = true;
    refused(bend, "Quality::computeBend");
    // GPU skinning draws with lobes. validateQuality only tests the pointer. It is never read.
    gpu::Quality skinned{.photometric = true, .lobes = true};
    skinned.skinning = reinterpret_cast<const render::Skinning*>(&skinned);
    validateQuality(skinned);
    // Lobed surfaces consume the shared result.
    gpu::Quality reflecting{.photometric = true};
    reflecting.screenReflections = true;
    validateQuality(reflecting);
    reflecting.lobes = true;
    validateQuality(reflecting);
    // Ambient occlusion draws with lobes and darkens lobed surfaces too (docs/ambient-occlusion.md).
    gpu::Quality occluded{.photometric = true, .lobes = true};
    occluded.ambientOcclusion = true;
    validateQuality(occluded);

    render::Scene scene;
    scene.materials.resize(4);
    scene.materials[1].shader = 0;
    scene.materials[2].lobes.sheenColour = glm::vec3(.5f);
    scene.materials[3].lobes.transmission = 1;
    for (unsigned material : {0u, 2u, 3u, 2u, 1u, 3u})
        scene.draws.push_back({.node = 0, .material = material});
    const std::array<unsigned, 6> ids{0, 1, 2, 3, 4, 5};
    std::vector<std::pair<int, size_t>> runs;
    const auto collect = [&](std::span<const unsigned> part, int shader) { runs.push_back({shader, part.size()}); };
    gpu::detail::splitShaders(ids, scene, true, 1, collect);
    require(runs == std::vector<std::pair<int, size_t>>{{-1, 1}, {1, 3}, {0, 1}, {1, 1}}, "Lobed runs");
    runs.clear();
    gpu::detail::splitShaders(ids, scene, true, collect);
    require(runs == std::vector<std::pair<int, size_t>>{{-1, 4}, {0, 1}, {-1, 1}}, "Without Quality::lobes");
    std::vector<unsigned> later, now;
    const auto keep = [&](auto part) { now.insert(now.end(), part.begin(), part.end()); };
    gpu::detail::holdLobes(std::span(ids).subspan(1, 3), scene, &later, nullptr, keep);
    require(now == std::vector<unsigned>{1, 3} && later == std::vector<unsigned>{2}, "Transmissive draws wait");
    require(!gpu::detail::anyScattering(ids, scene), "No skin yet");
    scene.materials[2].lobes.scatter = 1;
    for (const bool blur : {false, true}) {
        std::vector<unsigned> skin;
        now.clear(), later.clear();
        gpu::detail::holdLobes(std::span(ids).subspan(1, 3), scene, nullptr, blur ? &skin : nullptr, keep);
        require(later.empty() && now == (blur ? std::vector<unsigned>{2} : std::vector<unsigned>{1, 2, 3}) &&
                    skin == (blur ? std::vector<unsigned>{1, 3} : std::vector<unsigned>{}),
                "Only a blurred view holds its scattering draws");
        now.clear(), skin.clear();
        gpu::detail::holdLobes(std::span(ids).subspan(1, 3), scene, &later, &skin, keep);
        require(now.empty() && later == std::vector<unsigned>{2} && skin == std::vector<unsigned>{1, 3}, "Both wait apart");
    }
    require(gpu::detail::anyScattering(ids, scene) && !gpu::detail::anyScattering(std::span(ids).first(1), scene),
            "Scattering draws found");
    gpu::Effects shown;
    require(gpu::detail::scatterShown(shown), "Shown by default");
    for (auto hide : {+[](gpu::Effects& e) { e.scatterBlur = false; }, +[](gpu::Effects& e) { e.disableLobes = true; },
                      +[](gpu::Effects& e) { e.measurement = gpu::Measurement::illuminance; },
                      +[](gpu::Effects& e) { e.finish.debug = gpu::Finish::layers; }}) {
        auto e = shown;
        hide(e);
        require(!gpu::detail::scatterShown(e), "The blur needs a view that shows its surfaces");
    }
    // Each copy of the light is half as large as the one before, to the texel, and holds all of the view.
    for (const glm::uvec2 view : {glm::uvec2(1920, 1080), {1919, 1079}, {191, 640}, {63, 64}, {5, 9}, {1, 1}, {16384, 3}}) {
        const auto levels = gpu::detail::scatterLevels(view);
        for (const unsigned side : {view.x, view.y}) {
            const auto padded = gpu::detail::scatterPadded(side, view);
            require(padded >= side && padded - side < 64 && padded % (1u << (levels - 1)) == 0, "The blur's images halve evenly");
            for (unsigned level = 0; level < levels; ++level) {
                const auto part = gpu::detail::scatterSide(side, level);
                require(part >= 1 && part <= padded >> level && part << level >= side, "A copy covers its view");
            }
        }
        require(levels >= 1 && levels <= 7 && std::min(view.x, view.y) >> (levels - 1) >= 1, "A copy has a texel of the view");
    }
    // 12 bytes for each sample, and two images of 8 bytes with their copies.
    require(gpu::detail::scatterBytes(64, 64, 4) == 64 * 64 * 48 + 16 * (4096 + 1024 + 256 + 64 + 16 + 4 + 1), "The blur's memory");
    scene.materials[2].lobes.scatter = 0;
    require(gpu::detail::anyTransmissive(ids, scene) && !gpu::detail::anyTransmissive(std::span(ids).first(2), scene),
            "Transmissive draws found");
    gpu::detail::checkShaders(scene, 1);
    scene.materials[2].shader = 0; // A host shader wins and draws without the lobes.
    gpu::detail::checkShaders(scene, 1);
    runs.clear();
    gpu::detail::splitShaders(ids, scene, true, 1, collect);
    require(runs == std::vector<std::pair<int, size_t>>{{-1, 1}, {0, 1}, {1, 1}, {0, 2}, {1, 1}}, "Host wins");
    scene.materials[2].shader = -1;
    scene.materials[3].lobes.ior = .5f;
    rejects([&] { gpu::detail::checkShaders(scene, 1); });

    // The forward Device refuses each lobe it would drop, naming the material and field.
    const auto forward = [&](auto change, const char* field) {
        render::Scene one;
        one.materials.resize(2);
        one.materials[1].name = "Window";
        change(one.materials[1].lobes);
        try {
            gpu::detail::checkForwardLobes(one);
        } catch (const std::invalid_argument& e) {
            const std::string text = e.what();
            require(text.contains("Window") && text.contains(std::string("MaterialLobes::") + field), text.c_str());
            return;
        }
        throw std::runtime_error(std::string("The forward Device accepted ") + field);
    };
    forward([](auto& l) { l.transmission = .5f; }, "transmission");
    forward([](auto& l) { l.ior = 1.33f; }, "ior");
    forward([](auto& l) { l.sheenColour = glm::vec3(.2f); }, "sheenColour");
    forward([](auto& l) { l.specularColour.g = .5f; }, "specular");
    forward([](auto& l) { l.scatter = .5f; }, "scatter");
    forward([](auto& l) { l.iris = .2f, l.ior = 1.336f; }, "iris");
    forward([](auto& l) { l.anisotropy = .5f, l.anisotropyMap = 0; }, "anisotropyMap");
    forward([](auto& l) { l.coatRoughness = .1f, l.coatMap = 0; }, "coatMap");
    forward([](auto& l) { l.coatRoughness = .1f, l.coatNormalMap = 0; }, "coatNormalMap");
    // Lobe maps bind white, or the direction fallback, where a material has none, and an
    // index outside the scene is refused naming the material and the map.
    {
        render::Scene scene;
        scene.materials.resize(2);
        scene.materials[1].name = "Velvet";
        scene.materials[1].lobes.sheenColour = glm::vec3(.5f);
        scene.textures.push_back({"cloth", 1, 1, 1, render::Format::srgb8, {200, 100, 50, 255}});
        scene.materials[1].lobes.sheenColourMap = 0;
        (void)render::bindMaterials(scene);
        const auto maps = render::bindLobeMaps(scene);
        const auto size = scene.textures.size();
        require(render::bindLobeMaps(scene) == maps && scene.textures.size() == size, "A second bind grew the scene");
        const auto& direction = scene.textures[maps[0][3]];
        require(direction.format == render::Format::rgba16f && direction.name == render::lobeDirectionName,
                "The direction fallback is not the half-float map");
        require(maps[1][1] == 0 && maps[1][0] == maps[0][0] && maps[0][0] != 0, "Lobe maps bound out of order");
        const auto& flat = scene.textures[maps[1][8]];
        require(flat.bytes.size() >= 4 && flat.bytes[0] == 128 && flat.bytes[1] == 128 && flat.bytes[2] == 255 &&
                    maps[1][6] == maps[0][0] && maps[1][7] == maps[0][0],
                "A coat without maps binds white and a flat normal");
        scene.materials[1].lobes.sheenColourMap = int(size);
        try {
            (void)render::boundLobeMaps(scene);
            throw std::runtime_error("A lobe map outside the scene was bound");
        } catch (const std::invalid_argument& e) {
            const std::string text = e.what();
            require(text.contains("Velvet") && text.contains("sheenColourMap"), text.c_str());
        }
    }
    // Negative control: glTF anisotropy and the stock surface are drawn and accepted.
    render::Scene brushed;
    brushed.materials.resize(1);
    brushed.materials[0].lobes.anisotropy = .8f;
    gpu::detail::checkForwardLobes(brushed);
    // A coat with its own roughness draws there as the stock coat.
    brushed.materials[0].lobes.coatRoughness = .1f;
    gpu::detail::checkForwardLobes(brushed);
}

void lightLayers() {
    using namespace raysynapse;
    using render::lights::EVERY_LAYER;
    const gpu::Lighting plain;
    require(plain.layers == EVERY_LAYER && gpu::detail::layerWord(plain) == 0, "The sun reaches every layer");
    require(gpu::detail::layerWord(plain, true) == 1, "A lamp that leaves out a layer turns the test on");
    for (const std::uint32_t layers : {1u, 2u, ~2u, 0u, 0x8000u}) {
        auto sun = plain;
        sun.layers = layers;
        for (const std::uint32_t draw : {1u, 2u, 3u, 0u, 0xffffu}) {
            // Mirrors sunReaches in shaders/types.slang.
            const float word = gpu::detail::layerWord(sun), packed = render::detail::packLayers(draw, false);
            const bool reaches = word <= 1 || (unsigned(std::abs(packed)) & 0xffffu & ~(unsigned(word) - 1)) != 0;
            require(reaches == ((layers & draw) != 0), "The sun reaches the draws that share a layer");
        }
    }
    auto wrong = plain;
    wrong.layers = 1u << 16;
    rejects([&] { gpu::validateLighting(wrong); });
}

void outlines() {
    using namespace raysynapse;
    const glm::uvec2 size(1280, 720);
    render::Perspective lens{{1, 2, 6}, glm::normalize(glm::vec3(-.1f, -.2f, -1)), .8f, 16.f / 9, .05f, 200};
    for (const bool parallel : {false, true}) {
        lens.orthoHeight = parallel ? 7.f : 0.f;
        const auto straight = lens.projection() * lens.view();
        // The shift that temporal sampling adds to a projection.
        auto shifted = lens.projection();
        const glm::vec2 offset(.37f / float(size.x), -.21f / float(size.y));
        for (int axis = 0; axis < 2; ++axis)
            shifted[parallel ? 3 : 2][axis] += (parallel ? -2 : 2) * offset[axis];
        const auto jitter = parallel ? glm::vec2(.5f * shifted[3][0], -.5f * shifted[3][1])
                                     : glm::vec2(-.5f * shifted[2][0], .5f * shifted[2][1]);
        const auto steady = gpu::detail::steadyView(shifted * lens.view(), jitter);
        for (int i = 0; i < 4; ++i)
            require(glm::length(steady[i] - straight[i]) < 1e-5f, "An outline does not shake with the samples");

        const render::Bounds box{{.4f, 1, 0}, {.5f, 1, .3f}};
        const auto area = gpu::detail::outlineArea(steady, {&box, 1}, size, 4);
        require(area.z > 8 && area.w > 8 && area.x + area.z <= size.x && area.y + area.w <= size.y, "The area lies in the picture");
        const auto matrix = gpu::detail::outlineMatrix(steady, lens, size, area);
        const auto depth = gpu::detail::outlineDepth(lens);
        for (int corner = 0; corner < 8; ++corner) {
            const auto world = box.center + box.half * glm::vec3(corner & 1 ? 1 : -1, corner & 2 ? 1 : -1, corner & 4 ? 1 : -1);
            const auto place = [](glm::vec4 p, glm::vec2 view) { return (glm::vec2(p.x, -p.y) / p.w * .5f + .5f) * view; };
            const auto whole = place(straight * glm::vec4(world, 1), size);
            const auto drawn = matrix * glm::vec4(world, 1);
            const auto part = place(drawn, {area.z, area.w});
            require(glm::length(part + glm::vec2(area) - whole) < .01f, "The area holds the pixels of the picture");
            require(part.x >= 4 && part.y >= 4 && part.x <= float(area.z) - 4 && part.y <= float(area.w) - 4,
                    "The area leaves room for the line");
            const float d = drawn.z / drawn.w, away = glm::dot(world - lens.eye, lens.forward);
            require(d > 0 && d < 1 && std::abs((depth.x > 0 ? depth.x / d : depth.y + depth.z * d) - away) < 1e-3f,
                    "The depth gives back the distance");
        }
        const render::Bounds aside{{400, 0, 0}, {1, 1, 1}}, behind{lens.eye - lens.forward * 20.f, {1, 1, 1}},
            around{lens.eye, {3, 3, 3}};
        require(gpu::detail::outlineArea(steady, {&aside, 1}, size, 4) == glm::uvec4(0), "Nothing to do beside the view");
        if (!parallel) {
            require(gpu::detail::outlineArea(steady, {&behind, 1}, size, 4) == glm::uvec4(0), "Nothing to do behind the eye");
            require(gpu::detail::outlineArea(steady, {&around, 1}, size, 4) == glm::uvec4(0, 0, size.x, size.y),
                    "A draw around the eye takes the whole picture");
        }
    }

    // A straight edge that covers part of a pixel gets a line of exactly its width beside it.
    for (const float width : {1.f, 2.f, 3.5f, 16.f})
        for (const float cover : {.25f, .5f, 1.f}) {
            float sum = 0;
            for (int x = 0; x < 20; ++x)
                sum += outlineMath::outlineCover(outlineMath::outlineEdge(float(x), 0, cover), width, x ? 0.f : cover);
            require(std::abs(sum - width) < 1e-4f, "A line has its width wherever the edge falls");
        }
    require(!outlineMath::outlineHides(0, 5, 0) && !outlineMath::outlineHides(4.96f, 5, .05f) &&
                outlineMath::outlineHides(4.9f, 5, .05f) && !outlineMath::outlineHides(6, 5, .05f),
            "Open sky, the surface itself and what lies behind it hide nothing");

    // The images grow in steps and never shrink while the picture keeps its size.
    using gpu::detail::outlineImage;
    const auto first = outlineImage({0, 0}, {0, 0, 200, 300}, size);
    require(first.x >= 200 && first.y >= 300 && first.x <= size.x && first.y <= size.y &&
                outlineImage(first, {5, 5, 100, 100}, size) == first && outlineImage(first, {0, 0, size.x, size.y}, size) == size,
            "Images hold the area and no more than the picture");
    // A window and a taller render target take turns with one pair of images.
    const glm::uvec2 window(960, 540), target(480, 720), largest(960, 720);
    const auto tall = outlineImage({0, 0}, {0, 0, 300, 700}, target, largest);
    require(tall.y >= 700 && tall.y <= target.y && outlineImage(tall, {0, 0, 200, 300}, window, largest) == tall,
            "Views that take turns keep the images");
    require(outlineImage(tall, {0, 0, 200, 300}, window).y <= window.y, "Without the taller view they shrink again");

    gpu::Effects effects;
    require(!effects.outlines[0].shows(), "No outline by default");
    effects.outlines[2] = {.line = {1, .6f, .2f, 1}, .width = 3};
    require(effects.sharesHistory({}), "An outline lies over the finished picture");
    const std::vector<gpu::detail::Outlined> marks{{4, 3, 0}};
    const float reach = gpu::detail::outlineReach(effects.outlines, marks);
    require(reach == 4, "Search one pixel past the line");
    const auto frame = gpu::detail::outlineFrame(effects.outlines, .05f, lens, {1, 2, 30, 40}, reach, 0);
    require(frame.looks[8] == effects.outlines[2].line && frame.widths[0].z == 3 && frame.place == glm::vec4(1, 2, 30, 40),
            "Each outline keeps its place in the constants");
    gpu::detail::validateOutlines(effects.outlines, .05f);
    rejects([&] { gpu::detail::validateOutlines(effects.outlines, -1); });
    for (const auto& wrong : {gpu::Outline{.line = {2, 0, 0, 1}}, gpu::Outline{.fill = {0, 0, 0, -1}},
                              gpu::Outline{.width = 0}, gpu::Outline{.width = 255}})
        rejects([&] { gpu::detail::validateOutlines({&wrong, 1}, 0); });
    effects.outlines[2].width = gpu::detail::widestOutline;
    gpu::detail::validateOutlines(effects.outlines, 0);
    require(gpu::detail::outlineReach(effects.outlines, marks) == 255, "The widest line uses all eight bits of the distance");
    gpu::Quality quality{.photometric = true};
    quality.outlineSamples = 4;
    gpu::detail::validateQuality(quality);
    quality.outlineSamples = 2;
    rejects([&] { gpu::detail::validateQuality(quality); });
    quality.outlineSamples = 1;
    quality.photometric = false;
    rejects([&] { gpu::detail::validateQuality(quality); });
}

// Debug shapes: the constants of both lenses, the maths the shader shares and the setting.
void debugShapes() {
    using namespace raysynapse;
    using debugMath::debugCover;
    using debugMath::debugHides;
    for (const float parallel : {0.f, 12.f}) {
        const render::Perspective lens{.eye = {3, 2, 8}, .forward = glm::normalize(glm::vec3(-.3f, -.2f, -1)), .fovY = .9f,
                                       .aspect = 16.f / 9, .nearClip = .1f, .farClip = 200, .orthoHeight = parallel};
        const glm::uvec2 size(1280, 720);
        const auto frame = gpu::detail::debugFrame(lens, size, 0);
        // What the vertex program does with a point lands where the camera puts it.
        for (const glm::vec3 world : {glm::vec3(0), glm::vec3(2, 1, -4), glm::vec3(-3, -1, 1)}) {
            const auto way = world - glm::vec3(frame.eye);
            const glm::vec3 seen(glm::dot(way, glm::vec3(frame.right)), glm::dot(way, glm::vec3(frame.up)),
                                 glm::dot(way, glm::vec3(frame.forward)));
            const float w = frame.eye.w > 0 ? 1.f : seen.z;
            const auto clip = lens.projection() * lens.view() * glm::vec4(world, 1);
            require(glm::length(glm::vec2(seen.x / frame.right.w, seen.y / frame.up.w) / w - glm::vec2(clip) / clip.w) < 1e-4f,
                    "A debug shape stands where the scene has that point");
            require(std::abs(seen.z - glm::dot(world - glm::vec3(lens.eye), glm::vec3(lens.forward))) < 1e-4f,
                    "Its distance is measured as the scene measures its own");
        }
        render::DebugDraw shapes;
        gpu::detail::DebugWork work;
        shapes.line({0, 0, 0}, {1, 0, 0}).text({0, 0, 0}, "ok");
        work.prepare(shapes, lens, size);
        require(work.active() && work.stats.lines == work.records.size() && work.stats.labels == 1, "A view gets its shapes");
        work.clear();
        require(!work.active() && work.stats == render::DebugDrawStats{}, "The next one starts empty");
    }
    require(debugCover(0, 2) == 1 && debugCover(1, 2) == .5f && debugCover(1.5f, 2) == 0, "A line covers its width");
    require(!debugHides(0, 50) && !debugHides(10, 10) && !debugHides(9.99f, 10), "Sky and its own surface hide nothing");
    require(debugHides(9.9f, 10) && debugHides(400, 410) && !debugHides(400, 401), "What stands in front hides, near and far");

    render::DebugDraw shapes;
    gpu::Effects effects;
    effects.debugDraw = &shapes;
    require(effects.sharesHistory({}), "Debug shapes lie over the finished picture");
    struct Panels final : gpu::LastPass {
        void draw(const Frame&) override {}
    } panels;
    effects.lastPass = &panels;
    require(effects.sharesHistory({}), "So do the panels of the game");
    gpu::Quality quality{.photometric = true};
    quality.debugDraw = true;
    gpu::detail::validateQuality(quality);
    quality.photometric = false;
    rejects([&] { gpu::detail::validateQuality(quality); });
}

// Soft openings in occluders: the setting, the maths that the shaders share and the draws that it
// selects.
void cutaways() {
    using namespace raysynapse;
    using cutawayMath::cutawayGrain;
    using cutawayMath::cutawayShare;
    // A roof 3 m in front of the place, with a hole of 2 m that fades over its outer half.
    const auto share = [](float off, float gap = 3) { return cutawayShare(gap, off, 2, .5f, .5f, 1); };
    require(share(0) == 1 && share(1) == 1 && share(2) == 0 && share(5) == 0, "Open in the middle, whole outside");
    require(share(1.5f) == .5f, "Half gone in the middle of the edge");
    for (float off = 0, last = 1; off < 2.2f; off += .01f) {
        const float now = share(off);
        require(now <= last && last - now < .02f, "The edge falls evenly, without a step");
        last = now;
    }
    require(share(0, .5f) == 0 && share(0, -2) == 0 && share(0, .75f) == .5f && share(0, 1) == 1,
            "What stands beside or behind the place stays, and what leans towards it opens gradually");
    require(cutawayShare(3, 0, 0, .5f, .5f, 1) == 0 && cutawayShare(3, 0, 2, .5f, .5f, .25f) == .25f &&
                cutawayShare(1e30f, 0, 2, .5f, 0, 1) == 1,
            "No radius opens nothing, and the strength limits the middle");
    // The grain spreads its thresholds evenly over a few pixels and over the frames.
    for (const float turn : {0.f, .618034f, .4f}) {
        std::array<int, 8> found{};
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                const float grain = cutawayGrain(float(x), float(y), turn);
                require(grain >= 0 && grain < 1, "A threshold is a share");
                ++found[size_t(grain * 8)];
            }
        for (const int n : found)
            require(std::abs(n - 512) < 30, "Every threshold is as frequent");
    }

    gpu::Effects effects;
    require(!effects.cutaways[0].opens() && gpu::detail::cutawayData(effects.cutaways)[0].place.w == 0, "Closed by default");
    effects.cutaways[1] = {.position = {1, 2, 3}, .radius = 2.5f, .softness = .4f, .margin = .6f};
    effects.cutaways[2] = {.position = {4, 5, 6}, .radius = 1, .strength = 0};
    effects.cutaways[3] = {.position = {7, 8, 9}, .radius = 3};
    const auto data = gpu::detail::cutawayData(effects.cutaways, .25f);
    require(data[0].place == glm::vec4(1, 2, 3, 2.5f) && data[0].shape == glm::vec4(.4f, .6f, 1, .25f) &&
                data[1].place == glm::vec4(7, 8, 9, 3) && data[2].place.w == 0 && data[3].place.w == 0,
            "The holes that open come first, without gaps");
    require(effects.sharesHistory({}), "A hole that follows somebody keeps the history");
    gpu::detail::validateCutaways(effects.cutaways);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const auto& wrong : {gpu::Cutaway{.radius = -1}, gpu::Cutaway{.radius = nan}, gpu::Cutaway{.softness = 0},
                              gpu::Cutaway{.softness = 1.1f}, gpu::Cutaway{.margin = -1}, gpu::Cutaway{.strength = 2},
                              gpu::Cutaway{.position = {nan, 0, 0}}})
        rejects([&] { gpu::detail::validateCutaways({&wrong, 1}); });

    // The mark shares a number with the light layers and the switch for reflections.
    for (const std::uint32_t layers : {0u, 1u, 0x8000u, 0xffffu})
        for (const bool reflects : {false, true})
            for (const bool cut : {false, true})
                for (const bool bends : {false, true})
                    for (const bool weathers : {false, true}) {
                        const float word = render::detail::packLayers(layers, reflects, cut, bends, weathers);
                        require((std::uint32_t(std::abs(word)) & 0xffff) == layers && (word > 0) == reflects &&
                                    render::detail::packedCutaway(word) == cut && render::detail::packedBends(word) == bends &&
                                    render::detail::packedWeathers(word) == weathers,
                                "Layers, reflections and the marks do not disturb one another");
                        require(render::detail::packedWetting(word) == render::Wetting::automatic, "A material that says nothing is automatic");
                        for (const auto wetting : {render::Wetting::sealed, render::Wetting::porous, render::Wetting::foliage}) {
                            const float stated = render::detail::packLayers(layers, reflects, cut, bends, weathers, wetting);
                            // The shaders read the bits 19 and 20. The half of an empty mask must survive beside them.
                            require((std::uint32_t(std::abs(stated)) >> 19 & 3) == std::uint32_t(wetting) &&
                                        render::detail::packedWetting(stated) == wetting &&
                                        std::abs(stated) - std::abs(word) == float(std::uint32_t(wetting) << 19) && (stated > 0) == reflects &&
                                        (std::uint32_t(std::abs(stated)) & 0x7ffff) == (std::uint32_t(std::abs(word)) & 0x7ffff),
                                    "How a material gets wet does not disturb the rest");
                        }
                    }
    std::vector<render::Instance> instances(3);
    instances[1].surface.w = .5f;
    instances[2].emissive.w = render::detail::packLayers(1, true, true);
    gpu::detail::Constants frame{};
    const auto holes = [&] {
        const gpu::detail::Holes masked(instances, frame);
        return std::array{masked(0), masked(1), masked(2)};
    };
    require(holes() == std::array{false, true, false}, "Nothing changes for a roof while no hole is open");
    frame.cutaways[0].place.w = 1;
    require(holes() == std::array{false, true, true}, "An open hole draws the roof with an alpha test");
    try {
        (void)gpu::detail::Holes(instances)(3);
        require(false, "Accepted a draw that does not exist");
    } catch (const std::out_of_range&) {
    }
    require(gpu::detail::mirrorConstants(frame, {}).cutaways[0].place.w == 0, "A mirror shows the whole roof");
}

#ifdef __EMSCRIPTEN__
// Every staged program of the browser goes through this reader. The native ones are in their diagnostic tests.
void missingPrograms() {
    const auto folder = std::filesystem::temp_directory_path() / "raysynapse-missing-program-tests";
    std::filesystem::create_directories(folder);
    struct Reader : raysynapse::webgpu::ScenePass {
        using ScenePass::names;
    };
    const auto refused = [&] {
        try {
            (void)Reader::names(folder, "absent-ps", "main");
        } catch (const std::runtime_error& error) {
            return std::string_view(error.what()).starts_with("Missing shader") &&
                   std::string_view(error.what()).ends_with("absent-ps.wgsl");
        }
        return false;
    };
    require(refused(), "A program that was not staged is refused by name");
    std::ofstream(folder / "absent-ps.wgsl") << "fn main() {}";
    require(!refused(), "The folder works once it is repaired");
    std::filesystem::remove_all(folder);
    require(refused(), "Nothing is kept from an earlier read");
}
#endif

int main() try {
#ifdef __EMSCRIPTEN__
    missingPrograms();
#endif
    lightLayers();
    outlines();
    debugShapes();
    cutaways();
    widthEdits();
    mixedWidths();
    posedWidths();
    frontCapture();
    bindings();
    lobes();
    hostShaders();
    hostPictures();
    bends();
    qualityRanges();
    mirroredViews();
    probeFieldCuts();
    probeHitPrefix();
    probeSolidity();
    probeColumns();
    probeTurnMover();
    probeSunTurn();
    diffuseTextureMips();
    diffuseReservations();
    diffuseTreeRelocation();
    diffuseMeshes();
    diffuseChanges();
    diffuseEdits();
    panelFaces();
    panelTranslation();
    diffuseSets();
    cameraVersions();
    transport();
    skinRanges();
    skinGrowth();
    fields();
    fieldGraph();
    resolvePrograms();
    resolveFrames();
    opaqueRuns();
    localPageWords();
    depthOrder();
    options();
    submission();
    viewConstants();
    forwardLighting();
    finish();
    displayCurves();
    bloomKernel();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
