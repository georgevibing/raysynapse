#pragma once
#include "ambient-occlusion.hpp"
#include "contact-shadows.hpp"
#include "ray-shadows.hpp"
#include "clusters.hpp"
#include "diffuse-cache.hpp"
#include "diffuse-set.hpp"
#include "hidden.hpp"
#include "baked-draws.hpp"
#include "light-points.hpp"
#include "device.hpp"
#include "frame-stats.hpp"
#include "last-pass.hpp"
#include "lost-device.hpp"
#include "outline.hpp"
#include "picture-layers.hpp"
#include "debug-draw.hpp"
#include "cutaway.hpp"
#include "output.hpp"
#include "upscaling.hpp"
#include "upscaling/view.hpp"
#include "focus.hpp"
#include "field.hpp"
#include "fog.hpp"
#include "fog-environment.hpp"
#include "open-sky.hpp"
#include "shelter.hpp"
#include "weather.hpp"
#include "pictures.hpp"
#include "pose-need.hpp"
#include "../render/ray-versions.hpp"
#include "reflections.hpp"
#include "resolve.hpp"
#include "raster-rules.hpp"
#include <cmath>
#include <optional>
#include <map>
#include "../materials/probes.hpp"
#include "../render/bend.hpp"
#include "../render/lightning.hpp"
#include "../render/memory.hpp"
#include "../render/profile.hpp"
#include "../render/shadow-pages.hpp"
#include "../render/body-shade.hpp"
#include "../render/renderer.hpp"
#include "../render/transparency.hpp"
#include "vertex-motion.hpp"
#include "volume.hpp"

namespace raysynapse::render::atmosphere {
struct Atlas;
}
namespace raysynapse::render {
class Skinning;
class Terrain;
struct TerrainLayers;
}
namespace raysynapse::materials {
struct Environment;
struct SkyPicture;
}
namespace raysynapse::gpu {
namespace passes {
struct Submission;
}

namespace detail {
struct TerrainPack;

// Whether a draw can receive screen-space reflections. Unlit surfaces, draws without DrawStyle::reflects and hair without
// a host program never do. Of the others, a host program, an ORM map, active lobes or `liveMaps` always qualify, because
// they can change the roughness, and so does DrawStyle::weathers with `wet`. The rest needs a roughness of at most `limit`.
// The .001 margin covers the rounding of unmapped roughness in encodeSurface.
inline bool canReflect(const render::Scene& scene, const render::Instance& instance, unsigned id, float limit,
                       bool liveMaps = false, bool wet = false) {
    if (instance.detail.w != 0 || instance.emissive.w < 0)
        return false;
    const auto& m = scene.materials[scene.draws[id].material];
    if (m.shader < 0 && m.lobes.hair > 0)
        return false;
    return liveMaps || (wet && render::detail::packedWeathers(instance.emissive.w)) || m.shader >= 0 || m.orm >= 0 || m.lobes.active() || instance.surface.x <= limit + .001f;
}
}
// Name of the engine's terrain layer program in Quality::shaders. Stage it with
// raysynapse_stage_terrain_layers. See docs/terrain.md#textured-layers.
inline constexpr const char* terrainLayersShader = "terrain_layers";
enum class ShadowTechnique { raster, rayTraced };
// How surfaces with MaterialLobes::scatter draw. none: no such surface is in view. edge: a softened
// terminator. blur: a screen-space blur of their light. Blended surfaces and mirrored views always
// use edge.
enum class ScatterMode { none, edge, blur };
// Edge filter for shadow pages, from highest quality to lowest cost. Fixed when the pipeline is
// created. hard ignores emitter radius and penumbra on pages only.
enum class PageFilter { soft, compact, hard };
// Multisample coverage and directional shadow-map edge in pixels.
struct RasterProfile {
    unsigned sceneSamples = 1, shadowResolution = 1024;
    bool operator==(const RasterProfile&) const = default;
};
// Opaque rectangular proxy. Cross(u, v) faces the emitting/reflecting side.
struct IndirectSurface {
    glm::vec3 center{}, u{}, v{}; // World metres, two perpendicular half-axes.
    glm::vec3 albedo{}, emission{}; // Diffuse reflectance and outgoing linear RGB radiance.
    bool operator==(const IndirectSurface&) const = default;
};

// Shared photometric raster resolve. The output and HUD remain at the requested size.
enum class TemporalScale { off, native, percent67, percent50 };
enum class TemporalHistory { automatic, output, surface };
enum class TemporalTechnique { single, stock, shared, supersampled };
// When a view settles, record which coverage observations feed the finer history.
enum class TemporalCoverage { none, estimated, samples };
// The packed key can collide. It is not a draw or triangle identifier.
enum class TemporalIdentity { none, packed };

struct TemporalState {
    TemporalScale scale = TemporalScale::off;
    unsigned width = 0, height = 0; // Actual scene viewport in pixels.
    TemporalTechnique technique = TemporalTechnique::single;
    std::uint64_t historyBytes = 0; // Extra history pair for this view, excluding the stock colour buffers.
    bool receiverHistory = false;
    TemporalCoverage coverage = TemporalCoverage::none;
    bool recovering = false; // Filling the footprint after an in-place cut.
    bool splitCoverage = false; // Output-sized thin strips use two independently covered half pixels.
    bool solidFallback = false; // Mixed or posed radial draws use the opaque camera depth test.
    bool radialCoverage = false; // Fully marked rigid rods select one foreground weight for this view.
    // Frames this view has built on since its history last started. Stays 0 when something restarts
    // it on every frame, such as light that changes without Effects::continuousLighting.
    unsigned historyFrames = 0;
    [[nodiscard]] constexpr TemporalIdentity identity() const noexcept {
        return coverage == TemporalCoverage::none ? TemporalIdentity::none : TemporalIdentity::packed;
    }
};

namespace detail {
// One uint2 per lock. When four more half4 samples fit, reserve those too.
// The limit for a binding is per buffer. The available budget covers both.
constexpr std::uint64_t temporalStorage(TemporalHistory requested, unsigned width, unsigned height,
                                        std::uint64_t bindingLimit, std::uint64_t available) {
    const auto pixels = std::uint64_t(width) * height;
    const auto limit = std::min(bindingLimit, available / 2);
    if (!pixels || pixels > limit / 8 || pixels > UINT32_MAX)
        throw std::length_error("Temporal history exceeds the view budget. Reduce output dimensions or target count");
    return pixels * (requested != TemporalHistory::output && pixels <= limit / 40 && pixels <= UINT32_MAX / 5
                         ? 40
                         : 8);
}

// Zero when not even the smaller history fits. The view then draws the stock resolve at its full size.
constexpr std::uint64_t temporalBytes(TemporalHistory requested, unsigned width, unsigned height,
                                      std::uint64_t bindingLimit, std::uint64_t available) {
    const auto pixels = std::uint64_t(width) * height;
    return pixels && pixels <= std::min(bindingLimit, available / 2) / 8 && pixels <= UINT32_MAX
               ? temporalStorage(requested, width, height, bindingLimit, available)
               : 0;
}

// Native reconstruction can widen a sharp moving reflection. Keep the
// stock resolve for plain mirrors from the first jitter sample, even when
// the moving source is briefly hidden. Glass and thin foregrounds still
// need the reconstruction path.
constexpr bool stockMirror(TemporalScale scale, unsigned samples, bool mirrors, bool lobes, bool widths) {
    return scale == TemporalScale::native && samples == 1 && mirrors && !lobes && !widths;
}

constexpr TemporalState temporalViewport(TemporalScale scale, unsigned width, unsigned height) {
    const unsigned percent = scale == TemporalScale::percent67 ? 67 : scale == TemporalScale::percent50 ? 50 : 100;
    const auto extent = [percent](unsigned n) { return unsigned((std::uint64_t(n) * percent + 99) / 100); };
    return {scale, extent(width), extent(height)};
}

// Keep the regular pan cycle for separate or solid foregrounds while
// stationary surfaces accumulate more observations. A custom period wins.
inline void cameraJitter(render::ViewInput& input, const TemporalState& scene, TemporalHistory history,
                         unsigned samples, bool solidForeground) {
    if (scene.scale == TemporalScale::off)
        return;
    if (history == TemporalHistory::surface && input.jitter && input.period == render::ViewInput{}.period) {
        const bool solids = solidForeground && samples == 1;
        if ((scene.splitCoverage || solids) && !input.sobol && !input.movingPeriod)
            input.movingPeriod = input.period;
        input.period = 256;
        input.sobol |= !solids;
    } else if (samples == 4 && !input.sobol)
        input.jitterScale *= .25f;
}

constexpr unsigned historyAge(unsigned age, TemporalTechnique technique, bool reset) {
    return reset || technique == TemporalTechnique::single ? 0u : std::min(age, UINT32_MAX - 1) + 1;
}

constexpr TemporalState targetViewport(TemporalScale scale, unsigned width, unsigned height,
                                       bool upscalePrepared, const upscaling::Choice& upscale) {
    auto expected = temporalViewport(scale, width, height);
    if (upscalePrepared && upscale.output.width == width && upscale.output.height == height) {
        expected.width = upscale.render.width;
        expected.height = upscale.render.height;
    }
    return expected;
}
} // namespace detail

// Images that every view of a Pipeline keeps between frames, chosen from what Quality prepared. The
// programs stay resident, so a selection compiles nothing. See Pipeline::selectViews.
struct ViewProfile {
    TemporalScale temporalScale = TemporalScale::off;
    TemporalHistory temporalHistory = TemporalHistory::automatic;
    bool screenReflections = false;
    bool operator==(const ViewProfile&) const = default;
};

struct Quality {
    unsigned shadowResolution = 1024;
    Tracing tracing = Tracing::raster;
    bool computeBend = false;   // Bend the Scene::deform tail in a compute pass.
    unsigned sceneSamples = 1;  // 1 or 4. Four requires the photometric resolve.
    bool photometric = false;   // Requires raysynapse_stage_photometric in addition to the stock shaders.
    bool reversedDepth = false; // Reverse the D32 scene pass only, preserving CPU view and shadow space.
    // Samples of the anisotropic filter for material textures, 1 to 16. 1 is trilinear. The device can allow fewer: read
    // TextureStats::anisotropy. See docs/meshes.md.
    unsigned anisotropy = 16;
    unsigned shadowPages = 0, pageSize = 256;            // Optional raster depth array. See setShadowPages().
    // Cache the depth of static casters separately for every shadow page, so that a moving caster redraws
    // only its own triangles. See DrawStyle::moves. Takes as much memory again as the pages, at most 64
    // MiB, and nothing without shadow pages.
    bool movingShadows = false;
    // Pool size in MiB for virtual geometry: the clusters of draws with DrawStyle::clusters. The GPU selects the detail
    // of each cluster for the camera and every shadow page, and culls occluded clusters. Zero disables it. Memory is
    // allocated as models with clusters arrive. Skinned bodies use clusters where that is usually faster than their
    // detail levels. Needs photometric raster and shadow pages. Where it cannot run, the ordinary triangles draw and
    // Pipeline::virtualGeometry() gives the reason. See docs/virtual-geometry.md.
    unsigned virtualGeometry = 256;
    // GPU occlusion culling: tests the bounds of each object against the depth of the view. Does not change
    // the image. Needs photometric raster and shadow pages. Where it cannot run, every object in view draws
    // and Pipeline::occlusionCulling() gives the reason. See docs/culling.md.
    bool occlusionCulling = true;
    const materials::Environment* environment = nullptr; // Borrowed only during construction.
    // A panorama drawn behind the scene, borrowed only during construction. Requires environment,
    // photometric raster and raysynapse_stage_sky. Lighting::clear then shows only in orthographic
    // views. Effects::environmentScale dims it together with its light. See docs/sky.md.
    const materials::SkyPicture* sky = nullptr;
    // Reserve the procedural atmospheric sky of Effects::openSky. Takes about 9 MB. Requires photometric
    // raster and raysynapse_stage_open_sky. See docs/open-sky.md.
    bool openSky = false;
    // Reserve rain, snow and wet ground for Effects::weather and Effects::groundWater. Allocates about 7 MB on first
    // use and draws nothing in dry weather. Requires photometric raster, outputPass and raysynapse_stage_weather. See
    // docs/rain-and-snow.md.
    bool weather = false;
    const render::atmosphere::Atlas* atmosphere = nullptr; // Immutable upload, also borrowed only at setup.
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    bool benchmark = false; // Opt in to per-pass timestamp queries in the test build.
#endif
    bool sampleCutouts = false; // Four explicit alpha tests per pixel in the 4x photometric scene pass.
    // Reserve the centroid-capable program at creation. setShadowPages
    // can then toggle Options::refineDirectional without rebuilding a pipeline.
    bool directionalRefinement = false;
    // Compact and hard require raysynapse_stage_page_filters and photometric raster
    // without atmosphere, cutout coverage or directional refinement.
    PageFilter pageFilter = PageFilter::soft;
    // Stage physical-joint-ps to make the alternate opaque pass available.
    bool jointFiltering = false;
    bool materialMaps = false; // Opt into render-thread overlays on photometric pipelines.
    // Stage the matched photometric vertex and pixel pair with raysynapse_stage_differential_motion.
    bool differentialMotion = false;
    // Replay the ordered transparent draws with disjoint sample masks in 4x MSAA.
    bool separateCoverage = false;
    // Opt-in GPU skinning of the whole deformation tail (see docs/skinning.md).
    // Borrowed for the pipeline lifetime; palettes are read at each draw. A setup built
    // from the scene alone may start empty and take actors with each scene edit.
    // Exclusive with computeBend. Requires raysynapse_stage_skinning.
    const render::Skinning* skinning = nullptr;
    // Create additive raster states for Finish::layers. No additional render targets.
    bool layerInspection = false;
    // Host surface shaders selected by Material::shader, in index order. Stage each name with
    // raysynapse_stage_material. Requires photometric raster. See docs/shaders.md. The name
    // terrainLayersShader selects the engine's terrain layer program (setTerrainLayers). Each shader adds
    // programs for every pass to memory, and to the download in a browser.
    std::vector<std::string> shaders{};
    // Up to two textures that the host updates with Pipeline::paint and surface shaders read as
    // hostPicture0 and hostPicture1. Initially zero. 1 or 4 bytes per texel of GPU memory, and as much
    // again in system memory on Direct3D 12. Requires shaders. See docs/painted-pictures.md.
    std::vector<HostPicture> hostPictures{};
    // No material will change its shader, blend or doubleSided, and no edit will bring a new
    // combination of them. WebGPU compiles only the camera programs the scene draws.
    // Vulkan keeps shared shader modules and creates material pipelines at
    // first use. A new combination still draws but can stall that frame. Direct3D 12
    // ignores this hint. See docs/shaders.md.
    bool fixedMaterials = false;
    // Reserve a second profile for direct photometric raster draws on the same display. With
    // screenReflections keep its sceneSamples equal to the first. The light map size may differ.
    std::optional<RasterProfile> alternateRaster{};
    // Reserve the output pass for Effects::exposure automatic and setOutput HDR. Requires
    // photometric raster and raysynapse_stage_output. See docs/exposure.md and docs/hdr-display.md.
    bool outputPass = false;
    // Draw Material::lobes (transmission, volume, sheen, specular, ior, glTF anisotropy) with
    // their own programs. Requires photometric raster and raysynapse_stage_lobes. Without it lobed
    // materials draw the stock surface. See docs/surfaces.md#glass-cloth-and-brushed-metal.
    bool lobes = false;
    // Reserve screen-space subsurface blur for surfaces with MaterialLobes::scatter, selected by
    // Effects::scatterBlur. Requires lobes and raysynapse_stage_scatter. A view that draws such a surface takes
    // 33 bytes a pixel, or 69 with four sceneSamples. Without it these surfaces draw with a softened
    // terminator. See docs/skin.md.
    bool scatterBlur = false;
    // Reserve ambient occlusion for Effects::ambientOcclusion: readable camera depth, its compute
    // programs and light points. Traced contact adds a history and scratch per view, about 9.5 bytes
    // per pixel from points or 12 after tracing at every pixel. A change to a larger scratch buffer
    // can wait for the GPU. Requires photometric raster and raysynapse_stage_ambient_occlusion.
    // See docs/ambient-occlusion.md.
    bool ambientOcclusion = false;
    // Reserve contact shadows for Effects::contactShadows: readable camera depth, two compute programs and
    // 4 bytes a pixel of the largest view, or 8 with lamps. The depth of a view then draws before its colour. Requires
    // photometric raster and raysynapse_stage_contact_shadows. See docs/contact-shadows.md.
    bool contactShadows = false;
    // Reserve ray-traced shadows for Effects::rayShadows. Adapters without ray tracing, and every browser,
    // draw the shadow maps and contact shadows instead. See docs/ray-traced-shadows.md.
    bool rayShadows = false;
    // Volumetric fog grid for Effects::fog: pixels per froxel across, zero for none, and
    // slices in depth. Requires photometric raster and raysynapse_stage_fog. See docs/fog.md.
    unsigned fogTile = 0;
    unsigned fogSlices = 64;
    // Simulated fire and smoke for Pipeline::setVolumes: the maximum number at once, 0 (none) to 16, and the
    // cells of each, 4096 to 16777216. 2^19 cells, such as 64 x 128 x 64, take 30 MB. Requires photometric
    // raster and raysynapse_stage_volumes. See docs/volumes.md.
    unsigned volumes = 0;
    unsigned volumeCells = 1u << 19;
    // VolumeTechnique::reduced takes an eighth of the cells and draws in half the pixels, also where the
    // device supports the full technique. A device without the capacity selects it automatically. See
    // Pipeline::volumeState.
    VolumeTechnique volumeTechnique = VolumeTechnique::full;
    // Reserve the bloom pyramid for Finish::bloomFilter pyramid. Requires outputPass and
    // raysynapse_stage_bloom. See docs/finish.md#bloom-pyramid.
    bool bloomPyramid = false;
    // Draw Finish::defocus in separate near and far layers after the resolve, with a larger radius and
    // preserved highlights. Requires outputPass and raysynapse_stage_focus. Without it a compact filter draws.
    // About 7 bytes a pixel of each view that blurs, allocated at its first blurred frame. See
    // docs/game-optics.md.
    bool focusBlur = false;
    // Reserve Effects::outlines, with 1 or 4 samples of the outlined shapes. Zero keeps none. Requires
    // photometric raster and raysynapse_stage_outlines. See docs/outlines.md.
    unsigned outlineSamples = 0;
    // Reserve Effects::debugDraw. Requires photometric raster and raysynapse_stage_debug_draw. Costs nothing in a
    // frame without shapes. See docs/debug-draw.md.
    bool debugDraw = false;
    // Reserve screen-space reflections of the previous frame for Effects::screenReflections.
    // Requires photometric raster and raysynapse_stage_reflections. See docs/reflections.md.
    bool screenReflections = false;
    // Replace the sun gather with setIndirectSurfaces. See raysynapse_stage_indirect_light.
    bool indirectSurfaces = false;
    // Fitted cascades at construction. Zero for both leaves page selection to the caller.
    unsigned sunCascades = 0;
    float sunDistance = 0; // Metres. A zero shadowPages count reserves one page per cascade.
    // Radius in metres around the camera of sun shadows beyond the cascades, from two coarser maps of
    // static casters. They take two more pages. Zero ends the shadows at sunDistance. See
    // docs/sun-shadows.md.
    float sunReach = 0;
    // Cache fitted sun shadows on a fixed grid when the reserved pages suffice.
    // False keeps fitted cascades. See shadowStats() for the choice this frame.
    bool sunCache = true;
    // Optional depth budget for fitted sun tiles, in MiB. High uses render::shadows::SUN_POOL_MIB
    // (double with movingShadows). Zero keeps the caller's pool. See shadowStats() for refusal.
    unsigned sunPoolMiB = 0;
    // Stage raysynapse_stage_diffuse_grid after camera and material programs.
    bool diffuseGrid = false;
    // Maximum number of draws that Effects::diffuseLight traces at once, 1 to 2048. Large draws near the
    // camera take priority, as do the surfaces around a lamp. Mesh storage grows as needed up to 12 MiB per
    // group of 512 draws. A browser whose buffers are too small for the full tier stays at 128.
    unsigned diffuseDraws = 128;
    // Draw Scene::baked, DrawStyle::baked and lights::Light::bakedLamp: bounced light, sky
    // visibility and the shadows of up to four overlapping lamps, precomputed by the caller. 12
    // bytes a vertex. Stage raysynapse_stage_baked_light last. See docs/baked-light.md.
    bool bakedLight = false;
    // Opt in once at creation. A single-sampled view still uses the stock full-size resolve.
    TemporalScale temporalScale = TemporalScale::off;
    // Optional temporal upscaling. Absence preserves the existing path and prepares no
    // upscaler programs or resources. A present off value prepares later setUpscale edits.
    // Stage raysynapse_stage_upscaling in addition to the selected pipeline shader groups.
    // ViewInput dimensions remain output pixels. Native is full-size temporal AA.
    // Hardware/program/memory refusals use existing reconstruction or spatial enlargement;
    // upscaleState names the reason. WebGPU supports opaque/cutout, skin, morph and sky.
    // Blending, thin foreground, prepared reflection/scene-colour readers and post effects
    // use existing reconstruction. Windows reports FSR notPrepared and uses reconstruction;
    // its history-free fallback currently requires output size or holds a completed image.
    // Four requested samples add a one-sample alternate when legal; a caller's alternate is
    // preserved. When all views are off, the saved samples return. Only the active profile keeps images, and programs
    // compile on first use; a pending switch holds the last picture. Without a legal pair,
    // construction uses one sample even off and state reports the unsupported combination.
    // WebGPU targets keep this pair; camera and attachments change together before a batch.
    std::optional<Upscale> upscale{};
    // output limits storage, surface also integrates coverage on stationary views.
    TemporalHistory temporalHistory = TemporalHistory::automatic;
    const ResolveProgram* resolve = nullptr; // Stage with raysynapse_stage_resolve.
    FieldProgram field{};
    ReflectionTechnique reflectionTechnique = ReflectionTechnique::automatic; // screen forces the shared path.
    // Optional local specular bake for Effects::probes. Borrowed during construction.
    // Supply the same dimensions as environment, which remains the distant sky.
    const materials::Environment* probeEnvironment = nullptr;
    // Copied at construction. Automatic uses one visible rectangle per view when it fits.
    std::span<const ReflectionPlane> reflectionPlanes{};
    // Experimental. For indirect hits on stock materials use the 1x1 albedo and metallic mips
    // of complete uncompressed maps. Missing data, custom shaders and materialMaps use factors.
    bool diffuseTextureMips = false;
};

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
struct BenchmarkSample {
    double lightMs, sceneMs, resolveMs, gpuMs;
    uint64_t videoBytes;
    double shadeMs = 0; // Part of sceneMs for contact or ray-traced shadows, including acceleration structure builds.
};
#endif

// Diagnostic readouts bypass display encoding. The selected linear channel is
// the upper three bytes of its IEEE-754 value, most significant byte in red.
enum class Measurement { none, illuminance, exposed };

// How Finish::bloom spreads light. local: a compact 5x5 filter above a soft knee. pyramid: a
// linear, energy-conserving pyramid in the output pass that keeps the halo of a small moving source
// steady. See docs/finish.md#bloom-pyramid.
enum class BloomFilter { local, pyramid };

// Optional display-stage finishing. Defaults preserve the stock Reinhard sRGB output.
struct Finish {
    static constexpr int shadedNormals = 6; // Inspect the mapped world normal in raster mode.
    static constexpr int albedoMip = 7;     // Estimated base-colour footprint, single-frame raster.
    static constexpr int layers = 8; // Rasterized coverage after material discard, before depth.
    bool filmic = false;
    float temperature = 0; // Normalized warm/cool white balance in [-1, 1].
    float contrast = 1;    // Display-linear contrast about 0.18 in [0.5, 2].
    float saturation = 1;  // Display-linear chroma scale in [0, 2].
    float bloom = 0;       // Local HDR bloom in [0, 1].
    // Show one layer of the image. Effects that would alter it, such as fog and blur, are turned off.
    PictureLayer layer = PictureLayer::finished;
    int debug = 0;         // Number of a PictureLayer, kept for compatibility. `layer` takes precedence.
    float focusDistance = 1;  // Depth in metres that stays sharp. See docs/game-optics.md.
    float defocus = 0;        // Focus blur: radius in pixels at infinite distance. Not negative. maxBlurPixels limits the drawn radius.
    float shutter = 0;        // Motion blur: streak length in frames of motion. Not negative.
    // Limit in pixels of the focus radius and of half a streak, in [1, 128]. Streaks, and the radius without
    // Quality::focusBlur, are limited to 32, because they have 16 samples.
    float maxBlurPixels = 12;
    // Extract bloom before averaging raster samples. For transparency over clear,
    // undo the accumulated coverage before the knee. Dormant when bloom is zero.
    bool coverageBloom = false;
    // Use the luminance-based filmic curve even if filmic is false. Keeps the same neutral scale.
    bool luminanceShoulder = false;
    // pyramid mixes 0.25 * bloom of a wide blur into the scene: lerp(scene, blur, 0.25 * bloom).
    // Requires Quality::bloomPyramid. local uses the compact filter.
    BloomFilter bloomFilter = BloomFilter::local;
    // Contrast-adaptive sharpening of the finished scene in [0, 1], before bloom and the HUD.
    // Zero turns it off. Requires Quality::outputPass.
    float sharpen = 0;
    // Copies the focus and motion blur of a lens, such as the result of camera::Director::frame.
    void blur(const render::LensBlur& lens) {
        focusDistance = lens.focusDistance, defocus = lens.defocus, shutter = lens.shutter, maxBlurPixels = lens.maxBlurPixels;
    }
    // Whether the selected layer is an unlit surface property.
    [[nodiscard]] bool inspectsSurface() const { return debug >= shadedNormals && debug < int(PictureLayer::light); }
    bool operator==(const Finish&) const = default;
};

// A setting that the engine derives unless the caller supplies a value. Reads as a bool.
struct InferredFlag {
    bool enabled = false, supplied = false;
    constexpr InferredFlag() = default;
    constexpr InferredFlag(bool value) : enabled(value), supplied(true) {}
    constexpr operator bool() const { return enabled; }
    constexpr void infer(bool value) {
        if (!supplied)
            enabled = value;
    }
};

struct Effects {
    glm::vec3 center{0};       // World-space focus point (metres) for the non-cascaded sun shadow map.
    float extent = 6;          // Half-width of the non-cascaded sun map in metres. One texel spans 2*extent/resolution metres.
    float bias = .002f;        // Receiver depth bias in metres for directional shadows.
    float penumbra = 1.5f;     // Shadow filter penumbra scale.
    float indirect = 1;        // Indirect diffuse light weight (0 disables).
    float bounceRadius = 1.5f; // World-space radius in metres for indirect bounce gathering.
    float feedback = .9f;      // Temporal accumulation weight in [0, 1).
    // Dynamic reflection strength (0 disables): DXR reflections when tracing, screen-space
    // reflections, 0 to 1, with Quality::screenReflections.
    float reflections = 1;
    bool shadows = true;       // Enable sun shadow casting.
    unsigned samples = 16;     // Sampling count for indirect/shadow integration.
    InferredFlag packedMotion{}; // Decode previous position and RGB8 in a suffix of the dynamic draws.
    // Multiplier for Quality::environment sky/IBL radiance. Set continuousLighting while it changes.
    float environmentScale = 1;
    Measurement measurement = Measurement::none;
    unsigned channel = 0;
    bool traceLocalShadows = false; // Automatic tracing uses shadow pages when queries are unavailable.
    InferredFlag filterNormals{};
    // Declares that lighting changes continuously, which keeps colour history. Explicit cuts and
    // exposure changes still reset the pre-exposed history.
    bool continuousLighting = false;
    float seaLevel = 0; // World-space Y in metres, relative to the current origin.
    unsigned atmosphereSteps = 24;
    // Photometric raster only. Split orthographic depth across two exact half channels. Always on
    // for a scene with MaterialLobes::hair, whose transmission reads this depth.
    bool preciseShadowDepth = false;
    // Keep shadowing receivers downstream of the map. The host must bound all relevant
    // casters. Does not extend the footprint or affect directional shadow pages.
    bool extendSunReceivers = false;
    // Experimental. Integrate opaque textures, key and environment together.
    // Requires Quality::jointFiltering and filterNormals.
    bool jointFiltering = false;
    // Positive values guarantee an upper bound on every exposed fragment RGB
    // component before blending. Zero keeps the full normal HDR storage range.
    float exposedPeak = 0;
    Finish finish{};
    // Reconstruct jittered current colour at fixed display centres before
    // temporal blending. Opt-in for photometric raster without atmosphere.
    bool recenter = false;
    // Keep earlier dynamic RGBA geometry in the same upload/refit tail. The default
    // preserves whole-tail packing for clients with only a skinned mesh.
    unsigned firstPackedDraw = UINT32_MAX;
    materials::Probes probes{};
    // Photometric raster only. Fade borderline reprojections before rejecting them.
    bool guardHistory = false;
    // Manual by default. Automatic needs Quality::outputPass. See docs/exposure.md.
    Exposure exposure{};
    // Off by default. Needs Quality::ambientOcclusion. See docs/ambient-occlusion.md.
    AmbientOcclusion ambientOcclusion{};
    // Short-range screen-space shadows of the sun and of lamps. Off by default. Needs Quality::contactShadows.
    // See docs/contact-shadows.md.
    ContactShadows contactShadows{};
    // Ray-traced shadows on adapters that support them. Off by default. Needs Quality::rayShadows. See
    // docs/ray-traced-shadows.md.
    RayShadows rayShadows{};
    // Volumetric fog. Empty by default. Needs Quality::fogTile. See docs/fog.md.
    Fog fog{};
    // Procedural sky with sun, moon and aerial perspective. Off by default. While enabled it replaces
    // Lighting::direction and radiance, and Quality::environment. Needs Quality::openSky. See docs/open-sky.md.
    render::OpenSky openSky{};
    // Precipitation, dust, fog and wind around the camera, and the resulting water and snow on the ground. Clear and
    // dry by default. Set both directly or from a render::weather::Schedule. Both need Quality::weather. See
    // docs/rain-and-snow.md.
    render::Weather weather{};
    render::GroundWater groundWater{};
    WeatherLook weatherLook{};
    // Shape of the screen-space reflections. Needs Quality::screenReflections to change from the
    // defaults. See docs/reflections.md.
    ScreenReflections screenReflections{};
    // Outlines around selected draws, optionally visible through occluders. DrawStyle::outline n uses
    // entry n - 1. Needs Quality::outlineSamples. See docs/outlines.md.
    std::array<Outline, maxOutlines> outlines{};
    float outlineMargin = .05f; // Distance in metres in front of a draw beyond which geometry occludes its outline.
    // Debug shapes and text drawn over this view. Borrowed until the draw call returns. Null draws none.
    // Needs Quality::debugDraw. See docs/debug-draw.md.
    const render::DebugDraw* debugDraw = nullptr;
    // Host callback that draws last in the window, such as a Dear ImGui panel. Borrowed until the draw call
    // returns. Not called for views into a render target. See docs/own-panels.md.
    LastPass* lastPass = nullptr;
    // Soft-edged openings in draws with DrawStyle::cutaway that stand between the camera and a target
    // point. Shadows are unaffected. See docs/cutaways.md.
    std::array<Cutaway, maxCutaways> cutaways{};
    // 1..8 cells per axis. Active draws require grid² × reflecting or emitting
    // rectangles × all rectangles <= 256, including blockers in the last count.
    unsigned indirectGrid = 4;
    // Draw stock materials without their extra lobes on this view. Keeps the prepared programs
    // and copy allocation. Requires Quality::lobes. Reset view history when switching looks.
    bool disableLobes = false;
    // Blur the light under scattering surfaces where Quality::scatterBlur reserved it. False draws the
    // softer shadow edge instead, which costs no pass. See Pipeline::scatterMode.
    bool scatterBlur = true;
    DiffuseLight diffuseLight = DiffuseLight::off;
    // Where the view evaluates probe light and ambient occlusion. See Pipeline::lightPoints.
    LightPoints lightPoints = LightPoints::automatic;
    unsigned diffuseSamples = 8; // 4, 8 or 16 area samples and four times as many visibility rays.
    ResolveFrame resolve{};
    // Experimental DXR 1.1 acceleration for DiffuseLight::probes. Other modes ignore this preference.
    // Unsupported devices and geometry keep software probes. Check Pipeline::diffuseLight after drawing.
    ProbeTracing probeTracing = ProbeTracing::software;
    // Experimental. At 67% with output-size history, take two native samples after a cut and trust
    // stable opaque steps between depths. Check temporalState() for the actual scene dimensions.
    bool recoverEdges = false;
    bool operator==(const Effects&) const = default;

    [[nodiscard]] float motionStart(unsigned firstDynamic, std::size_t drawCount) const {
        if (firstPackedDraw == UINT32_MAX)
            return packedMotion && firstDynamic != UINT32_MAX ? float(firstDynamic) : -1.f;
        if (!packedMotion || firstPackedDraw < firstDynamic || firstPackedDraw >= drawCount ||
            firstPackedDraw > (1u << 24))
            throw std::invalid_argument("Packed motion must begin at an existing dynamic draw");
        return float(firstPackedDraw);
    }

    // Surface inspection replaces scene colour before the history write.
    // reflectionsReserved: Quality::screenReflections is on, so a change of reflections (the
    // strength) changes the scene colour smoothly and keeps history, like fog.
    [[nodiscard]] bool sharesHistory(Effects previous, bool reflectionsReserved = false) const {
        if (finish.debug != previous.finish.debug &&
            (finish.debug >= Finish::shadedNormals || previous.finish.debug >= Finish::shadedNormals))
            return false;
        previous.finish = finish;
        previous.exposure = exposure; // The output pass rescales history as exposure adapts.
        // The sun map's footprint follows the player or the camera every frame. Moving it
        // shifts shadow texels, which the resolve's neighbourhood clamp absorbs like any
        // shading change. It is not a lighting change and keeps colour history.
        previous.center = center;
        previous.extent = extent;
        previous.fog = fog;           // Fog keeps its own history and changes the scene colour smoothly.
        if (openSky.enabled() && previous.openSky.enabled())
            previous.openSky = openSky; // Changes smoothly. detail::skyJumps finds discontinuities.
        previous.weather = weather; // Precipitation draws after the resolve, and surface wetness changes slowly.
        previous.groundWater = groundWater;
        previous.weatherLook = weatherLook;
        previous.screenReflections = screenReflections; // Reflections read history, they keep none.
        previous.outlines = outlines; // Drawn over the finished picture.
        previous.outlineMargin = outlineMargin;
        previous.debugDraw = debugDraw;
        previous.lastPass = lastPass;
        previous.cutaways = cutaways; // Cutaways move continuously. The resolve converges per pixel.
        if (continuousLighting && previous.continuousLighting)
            previous.environmentScale = environmentScale; // Changes smoothly, like the other lights.
        if (reflectionsReserved)
            previous.reflections = reflections;
        return *this == previous;
    }
};
namespace detail {
// Sun pages cover both surfaces and fog. A positive gather radius alone does not mean
// the camera reads a reflective map. Check what prepareDiffuse actually supplied.
inline bool needsSunMap(std::span<const uint32_t> pages, const Effects& effects, unsigned diffuseOffset) {
    return pages.size() <= 4 || pages[4] == 0 ||
           (!diffuseOffset && effects.indirect > 0 && effects.bounceRadius > 0);
}
// Whether two static views give the same image. Without clouds the time of an open sky has no effect.
inline bool sameStill(const Effects& was, Effects now, bool cloudy) {
    if (!now.groundWater.any()) // Precipitation is composited later. Only surface water depends on the time.
        now.weather.seconds = was.weather.seconds, now.weather.drift = was.weather.drift, now.weather.driftAloft = was.weather.driftAloft;
    if (!now.openSky.enabled())
        return was == now;
    if (!cloudy && !now.openSky.clouds.any() && !now.openSky.highClouds.any())
        now.openSky.time = was.openSky.time;
    return was == now;
}
// Whether the light of an open sky changed discontinuously since the last frame: a turn of more than 2.5 degrees, or a
// change of luminance by more than a factor of 2. The exchange of sun and moon, which differ by at least a factor of 100,
// does not count.
inline bool skyJumps(const Lighting& now, const Lighting& was) {
    const glm::vec3 weight(.2126f, .7152f, .0722f);
    const float a = glm::dot(now.radiance, weight), b = glm::dot(was.radiance, weight);
    if (std::max(a, b) <= 0)
        return false;
    const bool turned = glm::dot(glm::normalize(now.direction), glm::normalize(was.direction)) < .99905f;
    return turned ? std::min(a, b) > .01f * std::max(a, b) : a > 2 * b + 1e-4f || b > 2 * a + 1e-4f;
}
// Copies the continuous change of an open sky and its weather into `compared`, the light of the last frame. Any other
// difference still counts as a change. `sameAmbient`: the host's own ambient light is that of the last frame, so a
// difference comes from the weather.
inline void followSky(Lighting& compared, const Lighting& now, bool sameAmbient) {
    if (skyJumps(now, compared))
        return;
    compared.direction = now.direction;
    compared.radiance = now.radiance;
    if (sameAmbient)
        compared.ambient = now.ambient;
}
// Prepares a view for Finish::layer: resolves its number and turns off the effects that would alter
// the layer.
void revealLayer(render::ViewInput& input, Effects& effects);
// Whether a view with these effects blurs what lies out of focus. Inspection and measurements stay sharp.
inline bool defocuses(const Effects& effects) noexcept {
    return effects.finish.defocus > 0 && effects.finish.debug == 0 && effects.measurement == Measurement::none;
}
} // namespace detail

render::ShadowView lightView(const Lighting& light, const Effects& effects);

namespace detail {
// Packet::hostCut: the signals that start a view again whatever its settings. ViewInput::cut (a
// camera jump, or a bend incompatible with the last one), the view's first frame or the frame
// after Pipeline::reset (fresh), a new size, and a change of exposure mode. A changed setting
// that makes Effects::sharesHistory fail cuts colour history but keeps exposure. The shared
// resolve propagates that stronger reset to screen-space effects through Packet::effectCut.
[[nodiscard]] inline bool hostCut(bool viewCut, bool fresh, glm::uvec2 stored, glm::uvec2 size, ExposureMode was,
                                  ExposureMode now) {
    return viewCut || fresh || stored != size || was != now;
}
// Upper bound of the history weight while the sun turns. Accumulated colour lags by turn * weight / (1 -
// weight) on average. The bound keeps this lag below 0.2 radians, about 11 degrees. At 60 frames a
// second a sun slower than 75 degrees a second keeps the whole default weight.
[[nodiscard]] inline float turningMemory(glm::vec3 was, glm::vec3 now) {
    constexpr float behind = .2f;
    return behind / (behind + std::atan2(glm::length(glm::cross(was, now)), glm::dot(was, now)));
}
// Upper bound of the history weight during a lightning flash: the fraction of the current light that the last frame
// already had. Limits ghosting in reflections on wet ground. Close to 1 in daylight and for distant flashes.
[[nodiscard]] inline float flashMemory(const render::OpenSky& was, const render::OpenSky& now, glm::vec3 eye) {
    const double before = render::detail::flashLux(was, eye), here = render::detail::flashLux(now, eye);
    if (here <= before)
        return 1; // The flash decays more slowly than history.
    const double up = now.sun.y, other = .5 + 400 * std::exp(46 * std::min(0., up)) + 1e5 * std::max(0., up); // Approximate lux at night, twilight and day.
    return float((other + before) / (other + here));
}
} // namespace detail

// What one scene edit cost on the GPU.
struct SceneStorage {
    std::uint64_t uploaded = 0; // Bytes staged by this edit.
    std::uint64_t reserved = 0; // Vertex and index bytes now allocated, spare room included.
    std::uint64_t retiring = 0; // Replaced storage still held for frames in flight.
    std::uint64_t skinning = 0; // Rest, influences and any separate result. A direct result counts in reserved.
    bool grew = false;          // A buffer or table was replaced by a larger one.
};

// Opaque, non-owning identity. Copies cannot keep device storage alive.
class MaterialMapVersion {
    friend class Pipeline;
    std::weak_ptr<const std::vector<unsigned>> generation;
};

// Logical image payload for photometric raster, including idle prepared profiles.
// Window and target images include reflection reservations. Targets also include temporal
// histories. Excludes padding, output surface, temporary scratch, geometry and uploads.
struct RasterStorage {
    std::uint64_t window = 0, histories = 0, sun = 0, pages = 0, targets = 0;
    [[nodiscard]] std::uint64_t total() const noexcept { return window + histories + sun + pages + targets; }
};

// Largest buffers, in bytes, and images that a device supports. See Pipeline::limits.
struct DeviceLimits {
    std::uint64_t buffer = 0;  // Any one buffer. All vertices of a scene share one, at 64 bytes each.
    std::uint64_t storage = 0; // A storage binding: the instances of a scene, or the pose of GPU skinning.
    std::uint32_t texture = 0; // Texels along a side of an image.
    bool operator==(const DeviceLimits&) const = default;
};

// How models with clusters draw.
enum class GeometryTechnique {
    off,     // Quality::virtualGeometry is 0.
    levels,  // The ordinary triangles of each draw. GeometryState::reason has the reason.
    clusters // Clusters selected on the GPU.
};
// State of Quality::virtualGeometry for one view.
struct GeometryState {
    GeometryTechnique technique = GeometryTechnique::off;
    // The setting or limit that prevents clusters. While clusters draw: how many draws and how many shadows of animated
    // draws use triangles, with the reason for the first of each. Empty otherwise.
    std::string reason;
    std::uint64_t capacity = 0, used = 0; // Bytes of the cluster pool.
    std::uint64_t working = 0;      // Bytes of the working buffers.
    unsigned missing = 0;           // Meshes that did not fit in the pool. Their draws use the ordinary triangles.
    unsigned waiting = 0;           // Cluster pages requested but not resident yet, and models whose memory a browser has not granted yet. Coarser clusters draw.
    unsigned failed = 0;            // Of those, pages that a .pages file failed to deliver. They are retried.
    std::string error;              // Why the last one failed, or empty.
    unsigned draws = 0;             // Draws of the last view that used clusters, in the camera pass alone.
    // Totals of the camera and the shadow pages, from a completed frame a few frames back.
    unsigned clusters = 0, triangles = 0;
    // Factor by which the error target of the view and of its shadows was raised to fit the buffers. 1
    // when it was not.
    float coarser = 1, coarserShadows = 1;
    bool full = false; // Some clusters were dropped even so. Reduce the detail.
};

// How objects are culled for the camera.
enum class CullingTechnique {
    view,     // Against the view frustum.
    occlusion // Against the view frustum and occluders.
};
// State of Quality::occlusionCulling for one view.
struct CullingState {
    CullingTechnique technique = CullingTechnique::view;
    std::string reason;      // Why `technique` is not occlusion, or empty.
    // Counts of the last completed test of the view. A view without benefit is tested only in every eighth frame.
    unsigned tested = 0;     // Objects tested. Small ones draw without a test.
    unsigned hidden = 0;     // Tested objects that were culled.
    unsigned triangles = 0;  // Triangles of the culled objects.
    std::uint64_t bytes = 0; // All buffers of the test, including the upload and readback buffers of each frame in flight.
};

namespace detail {
// Inputs of one view. The pipeline fills it, and each backend reads it while it records the view.
struct ViewPacket : render::FramePacket<1> {
    // The local light list and D3D12 page table keep their existing addresses.
    // Extra storage is reserved only on a camera with diffuseGrid.
    static constexpr unsigned fieldBegin = render::lights::MAX_BYTES + render::shadows::MAX_BYTES;
    static constexpr unsigned fieldCount = 2048, fieldLevels = 4;
    static constexpr unsigned triangleBegin = fieldBegin + fieldCount * fieldLevels * 527 * 4;
    FieldFrame field{};
    detail::Mirror mirror;
    std::vector<unsigned> mirrorDraws;
    std::vector<render::Bounds> mirrorBounds;
    bool collectMirror = false;
    // Visible draws that can receive reflections, in the order of opaque and transparent. The other
    // draws only occlude them.
    std::vector<unsigned> receivers, panes;
    bool captureFront() const { return !receivers.empty() || !panes.empty(); }
    void collectReceivers(const render::Scene& scene, float limit, bool liveMaps, bool wet) {
        const auto collect = [&](std::vector<unsigned>& out, std::span<const unsigned> ids) {
            for (const auto id : ids)
                if (detail::canReflect(scene, instances[id], id, limit, liveMaps, wet))
                    out.push_back(id);
        };
        collect(receivers, opaque);
        collect(panes, transparent);
    }
    // The host shaders whose surfaces keep their lobes in this view, by Quality::shaders index. See detail::lobedShaders.
    std::span<const uint8_t> lobedHosts;
    [[nodiscard]] bool keepsLobes(const render::Material& m) const {
        return m.shader >= 0 && size_t(m.shader) < lobedHosts.size() && lobedHosts[size_t(m.shader)] && m.lobes.active();
    }
    void retainBounds(render::DrawQueue& queue, bool ordered) {
        if (collectMirror)
            queue.retain(mirrorBounds, mirrorDraws, ordered);
        if (!viewBounds.empty())
            queue.keep(viewBounds);
    }
    TemporalState temporal{};
    bool recoverEdges = false;
    glm::uvec2 resumeOutput{};
    upscaling::Choice upscale{};
    bool upscalePrepared = false;
    unsigned upscalePhaseCount = 0;
    float upscaleDetailBias = 0;
    bool unchangedSurfaces = false;
    bool accumulate = false;
    bool resetDetail = false;
    float memory = 1; // Upper bound of the history weight. See detail::turningMemory.
    unsigned target = UINT32_MAX;
    uint64_t windowFrame = 0; // Views of one window frame share a skinned pose.
    glm::vec2 clipPlanes{};
    bool hostCut = false;   // Automatic exposure. See detail::hostCut.
    bool effectCut = false; // AO, fog and reflections also restart with shared colour history.
    std::span<const uint32_t> lightWords;
    bool generalLamps = true; // See render::lights::detail::general. True is the conservative value.
    // Whether any surface has used a clear coat or anisotropy. Never cleared, so that the camera
    // program does not change each time such a surface enters or leaves the view.
    bool coated = false;
    unsigned shadeOffset = 0; // First word of the body shade behind the lights, 0 for none.
    unsigned lobeOffset = 0;  // First word of the lobes of such surfaces behind both, 0 for none.
    unsigned patchOffset = 0;
    unsigned diffuseOffset = 0, diffuseCells = 0;
    detail::DiffuseReservation reservation;
    [[nodiscard]] unsigned diffuseBegin() const { return triangleBegin + reservation.trees; }
    [[nodiscard]] unsigned pointsBegin() const { return triangleBegin + reservation.bytes(); }
    std::span<const uint32_t> diffuseUpload;
    unsigned diffuseDestination = triangleBegin;
    std::vector<detail::DiffuseCandidate> nearby;
    detail::DiffuseSet diffuseSet;
    bool diffuseProbes = false;
    // Only selected, matching blockers can be visible in the probe TLAS. Empty selects software.
    std::vector<std::uint8_t> probeMasks;
    std::vector<detail::ProbeRange> probeRanges;
    std::span<const render::Draw> diffuseDraws;
    void considerDiffuse(unsigned id, const render::DrawStyle& style, const render::Material& material);
    unsigned diffusePass = 0;
    bool diffuseLimited = false, diffuseReuse = false, diffuseWide = false;
    bool diffuseLeads = false; // This view decides what the shared store of bounce light holds.
    unsigned diffuseField = 0; // Passes over the probe field, 0 for the surface grid.
    unsigned nextFieldEpoch = 0; // Commit a replacement only after submitting its writes.
    detail::ProbeView nextProbeView;
    bool missedProbeStart() const {
        // A missed refill can retry its turn. A missed settle needs a fresh start.
        return nextFieldEpoch || (diffuseField > 1 && !nextProbeView.refill);
    }
    // First of 16 words in lightWords for the light of an open sky, written by the GPU. 0 for none.
    unsigned distantWord = 0;
    static constexpr unsigned distantScale = 21; // Words from there to the scale of that light.
    // Word of the flags in the header of bounce light, and the flag for a cloud shadow map, which the transport
    // sets once it has that map. See shaders/cloud-shade.slang.
    static constexpr unsigned bounceFlags = 10, bounceClouds = 16, bouncePanel = 32, bounceHits = 64;
    bool lampMoved = false;    // A mesh light moved in the last frames. Traced occlusion then shortens its history.
    bool diffuseMasks = false;
    bool hasLocalLights() const { return (shadeOffset ? shadeOffset : lobeOffset ? lobeOffset : diffuseOffset ? diffuseOffset : patchOffset ? patchOffset : lightWords.size()) > 4; }
    bool reconstructSpots = false;
    bool plainSpots = false;
    detail::VolumePlan* volumes = nullptr; // Null without Quality::volumes.
    detail::DistantLight distant;          // Of Quality::environment.
    std::span<const render::lights::Light> lamps;
    bool layeredLamps = false; // A lamp excludes a light layer.
    std::vector<uint8_t> masks;
    std::vector<render::shadows::State> casters;
    // Quality::virtualGeometry: the request of each draw, and the lists of this frame.
    std::vector<clusters::Choice> choices;
    detail::BakedDraws* baked = nullptr; // Quality::bakedLight: which draws have values that clusters cannot show.
    clusters::Lists picked;
    clusters::Store* store = nullptr; // Null when this frame draws detail levels only.
    clusters::Store* feed = nullptr;  // Receives pages for upload, whether or not this frame draws clusters.
    render::SkinNeed pose; // Quality::skinning: the vertices that this frame reads.
    // Quality::rayShadows: animated draws in the ray tracing scene, and the version of each. See
    // detail::rayDraw.
    std::vector<unsigned> rayBodies;
    std::vector<std::uint8_t> rayLevels;
    struct Body { // A draw with DrawStyle::joints.
        unsigned draw;
        std::span<const glm::mat4> joints;
        bool fresh; // It has no earlier pose.
    };
    std::vector<Body> bodies; // In the order of the draws.
    [[nodiscard]] Body* body(unsigned id) {
        const auto found = std::ranges::lower_bound(bodies, id, {}, &Body::draw);
        return found != bodies.end() && found->draw == id ? &*found : nullptr;
    }
    // Quality::occlusionCulling: bounds of the objects in view, and what this frame tests.
    std::vector<render::Bounds> viewBounds;
    mutable hidden::Plan hidden; // Mutable because it counts its draws while a backend records them.
    std::span<const uint32_t> shadowWords;
    std::span<const render::shadows::Update> changes;
    detail::WeatherWork weather;
    unsigned firstDynamic = UINT32_MAX;
    render::BendProfile bend{};
    render::Perspective camera{}; // The view's camera, for passes that rebuild its rays.
    detail::VertexMotion motion;
    std::vector<detail::Outlined> outlined; // Every visible draw with an outline, in scene order.
    detail::OutlineWork outline;
    detail::DebugWork debug;
    // A changed generation has no correspondence, even when it replaces
    // a surface at the same depth. A whole-view cut already rejects history.
    void invalidateMotion(unsigned id) {
        if (auto* const restarted = body(id))
            restarted->fresh = true;
        if (temporal.scale != TemporalScale::off && !view.reset)
            instances[id].previous = glm::mat4(0);
    }
    void exclude(unsigned id) {
        unchangedSurfaces = false;
        if (motion.moved(id)) {
            const render::Material plain{};
            const render::DrawStyle empty{};
            (void)motion.update(id, plain, empty, true, instances[id]);
        }
        if (id < casters.size())
            casters[id] = {};
        if (id < choices.size())
            choices[id] = {};
        if (id < masks.size())
            masks[id] = 0;
    }
    void classify(unsigned id, bool visible, const render::Material& material, const render::DrawStyle& style,
                  bool restart) {
        // A moving surface stays bounded by its padding. prepareShadows stamps it with the time.
        const bool switched = temporal.scale != TemporalScale::off && motion.switched(id, material.shader);
        (void)motion.update(id, material, style, restart, instances[id]);
        // Emitters store other values in these fields and never use the reduced program.
        coated = coated || (style.detail.w != 2 && glm::vec3(style.detail) != glm::vec3(0));
        // Validate every draw, including off-screen casters. A changing
        // pose, replacement, blend or custom displacement precludes a hold.
        if (unchangedSurfaces && ((restart && !view.reset) || style.blend || material.shader >= 0 ||
                                  id >= firstDynamic || material.lobes.active()))
            unchangedSurfaces = false;
        if (restart || switched)
            invalidateMotion(id);
        if (visible && style.outline)
            outlined.push_back({id, style.outline, style.padding});
        if (!casters.empty())
            casters[id] = {visible, style.castsShadow, style.padding, id >= firstDynamic, 0, style.firstIndex, style.indexCount, style.moves,
                           style.levels, style.levelShift, style.levelError, style.clusters != render::clusters::NONE};
        if (!choices.empty()) {
            // A shader may displace clusters only when its material bounds the displacement.
            const bool moves = motion.moves(material.shader), told = !moves || (motion.movesClusters(material.shader) && material.displacement > 0);
            const bool dynamic = id >= firstDynamic, joints = !style.joints.empty();
            const char* const refused = style.clusters == clusters::NONE ? style.unclustered
                                        : style.outline                  ? "DrawStyle::outline"
                                        : style.blend                    ? "DrawStyle::blend"
                                        : material.wireframe             ? "Material::wireframe"
                                        : !told                          ? "Its shader moves it by an unknown distance"
                                        : dynamic && moves               ? "Its shader moves a body that follows joints"
                                        : dynamic && !joints             ? "DrawStyle::joints is empty"
                                        : joints && !dynamic             ? "It has DrawStyle::joints and is not in Scene::deform"
                                        : baked && (*baked)(id)          ? "Scene::baked has values for its vertices"
                                                                         : nullptr;
            const clusters::Choice next{refused ? clusters::NONE : style.clusters, (std::max)(style.clusterError, 1e-3f),
                                        (joints ? clusters::BODY_SHADOW : clusters::SHADOW) * (style.levelError > 0 ? style.levelError : 1.f), moves ? material.displacement : 0.f,
                                        joints, refused};
            if (visible && next.mesh != clusters::NONE && joints)
                bodies.push_back({id, style.joints, restart || switched});
            if (next != choices[id])
                unchangedSurfaces = false;
            choices[id] = next;
        }
        if (masks.empty())
            return;
        // Keep occlusion and shading independent, even outside both view frusta.
        if (diffuseMasks) {
            if (visible)
                considerDiffuse(id, style, material);
            masks[id] = visible ? ((style.castsShadow && !style.blend && style.bounces) ? 3 : 4) : 0;
            return;
        }
        masks[id] = visible ? (style.castsShadow ? 1 : 0) | (style.blend ? 0 : 2) : 0;
    }
};
} // namespace detail

class Pipeline final {
  public:
    Pipeline(render::Scene& scene, const Config& config, Quality quality = {});
    ~Pipeline();
    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;

    // Active GPU adapter description string.
    [[nodiscard]] std::string adapter() const;
    // Report of a lost graphics device, empty while it works. After a loss every frame throws DeviceLost with
    // the same report. Create a new Pipeline to continue, in a browser with a new GPUDevice from the page.
    [[nodiscard]] std::optional<LostDevice> lost() const;
    // Current memory use, by name with Config::trackMemory. Sorts a list, so avoid calling it in every frame.
    [[nodiscard]] render::MemoryReport memory() const;
    // Simulates the loss of the graphics device, to test how the host recovers.
    void loseDevice();
    // Uploaded texture counts, memory bytes and selected compression formats.
    [[nodiscard]] TextureStats textureStats() const;
    // Hardware block-compression support detected on this adapter.
    [[nodiscard]] render::CompressionSupport compressionSupport() const { return textureStats().support; }
    // Converts an image to a format that this device supports. Stage uses it for the levels of streamed
    // images.
    [[nodiscard]] render::Texture prepareTexture(const render::Texture& image) const {
        return gpu::prepareTexture(image, compressionSupport(), "Pipeline::prepareTexture");
    }
    // Largest buffers and images of this device, for choosing how much content to load. A browser
    // grants what its page asked for, or 256 MiB and 128 MiB. Direct3D 12 always has 4 GiB. A
    // larger scene throws std::length_error naming both sizes. See docs/stage.md#limits.
    [[nodiscard]] DeviceLimits limits() const noexcept;
    // True when a fixed GPU skin writes directly into the scene vertex buffer.
    // False without skinning, with separate output, or when the device needs a copy.
    [[nodiscard]] bool directSkinning() const noexcept;
    // Local budget minus current usage and Config::reservedMiB, in bytes, on the selected adapter. A snapshot,
    // not a reservation. Unavailable on WebGPU or when the driver cannot report it.
    [[nodiscard]] std::optional<std::uint64_t> localMemoryHeadroom() const noexcept;
    // Render pipelines compiling in the background. Windows includes optional upscaling cameras;
    // other native profile programs compile synchronously. Quality or shader edits can raise it. Draw once
    // to request the programs needed by that frame, then wait for zero to avoid a loading hitch.
    // Include each material, blend and sidedness kind in that draw. Optional upscaling and
    // raster switches hold the last picture while their requested programs compile.
    [[nodiscard]] unsigned compiling() const noexcept;
    // Programs refused in the background. A ready fuller camera or renderer fallback draws instead.
    // Synchronous native program failures still report from construction.
    [[nodiscard]] ProgramState programState() const;
    // Whether Quality::virtualGeometry draws, and what it used in the last view of the window or a
    // target.
    [[nodiscard]] GeometryState virtualGeometry(unsigned target = UINT32_MAX) const;
    // Whether Quality::occlusionCulling runs, and what it culled in the last view of the window or a target.
    [[nodiscard]] CullingState occlusionCulling(unsigned target = UINT32_MAX) const;
    // True when hardware ray tracing (DXR) is active on this pipeline.
    [[nodiscard]] bool tracing() const;
    [[nodiscard]] ShadowTechnique shadowTechnique() const noexcept {
        return tracing() || activeRays.drawn ? ShadowTechnique::rayTraced : ShadowTechnique::raster;
    }
    // Last submitted view. Working bytes include the share of the existing light buffer, the light
    // points and the peak acceleration payload, excluding driver alignment and shader binaries.
    [[nodiscard]] DiffuseTechnique diffuseLight() const noexcept { return activeDiffuse; }
    // True when the last submitted view used a reduced region or incomplete geometry.
    [[nodiscard]] bool diffuseLimited() const noexcept { return activeDiffuseLimited; }
    // Which filter drew Finish::defocus in the last submitted view.
    [[nodiscard]] FocusTechnique focusBlur() const noexcept { return activeFocus; }
    // What the last submitted view evaluated at light points instead of at every pixel.
    [[nodiscard]] LightPointState lightPoints() const noexcept { return activePoints; }
    // Whether rays drew the shadows of the last submitted view with Effects::rayShadows, and why not.
    [[nodiscard]] const RayShadowState& rayShadows() const noexcept { return activeRays; }
    // What Effects::openSky did in the last submitted view: its tier, and the light it gave the scene.
    [[nodiscard]] const OpenSkyState& openSkyState() const noexcept { return activeSky; }
    // State of Effects::weather in the last submitted view: its derived parameters, drop count and why
    // drops do not draw.
    [[nodiscard]] const WeatherState& weatherState() const noexcept { return activeWeather; }
    // True when the last submitted view drew Effects::contactShadows. The shadow map alone draws elsewhere.
    [[nodiscard]] bool contactShadows() const noexcept { return activeContact; }
    // How many lamps had them in that view, at most ContactShadows::lamps.
    [[nodiscard]] unsigned contactLamps() const noexcept { return activeContactLamps; }
    // True when the last submitted view ran OcclusionQuality::traced and not its fallback.
    [[nodiscard]] bool occlusionTraced() const noexcept { return activeTraced; }
    [[nodiscard]] std::uint64_t diffuseBytes() const noexcept { return activeDiffuseBytes + surfaceBytes; }
    // Whether edit() takes scene edits: Tracing::raster, Quality::computeBend = false and
    // Quality::materialMaps = false. render::checkTerrainDevice asks it.
    [[nodiscard]] bool editable() const { return !tracing() && preparedOptions.takes(detail::Option::Pipeline_edit); }
    // Resize the window targets in pixels. Same-size calls are a cheap no-op. A device without the memory
    // throws and keeps the old size. In a browser the result of the allocation arrives later. Until then,
    // and after a refusal, the scene keeps the old size and is scaled. See OutputState::imagesReason.
    void resize(unsigned width, unsigned height);
    // Last submitted view (window or target). Zero extent before the first successful draw.
    [[nodiscard]] TemporalState temporalState() const noexcept { return activeTemporal; }
    [[nodiscard]] ReflectionState reflectionState() const noexcept { return activeReflection; }
    // What Effects::outlines drew in the last submitted view.
    [[nodiscard]] OutlineState outlineState() const noexcept { return activeOutline; }
    // What Effects::debugDraw drew in the last submitted view, and what it left out.
    [[nodiscard]] render::DebugDrawStats debugDrawStats() const noexcept { return activeDebug; }
    // True when this pipeline reserved the previous-frame screen tracer.
    [[nodiscard]] bool hasScreenReflections() const noexcept { return screenReflections; }
    [[nodiscard]] bool hasLobes() const noexcept { return preparedOptions.active[unsigned(detail::Option::Quality_lobes)]; }
    // True when this pipeline reserved Quality::scatterBlur.
    [[nodiscard]] bool hasScatterBlur() const noexcept {
        return preparedOptions.active[unsigned(detail::Option::Quality_scatterBlur)];
    }
    // True when this scene has a clear coat whose maps are not bound, so Quality::lobes draws it evenly
    // with its own roughness. It changes with an edit, not with Effects::disableLobes. Only a browser
    // runs out of textures for them: when a sheen or specular map pair of the scene cannot share one
    // texture, or the coat's strength and roughness maps cannot. Direct3D 12 always draws them.
    [[nodiscard]] bool coatMapsLimited() const noexcept;
    // True when every view draws its materials without their extra lobes, as with Effects::disableLobes. Only with
    // Config::softwareAdapter and shadow pages: the software adapter of Windows takes minutes, hangs or draws
    // these surfaces incorrectly. The log reports it when the pipeline starts. Hardware adapters always draw the
    // lobes.
    [[nodiscard]] bool plainLobes() const noexcept { return simpleLobes; }
    // How the last submitted view drew its surfaces with MaterialLobes::scatter.
    [[nodiscard]] ScatterMode scatterMode() const noexcept { return activeScatter; }
    [[nodiscard]] RasterProfile rasterProfile() const noexcept { return activeRaster; }
    // Select between frames. False means unavailable or still preparing; the current profile
    // and history stay intact. With upscaling prepared, first use allocates the profile's images.
    [[nodiscard]] bool selectRaster(RasterProfile profile);
    // Select a prepared profile and fit the shared page pool. Zero disables directional pages.
    // Invalid or unprepared requests leave the old set live. pageSide selects smaller power-of-two
    // pages (128..1024). Zero uses the reserved size. Only pages of the selected size stay in
    // memory. A change of size allocates them, redraws every page and restarts history. D3D12 waits
    // for the GPU once. In a browser the change takes effect some frames later, once the memory is
    // granted. After a refusal the earlier pages stay. See OutputState::imagesReason. reach follows
    // setSunCascades. sunPoolMiB replaces the optional Quality budget for this level.
    void selectRaster(RasterProfile profile, unsigned cascades, float distance, unsigned pageSide = 0,
                      float reach = 0, unsigned sunPoolMiB = 0);
    // Choose between frames what the window and every render target hold: the scale and history of
    // the temporal resolve, and the images of screen reflections. Only this profile's images stay
    // in memory. Construct with Quality::temporalScale or Quality::screenReflections to prepare the
    // programs. Without them a request throws std::invalid_argument and changes nothing. Allocates
    // at the current sizes and restarts every history. D3D12 waits for the GPU once. Selecting the
    // active profile does nothing. When a history does not fit, the view draws the smaller one or
    // the stock resolve, and temporalState() reports it. In a browser the change takes effect some
    // frames later, once the memory is granted. viewProfile() returns the profile in use.
    void selectViews(const ViewProfile& profile);
    [[nodiscard]] const ViewProfile& viewProfile() const noexcept { return activeViews; }
    // The profile of the last selectViews(). Differs from viewProfile() only while a browser has not granted its memory.
    [[nodiscard]] const ViewProfile& requestedViews() const noexcept { return wantedViews; }
    // Between frames on the render thread. Settings are copied; the scene and output size
    // are unchanged. Off restores the saved ViewProfile. The same request does nothing;
    // the newest request is prepared before the next view's commands are recorded.
    // Presence of Quality::upscale at construction is required, even to start off.
    // Invalid enums throw invalid_argument naming Upscale.mode/technique; absent preparation
    // names Quality::upscale and raysynapse_stage_upscaling. Rejection preserves the old request.
    // Size/mode changes may allocate; hardware refusal chooses a fallback or holds the last
    // completed picture. Steady draws allocate/compile no upscaling resources.
    // WebGPU uses the prepared one-sample profile for all views while any view requests
    // upscaling; a pair without that profile keeps its reported stock fallback.
    void setUpscale(Upscale request);
    // Independent request for an existing target slot. Replacement by setTargets invalidates
    // its history and starts the new slot with the construction request. An invalid target
    // throws out_of_range before changing anything. Do not edit during a draw or open batch.
    void setUpscale(unsigned target, Upscale request);
    // Owned snapshot; reads do not wait for the GPU. Before the first completed view active
    // is off and dimensions zero; support already describes all prepared techniques. Pending
    // edits appear in requested, while active/dimensions describe the last completed draw.
    // An absent construction option reports notPrepared support. No provider types escape.
    [[nodiscard]] UpscaleState upscaleState() const;
    // The corresponding target's last completed view, with independent history/exposure.
    // A new WebGPU target reports notPrepared support until its first preparation.
    // Invalid target throws out_of_range. A skipped target resets on its next draw.
    [[nodiscard]] UpscaleState upscaleState(unsigned target) const;
    // Clear temporal accumulation history (call after camera cuts or look switches).
    void reset();
    // Declare the offscreen views, between frames and preferably while loading: it allocates every
    // image, and D3D12 waits for the GPU once. A target that no frame draws costs only this memory. Each
    // has its own camera, history and exposure. The same list again does nothing. Another list replaces
    // all targets, whose images start empty, and leaves the window's image and history alone.
    //
    // In a browser the result of the allocation arrives some frames later. Until then, and after a
    // refusal, the earlier images stay: a target draws into the one with its index, at its earlier size.
    // Without one renderTo draws nothing. While the HUD shows such a target the window keeps its last
    // image, and after a refusal the HUD shows the target black. output().imagesReason then has the
    // reason. The request is repeated after an edit or 300 views, and at once for another list. An empty
    // list and Config::repeatable take effect in the call. New images are black until each is drawn
    // again.
    //
    // In a browser with Quality::upscale, drawing and presenting keep the last window image until the
    // new images exist, and upscaleState reports waiting. After a refusal it has the reason, and only
    // another list, which may be empty, resumes drawing. The window history then continues. It restarts
    // when the sample count of the camera changes with the targets.
    void setTargets(std::span<const RenderTarget> targets);
    // Bytes charged for this configured target's images, or zero for an absent index. In a browser also
    // zero until the images of the last setTargets exist. To draw a target once, call renderTo until
    // this is nonzero after the call. D3D12 includes allocation padding. WebGPU reports logical texel
    // storage. Excludes shared resources, transient replacements and driver overhead.
    [[nodiscard]] std::uint64_t targetStorage(unsigned index) const noexcept;
    [[nodiscard]] RasterStorage rasterStorage() const noexcept;
    // Show the batch's targets through the HUD and present the window without a view of its own.
    // For a window with one, set the HUD with setHud and call draw instead. Without a renderTo in
    // the batch it shows only the clear colour (sRGB, while Lighting::clear is linear) and the HUD, for a
    // loading screen; it then restarts every target's history. Needs the same pipeline as
    // setTargets: photometric raster, fixed maps and no compute bend.
    void present(const Hud& hud, glm::vec4 clear = {0, 0, 0, 1});
    // Choose SDR or HDR for the window between frames. Takes effect at the next draw,
    // which rebuilds the swap chain or reconfigures the canvas when the format changes.
    // Throws std::invalid_argument for invalid nits, or HDR without Quality::outputPass.
    // An HDR request the display cannot show stays in SDR. output() says why.
    void setOutput(const Output& output);
    // What the window presents now. HDR availability is checked again at each resize
    // and every 30 draws, so moving the window to another display or toggling Windows
    // HDR is followed.
    [[nodiscard]] OutputState output() const;
    // The newest exposure the GPU has finished for the window or a render target. Never
    // waits. Manual views report Lighting::exposure. Empty before the first result.
    // A reported submission failure invalidates both kinds of reading. Recreate the pipeline.
    [[nodiscard]] std::optional<ExposureReading> exposure() const;
    [[nodiscard]] std::optional<ExposureReading> exposure(unsigned target) const;

    // Set the simulated fire and smoke volumes. Call once a frame before drawing, after setLights, with
    // the complete list, which is copied. Advances the simulation by `seconds`: zero pauses it and 1/60
    // takes one step. Every view of the frame draws the same state. An empty list removes all volumes.
    // Throws std::invalid_argument before anything changes when a volume is invalid. Needs
    // Quality::volumes.
    void setVolumes(std::span<const Volume> volumes, double seconds);
    // What the last view drew, with which technique and why. See docs/volumes.md.
    [[nodiscard]] VolumeState volumeState() const;

    // Copy a HUD composited after the display resolve on every later draw. An empty Hud removes it.
    // Hud::target shows a target of setTargets: its picture of this frame, or the last one if this
    // frame did not draw it. Throws std::invalid_argument for a target that is not declared. draw
    // checks again, because the set can change and a target can still be without a picture.
    // Stage raysynapse_stage_hud.
    void setHud(const Hud& hud);

    // Between frames only, outside policy callbacks, on the render thread.
    // Supply all overlays. Omitted maps return to their initial bindings.
    // The host can release source data after the call.
    void setMaterialMaps(std::span<const MaterialMap> maps);

    // A fresh nonempty replacement. Only the last accepted version is retained.
    // After submission, switch between that exact set and the initial bindings.
    // A stale, foreign or unsubmitted version returns false without changing state.
    [[nodiscard]] MaterialMapVersion cacheMaterialMaps(std::span<const MaterialMap> maps);
    [[nodiscard]] bool selectMaterialMaps(const MaterialMapVersion& version, bool enabled);

    // The caller appended to the scene or rewrote part of it. Call between frames, after
    // changing the arrays and before the next draw. Returns without waiting for the GPU:
    // frames already submitted finish with the old data, and storage they still read is
    // released when they are done. Buffers and tables grow by doubling. D3D12 runs the copies
    // of small changes with the next frame, so several edits before it cost one submission. Throws
    // std::invalid_argument before anything changes when the edit is not usable, and
    // std::length_error naming the limit when the scene outgrows the device. D3D12 reports
    // texture data that it cannot decode as std::runtime_error, also before any change.
    // Needs Tracing::raster, Quality::computeBend = false and Quality::materialMaps = false.
    // With Quality::skinning, add or remove the actor before the call. A setup that did not
    // follow a moved tail throws std::invalid_argument, and on WebGPU one that outgrew a
    // storage buffer throws std::length_error, both before anything changes.
    SceneStorage edit(const render::SceneEdit& change);

    // Layer shown by the last view. A browser shows the finished image until it has compiled a new
    // layer.
    [[nodiscard]] PictureLayer layerShown() const noexcept { return activeLayer; }
    // Whether this pipeline can show a layer, and the next layer that it can show, for cycling
    // through them. The last one is followed by the finished image. See Finish::layer.
    [[nodiscard]] bool shows(PictureLayer layer) const;
    [[nodiscard]] PictureLayer layerAfter(PictureLayer layer) const;
    // Textured layers for terrain drawn with `material`, which must select terrainLayersShader
    // in Quality::shaders (staged with raysynapse_stage_terrain_layers). Copies the layers' maps
    // into three texture arrays, the terrain's weight map into a texture sampled per pixel
    // and the factors into a small buffer; the host can free its data after the call. Between
    // frames only. D3D12 waits for the upload to finish; WebGPU queues it before the next frame. Throws std::invalid_argument naming
    // the layer and field (render::checkTerrainLayers), the material or the setting before
    // anything changes. At most 32 materials; calling it again for a material replaces its
    // layers. Until it is called the material draws white. Returns the bytes uploaded.
    // Needs Tracing::raster and Quality::materialMaps = false.
    std::uint64_t setTerrainLayers(unsigned material, const render::TerrainLayers& layers,
                                   const render::Terrain& terrain);
    // Send a rectangle of the terrain's weight map after Terrain::paint changed it, in samples.
    // Between frames. Does not wait for the GPU. Returns the bytes uploaded, 4 a sample.
    std::uint64_t paintTerrainLayers(unsigned material, const render::Terrain& terrain, std::uint32_t column,
                                     std::uint32_t row, std::uint32_t columns, std::uint32_t rows);

    // Write a rectangle of a texture from Quality::hostPictures, for the next frame and every one after it.
    // Call between frames, any number of times. `pixels` holds the rows from the first, 1 byte a texel for
    // Picture::r8 and 4 for rgba8, and can be released after the call. With `stride`, the texels from one
    // row to the next, it can be a part of a larger array. Does not wait for the GPU. Cached shadows do not
    // track the texture: when an alpha test reads it, also change Material::parameters. Throws
    // std::invalid_argument before anything changes. Returns the bytes taken. See docs/painted-pictures.md.
    std::uint64_t paint(unsigned picture, const PictureRect& where, std::span<const std::uint8_t> pixels,
                        unsigned stride = 0);

    // Copy up to 32 rectangles between draws. An empty list removes their indirect light.
    void setIndirectSurfaces(std::span<const IndirectSurface> surfaces);

    // Copies the sources. The view determines clustering at draw time. The lamps selected by
    // setShadowPages stay selected, by index in this list. If the new list needs more pages than the pool
    // has, this throws std::invalid_argument naming Quality::shadowPages and the old list stays. Before a
    // spot becomes a point light, deselect its shadow with setShadowPages.
    void setLights(std::span<const render::lights::Light> lights, render::lights::Options options = {});
    [[nodiscard]] render::lights::Stats lightStats() const { return localSet.stats(); }
    // Capsule occlusion for characters: capsules attached to joints occlude the sky, bounced light
    // and every lamp without its own shadow. Copies the list. Call it after posing, before a draw.
    // Empty turns it off. At most 64 bodies of 16 capsules, or std::invalid_argument. Needs
    // Quality::photometric, and neither a shadow map nor an extra pass. See docs/body-shade.md.
    void setBodyShade(std::span<const render::shade::Capsule> capsules, const render::shade::Options& options = {});
    // What the last view uploaded. Zero bodies while it is off.
    [[nodiscard]] render::shade::Stats bodyShadeStats() const {
        return shadeCapsules.empty() ? render::shade::Stats{} : shadeSet.stats();
    }

    // Only the selected sources use the page pool. The sun retains the
    // reflective-map fallback when it is not selected. See shadows::Options.
    // Window and target views share one pool. Change options between frames. A pool too
    // small for the selection throws std::invalid_argument naming Quality::shadowPages.
    void setShadowPages(const render::shadows::Options& options);
    // Sun shadows out to `distance` metres in 1 to 4 cascades fitted to each view's camera, keeping
    // the local lights already selected. Reserve Quality::shadowPages of at least `cascades` for
    // each view that draws them. Zero cascades turns them off. A `reach` above `distance` adds
    // shadows of static casters out to that many metres around the camera, from two more pages. See
    // Quality::sunReach and docs/sun-shadows.md.
    void setSunCascades(unsigned cascades, float distance, float reach = 0);
    [[nodiscard]] render::shadows::Stats shadowStats() const {
        return shadowSet ? shadowSet->stats() : render::shadows::Stats{};
    }

    // Optionally order split glass after culling and before the device sees the packet.
    // Passing nullopt restores draw-centre ordering. Stats describe the latest view.
    void setTriangleOrder(std::optional<render::TriangleOrderLimits> limits);
    [[nodiscard]] render::TriangleOrderStats triangleOrderStats() const { return lastOrder; }

    // Poll on the submitting thread. False means pending, true consumes the snapshot.
    // Unknown tags and spans of the wrong length are rejected without consuming data.
    bool pollField(uint64_t tag, std::span<glm::vec4> destination);

    // Convenience overload for callers using ordinary scene policy and no bend.
    void drawField(render::ViewInput input, FieldFrame field, const Lighting& lighting = {},
                   const Effects& effects = {}) {
        draw(input, lighting, effects, render::ScenePolicy{}, nullptr, nullptr, field);
    }

    // Lighting changes invalidate history unless continuous motion is declared.
    // Optional snapshot is overwritten, never retained. views == 1 only
    // after a successful submission. Counts exclude HUD, resolves and shadows.
    // It ends the frame that renderTo began: call it after every renderTo of the frame. Targets
    // that the frame left out restart their history. When the HUD shows a target without a picture
    // (std::logic_error) or one that is no longer declared (std::invalid_argument) nothing is
    // drawn, the window keeps its last picture and the frame stays open. Draw the target or set
    // another HUD, then call draw again. While the first picture of a target that renderTo asked for
    // is still being prepared, the window keeps its last picture and nothing is thrown. See docs/display.md.
    template <class Policy = render::ScenePolicy>
    void draw(render::ViewInput input, const Lighting& lighting = {}, const Effects& effects = {},
              Policy&& policy = Policy{}, const render::Bend* bend = nullptr,
              FrameStats::Totals* stats = nullptr, FieldFrame field = {}) {
        if (stats)
            *stats = {};
        // A held HUD or a pending surface can return before view preparation.
        direct.pendingCut |= input.cut;
#ifdef __EMSCRIPTEN__
        prepareWindow(input);
        if (upscaleInitial && !prepareTargetFrame())
            return;
#endif
        if (holdWindow(shownTargets))
            return;
        batch.require(shownTargets); // Before anything is recorded.
        try {
            (void)run(renderer, direct, UINT32_MAX, width, height, input, lighting, effects,
                      std::forward<Policy>(policy), bend, stats, field);
        } catch (...) {
            batch.refused();
            throw;
        }
        endBatch();
    }

    // Draw one offscreen view of this frame, before the draw or present that shows it. A target drawn in every
    // window frame keeps its own history and exposure. One that a frame leaves out keeps its picture and
    // restarts its history at its next renderTo. Under an open sky the light is complete in a single draw, and
    // the clouds are once openSkyState().cloudsComing is false after the call.
    template <class Policy = render::ScenePolicy>
    void renderTo(unsigned target, render::ViewInput input, const Lighting& lighting = {},
                  const Effects& effects = {}, Policy&& policy = Policy{},
                  FrameStats::Totals* stats = nullptr) {
        if (stats)
            *stats = {};
        if (target >= views.size())
            throw std::invalid_argument("Render target out of range");
        views[target]->history.pendingCut |= input.cut;
        glm::uvec2 size(targets[target].width, targets[target].height);
#ifdef __EMSCRIPTEN__
        settleWindow();
        if (upscaleInitial && !prepareTargetFrame())
            return;
        if (!prepareTarget(target, input, size))
            return;
#endif
        auto& view = *views[target];
#ifndef __EMSCRIPTEN__
        if (batch.drawn(target))
            finishVendorFrame();
#endif
        if (run(view.renderer, view.history, target, size.x, size.y,
                input, lighting, effects, std::forward<Policy>(policy), nullptr, stats))
            batch.add(target);
        else
            batch.wait(target);
    }

#if !defined(__EMSCRIPTEN__) || defined(RAYSYNAPSE_WEB_PROFILES) // The test page provides its own capture.
    // Save the last presented frame as an 8-bit PNG at path (Windows only; waits for GPU).
    void capture(const std::filesystem::path& path) const;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    // Serialized studio measurements only. Both wait for the latest submitted frame.
    void benchmarkWait() const;
    [[nodiscard]] BenchmarkSample benchmarkSample() const;
#endif
#endif
  private:
    unsigned upscaleRequestedSamples = 1; // Captured before preparation normalizes Quality.
    RasterProfile upscalePreparedOffRaster{}; // Normalized caller profile, before starting in the one-sample profile.
    struct Impl;
    std::unique_ptr<Impl> impl_;
    using Packet = detail::ViewPacket;
    static constexpr unsigned fieldBegin = Packet::fieldBegin, fieldCount = Packet::fieldCount, fieldLevels = Packet::fieldLevels,
                              triangleBegin = Packet::triangleBegin;
    static constexpr unsigned diffuseEnd(unsigned draws) {
        return triangleBegin + detail::DiffuseReservation::treeLimit(draws) + detail::DiffuseReservation::gridLimit;
    }
    render::Renderer<1, Packet> renderer;
    unsigned width, height;
    RasterProfile activeRaster;
    bool reconstruction = false; // Quality::temporalScale or present upscale prepared the programs.
    ViewProfile activeViews, wantedViews; // Different only while a browser has not granted the images.
    unsigned viewSet = 0; // How often selectViews changed them.
    std::optional<Upscale> upscaleInitial;
    bool upscaleSceneReaders = false; // Prepared host shaders that sample scene colour/history.
    RasterProfile upscaleOffRaster{}; // Explicit selectRaster edits change the saved off profile.
    ViewProfile upscaleNativeProfile{};
    void initializeUpscale(const Quality& quality, bool sceneReaders = false);
    // Blended surfaces or composited layers can draw. Super resolution then keeps the scene from before them.
    bool compositeSnapshot() const noexcept;
    // Every view calls planUpscale. An implementation then prepares only a photometric one.
    upscaling::Choice planUpscale(unsigned target, const upscaling::PlanInput& input, upscaling::View& view);
    upscaling::Choice prepareUpscale(unsigned target, upscaling::PlanInput input, upscaling::View& view);
    upscaling::PlanInput upscaleInput(const render::ViewInput&, const Effects&, const FieldFrame&,
                                    const upscaling::View&, unsigned, unsigned) const;
    TemporalState activeTemporal{};
    detail::RasterOptions preparedOptions;
    bool simpleLobes = false; // plainLobes().
    std::optional<RasterProfile> spareRaster;
    bool oneSampleRefused = false; // The first render targets drop the spare profile. There was no memory to change to it.
    // False while an optional profile prepares; the submitted picture stays. With `wait` a window frame in flight ends
    // first, for a caller that has no later try.
    bool switchRaster(bool wait = false);
#ifdef __EMSCRIPTEN__
    bool prepareTargetFrame(); // Accept camera and target attachments together before a batch starts.
    // The images of another size or view profile come some frames after the call that asked for them.
    void settleWindow(bool view = true);
    void prepareWindow(render::ViewInput& input); // Also gives the view the size that draws.
    bool prepareTarget(unsigned target, render::ViewInput& input, glm::uvec2& size); // The same. False without images.
    void acceptWindow();
#endif
    size_t bendSize{};
    bool bakedLight = false;
    detail::BakedDraws bakedDraws; // For Quality::virtualGeometry.
    const render::Skinning* skinningSetup{}; // Quality::skinning, to compare with Scene::poser.
    detail::PoseNeed poseNeed;
    render::RayVersions rayVersions; // Quality::rayShadows: mesh versions in acceleration structures.
    std::vector<render::RayVersions::Caster> rayCasters;
    bool stripWidths = false, solidWidths = false, radialWidths = false;
    size_t thinVertices{}; // The static width stream and draw classification are uploaded together.
    std::vector<std::array<unsigned, 4>> thinRanges;
    FieldProgram fieldProgram{};
    bool customResolve = false, lastBypass = true;
    bool photometric = false, reversedDepth = false, directionalRefinement = false;
    bool layerInspection = false;
    size_t shaderCount = 0;
    float atmosphereHeight = 0;
    std::vector<render::lights::Light> sources;
    render::lights::Options selection;
    bool reconstructedList = false, layeredLamps = false;
    render::lights::Set localSet;
    std::vector<render::shade::Capsule> shadeCapsules;
    render::shade::Options shadeOptions;
    render::shade::Set shadeSet;
    std::vector<uint32_t> shadeWords; // The lights, the body shade and the lobes of host surfaces.
    std::vector<uint8_t> lobedHosts;  // Packet::lobedHosts of every view that draws lobes.
    void prepareLobes(Packet& packet, const render::Scene& scene);
    DiffuseTechnique activeDiffuse = DiffuseTechnique::off;
    std::uint64_t activeDiffuseBytes = 0, surfaceBytes = 0;
    using DiffuseKey = std::array<unsigned, 10>;
    struct DiffuseMesh {
        unsigned root = 0;
        glm::vec3 minimum{}, maximum{};
        bool round = false;
        std::shared_ptr<const render::clusters::Data> clusters{};
    };
    struct DiffuseRoot {
        unsigned draw = 0;
        DiffuseKey key{};
        unsigned root = 0;
        glm::vec3 minimum{}, maximum{};
        bool round = false;
        std::uint8_t probeMask = 255; // Last leading view. An unobserved draw cannot predict a shadow.
    };
    struct DiffuseTriangles {
        detail::DiffuseSource mesh;
        bool mirrored = false;
        DiffuseKey key{};
    };
    std::vector<uint32_t> diffuseWords, lastDiffuse, diffuseGeometry;
    detail::DiffuseReservation diffuseReservation;
    std::vector<DiffuseRoot> diffuseRoots;
    std::vector<DiffuseTriangles> diffuseSources;
    unsigned diffuseMost = 0;
    bool diffuseTextureMips = false;
    unsigned diffusePass = 0;
    // All views share one store of bounce light. The view that wrote it last, and the technique of
    // the window while it draws, which the render targets of that frame also use.
    unsigned diffuseView = UINT32_MAX;
    DiffuseLight windowLight = DiffuseLight::off;
    std::map<DiffuseKey, DiffuseMesh> diffuseMeshes;
    unsigned diffuseUploaded = 0;
    // Set from the first edit on: Scene::indices and Scene::levelIndices that the keys refer to, and the source of each
    // tree.
    const std::uint32_t* diffuseIndices = nullptr;
    std::pair<const std::uint32_t*, std::size_t> diffuseLevels{};
    std::map<DiffuseKey, detail::DiffuseUse> diffuseUses;
    void editDiffuse(const render::SceneEdit& change);
    unsigned fieldUpdate = 0; // Updates since the probe field last started again.
    detail::ProbeView probeView; // Last submitted field and its refill progress.
    unsigned fieldEpoch = 0, fieldStill = 0; // Updates in a row without a change.
    std::uint64_t fieldLamps = 0;            // Where the mesh lights are.
    unsigned fieldMoved = 0;
    // A draw that moved, with its bounds over the current span of 8 frames and over the one before.
    struct Mover {
        unsigned draw = 0, age = 0; // Frames since it last moved.
        glm::vec3 low[2], high[2];
    };
    std::vector<Mover> fieldMovers;
    bool moversPending = false; // Already aged for a leading draw which has not submitted yet.
    std::vector<std::pair<unsigned, std::array<glm::vec3, 2>>> fieldPlaces; // Each draw in the last frame.
    render::OpenSky cloudsSeen; // Sky of the last bounce light, and frames until its clouds count as static.
    unsigned cloudsMoved = 0;
    unsigned cloudsShown = 0; // Frames until the accumulated light no longer contains the last clouds.
    glm::vec3 cloudsEye{0};
    bool cloudsLate = false; // They were not complete yet.
    std::uint64_t fieldState = 0;
    detail::DistantLight distantLight; // Of Quality::environment.
    bool activeDiffuseLimited = false, activeTraced = false;
    FocusTechnique activeFocus = FocusTechnique::none;
    LightPointState activePoints;
    bool activeContact = false;
    RayShadowState activeRays;
    struct EnvironmentReport {
        OpenSkyState sky;
        WeatherState weather;
        detail::WeatherTrack track;
        detail::WeatherEye eye;
    };
    OpenSkyState activeSky;
    WeatherState activeWeather;
    bool weatherReserved = false; // Quality::weather.
    bool upscaleClouds = false; // Reserve the shared compositor snapshot for an optional open sky.
    detail::WeatherTrack weatherTrack;
    detail::ShelterPlan shelterPlan;
    std::vector<detail::WeatherEye> weatherEyes; // The camera of the window and then of each target.
    void prepareWeather(Packet& packet, const Effects& effects, unsigned target, glm::uvec2 size, bool cut,
                        EnvironmentReport& report);
    float skyEye = 0;       // Height of the camera that the sun and moon of the open sky are seen from.
    bool skyWindow = false; // It is that of the window.
    detail::SkyTiers skyTiers;
    unsigned activeContactLamps = 0;
    ScatterMode activeScatter = ScatterMode::none;
    PictureLayer activeLayer = PictureLayer::finished;
    void prepareDiffuse(Packet& packet, const Lighting& lighting, const Effects& effects);
    bool patchesReserved = false;
    std::vector<IndirectSurface> patches;
    std::vector<uint32_t> patchWords;
    void prepareIndirect(Packet& packet, const Lighting& light, const Effects& effects);
    const render::Scene* shadowScene = nullptr;
    std::unique_ptr<render::shadows::Set> shadowSet;
    render::shadows::Options shadowOptions;
    unsigned pageCount = 0, pageSize = 0, reservedPageCount = 0, reservedPageSize = 0;
    unsigned askedPageSize = 0; // A browser has these pages some frames later.
    bool sunPoolRefused = false;
    bool sunCache = false;
    bool keepStill = false; // Quality::movingShadows with shadow pages.
    bool pagesSelected = false, automaticPages = false;
    struct MapState {
        uint64_t revision{};
        bool normal{}, overrideAlpha{}, pendingAlpha{};
    };
    std::vector<MapState> mapState;
    bool pendingMasks{};
    std::shared_ptr<const std::vector<unsigned>> cachedAlbedo;
    std::vector<uint64_t> drawRevision; // Bumped when an edit gives a draw another mesh.
    SceneStorage store(const render::SceneEdit& change); // For an editable() scene. The backends do not check it again.
    SceneStorage editLevels(const render::SceneEdit& change);
    int terrainShader = -1;              // Quality::shaders index of terrainLayersShader, or -1.
    std::vector<int> terrainSlots;       // By material: its terrain layer slot, or -1.
    std::uint64_t layTerrain(unsigned material, unsigned slot, const detail::TerrainPack& pack);
    std::uint64_t paintTerrain(unsigned slot, std::uint32_t column, std::uint32_t row, std::uint32_t columns,
                               std::uint32_t rows, std::span<const std::uint8_t> rgba);
    std::vector<HostPicture> pictures;   // Quality::hostPictures.
    void paintPicture(unsigned picture, const PictureRect& where, std::span<const std::uint8_t> pixels, unsigned stride);
    bool selectResidentMaps(bool enabled);
    void prepareMaps(std::span<const MaterialMap> maps) const;
    void commitMaps(std::span<const MaterialMap> maps) noexcept;
    std::vector<ReflectionPlane> planes;
    void reserveMirror(Packet&, size_t count) const;
    void prepareMirror(Packet&, const ScreenReflections&) const;
    bool mirrorAvailable(unsigned target) const noexcept;
    void returnMirror(unsigned target); // For a view that needs a mirrored camera and was configured without one. Call once per frame.
    bool prepareDetail(unsigned target); // True when the view holds a history pair for this frame.
    bool configureViews(const ViewProfile& profile); // False when the images come later.
    void acceptViews(const ViewProfile& profile);
    void selectPagePool(unsigned side, unsigned budgetMiB);
    bool resizePages(unsigned count, unsigned side, bool optional); // False when the pages in use stay, for now or for good.
    void acceptPages(unsigned count, unsigned side);
    void adopt(const Quality&); // Before initShadows, on every device.
    void initShadows(const render::Scene&, const Quality&);
    clusters::Store* clusterStore = nullptr; // Of the device. Null where Quality::virtualGeometry cannot draw.
    bool geometryAsked = false;              // Quality::virtualGeometry.
    std::string geometryReason;              // Why it does not draw.
    static constexpr const char* UNDRAWN = "No frame has drawn the models with clusters yet";
    static constexpr const char* FEW = "The animated models in view have too few triangles to draw faster from clusters";
    static constexpr const char* COMING = "The clusters of animated models are not in GPU memory yet";
    const char* geometryWait = UNDRAWN;      // Why it did not draw the last frame.
    unsigned geometryComing = 0;             // Models whose memory a browser has not granted yet.
    unsigned geometryAbsent = 0;             // Meshes with clusters that detail levels drew in the last frame.
    bool geometryStale = false;              // Fewer than before, so shadow pages still hold levels of some.
    void prepareGeometry(Packet&, const Effects&, bool reflecting);
    void prepareGeometryPages(Packet&, const Lighting&, const Effects&, bool tiled);
    bool cullingAsked = false, cullingRuns = false; // Quality::occlusionCulling can draw here, and its programs are there.
    std::string cullingReason = "No frame has been drawn yet"; // Why it does not, or did not in the last frame.
    struct CullingView {
        hidden::Pace pace;
        bool tested = false; // The last frame had objects to test.
        std::string reason;  // Why the last frame could not.
    };
    std::vector<CullingView> cullingViews; // The window and then each target.
    const char* cullingWaits(unsigned slot); // Why its programs cannot draw a view yet, or what memory it waits for, or null.
    void prepareHidden(Packet&, const Effects&);
    void preparePose(Packet&, const Effects&);
    const char* posesAll(const Packet&, const Effects&) const; // What reads the vertices of every body, or null.
    const char* posesCasters(const Packet&, const Lighting&, const Effects&) const; // The same for bodies that cast shadows.
    void chooseRays(Packet&, const Lighting&, const Effects&);
    bool raysReady() const; // Whether the next view may trace shadows: the adapter supports it and has the memory.
    std::span<const unsigned> cullingCounts(unsigned slot) const; // See hidden::Count.
    std::uint64_t cullingBytes() const;
    clusters::PageWatch geometryPages;
    std::vector<unsigned> geometryDraws; // Of the last frame with clusters, for the window and then each target.
    struct Kept {
        unsigned draws = 0;
        const char* why = nullptr;
    };
    std::vector<Kept> geometryKept; // The same for the draws that kept their triangles.
    Kept geometryShadows;           // Bodies from clusters that cast from triangles in the last frame.
    std::vector<const char*> geometryBodies; // Why such a view drew from detail levels although clusters can draw, or null.
    std::vector<bool> castSeen;              // Counted in geometryShadows already.
    std::vector<unsigned> posedDraws;        // Those of bodies with clusters in the view that a frame prepares.
    bool geometryCasts = false;              // They draw from clusters there, so shadow pages may take bodies from them too.
    std::vector<clusters::Worth> geometryWorth; // Whether bodies come from clusters, for the window and then each target.
    // The counters of the last finished frame of a view.
    const clusters::Counts& geometryCounts(unsigned slot) const;
    // The same of all frames that finished before the last one began. A browser can tell of several at once.
    std::span<const clusters::Counts> geometryFinished(unsigned slot) const;
    // Why its programs cannot draw yet in a view of this size, or null. The first call starts them. `detail` is about
    // how many triangles the clusters in the view have, and `objects` the most of them that it draws. `early`: this
    // frame draws none, so the memory can come a part at a time. geometryBegun() says when only a little is left.
    const char* geometryWaits(unsigned slot, glm::uvec2 pixels, std::uint64_t detail, std::size_t objects, bool early);
    bool geometryBegun() const;
    // Number of objects that one of its lists can hold now, for a view or some shadow pages with up to
    // `objects`.
    unsigned geometryHolds(std::size_t objects, unsigned share = 1);
    const clusters::Room& geometryRoom() const;
    std::uint64_t geometryBytes() const; // Of its working buffers.
    bool prepareShadows(Packet&, const Lighting&, const Effects&, const render::Perspective&, unsigned target);
    void checkShaders(const render::Scene&) const;
    void checkProfile(const render::ViewInput&, const Lighting&, const Effects&) const;
    // The light of a frame, with the sun or moon of the open sky while it is on. `eye` is the height of the camera.
    [[nodiscard]] Lighting skyLighting(const Lighting& given, const Effects& effects, glm::vec3 eye, unsigned target,
                                       render::SkyTier asked, OpenSkyState& report);
    render::Bend lastBend{};
    struct History {
        std::unique_ptr<upscaling::View> upscale;
        Effects effects;
        Lighting light;
        glm::vec3 ambient{0}; // Of the host alone. `light` includes the weather.
        float struck = 1;     // See detail::flashMemory.
        bool lightsChanged = false;
        bool reconstruction = false;
        bool exposureFresh = true;
        bool rebuilt = false, finer = false, steady = false, accumulated = false; // `rebuilt`: not by the stock resolve.
        unsigned age = 0; // Submitted since the last restart.
        bool stockMirror = false;
        bool nativeStart = false;
        bool pendingCut = false; // A one-tick camera jump lasts until this view has a new picture.
        glm::uvec2 size{};
        std::uint64_t frames = 0, shot = 0;
        std::uint64_t smoke = 0; // VolumePlan::version() of the last draw.
        // The light list of the last draw. Views can take turns with setLights.
        std::vector<render::lights::Light> lights;
        render::lights::Options selection;
    } direct;
    struct View {
        View(const render::Scene& scene, bool pages, const detail::VertexMotion& motion) : renderer(scene) {
            renderer.output().firstDynamic = scene.deform.firstDraw;
            if (pages)
                renderer.output().casters.resize(scene.draws.size());
            renderer.output().motion.configure(motion.shaders(), scene.draws.size());
        }
        render::Renderer<1, Packet> renderer;
        History history;
    };
    std::unique_ptr<render::TriangleOrder> order;
    render::TriangleOrderStats lastOrder;
    bool gpuDeformation = false;
    detail::Batch batch;             // Views recorded for this window frame.
    std::uint32_t shownTargets = 0; // By the HUD of setHud, one bit each.
    void endBatch();
#ifndef __EMSCRIPTEN__
    void finishVendorFrame() noexcept;
#endif
    // Ends a frame whose HUD shows a target that is still being prepared. True keeps the last window picture.
    bool holdWindow(uint32_t shown);
    bool preparing = false;
    struct Preparing {
        explicit Preparing(bool& value) : flag(value) { flag = true; }
        ~Preparing() { flag = false; }
        Preparing(const Preparing&) = delete;
        Preparing& operator=(const Preparing&) = delete;
        bool& flag;
    };
    std::vector<RenderTarget> targets;
    unsigned targetSet = 0; // How often they changed. A policy forgets the targets of an earlier set.
    unsigned targetTries = 0; // How often setTargets asked for others, also in vain. SampleSwitch counts these.
    std::vector<std::unique_ptr<View>> views;
    void configureTargets(std::span<const RenderTarget> list);
    void presentTargets(const Hud& hud, glm::vec4 clear);
    void storeHud(const Hud& hud, std::span<const std::uint8_t> declared);
    bool outputPass = false, hdrRequested = false, bloomPyramid = false, focusReserved = false;
    bool screenReflections = false; // Quality::screenReflections.
    ReflectionState activeReflection{};
    detail::VolumePlan volumePlan;
    unsigned volumeLayer = 1;       // Scene pixels across a pixel of the layer in the last view.
    std::uint64_t volumeStorage = 0; // Bytes of the volumes and their layer.
    OutlineState activeOutline{};
    render::DebugDrawStats activeDebug{};
    unsigned outlineSamples = 0;
    void prepareOutlines(Packet& packet, const Effects& effects, const render::Perspective& camera, glm::uvec2 size);
    void applyOutput(const Output& output);
    [[nodiscard]] OutputState outputState() const;
    // Slot 0 is the window, slot 1 + i render target i.
    void requireHistory() const;
    // Throws when the pipeline can no longer draw: DeviceLost with the report of lost(), or how to recover after a
    // failed submission. Gives the same text on every graphics API. For calls that change what is drawn.
    void requireDrawable() const;
    [[nodiscard]] std::optional<ExposureReading> reading(unsigned slot) const;
    [[nodiscard]] std::optional<ExposureReading> manualReading(const History& history) const;
    [[nodiscard]] double graphicsBytes() const; // In use now, for the profiler. 0 when that is not known.
    [[nodiscard]] bool cloudsArrive(unsigned target) const; // Whether the initial clouds of a sky arrive in this frame.
    // One call, including renderTo. The display size stays fixed when the
    // prepared input switches to a smaller scene viewport.
    struct ViewRequest {
        render::Renderer<1, Packet>& active;
        History& history;
        unsigned target;
        glm::uvec2 size;
        render::ViewInput input;
        const Lighting& given;
        Effects effects;
        const render::Bend* bend;
        const FieldFrame& field;
    };
    struct ViewPlan {
        Lighting lighting;
        render::ShadowView sun;
        TemporalScale requested = TemporalScale::off, scale = TemporalScale::off;
        bool reflecting = false, diffuse = false;
        bool stockMirror = false, weatherCut = false, hostCut = false, startNative = false, integrate = false;
        std::uint64_t smoke = 0; // VolumePlan::version() before this view draws.
    };
    void validateView(ViewRequest&);
    bool prepareProvider(ViewRequest&);
    void planViewport(ViewRequest&, ViewPlan&);
    void prepareSceneInputs(const ViewRequest&, bool diffuse);
    void planHistory(ViewRequest&, ViewPlan&, const render::Perspective& lastCamera);
    [[nodiscard]] std::optional<ViewPlan> prepareView(ViewRequest&, EnvironmentReport&);
    void preparePacket(const ViewRequest&, const ViewPlan&, EnvironmentReport&);
    void acceptView(const ViewRequest&, const ViewPlan&);
    void discardView(const ViewRequest&, FrameStats::Totals*);
    void rememberView(const ViewRequest&, const ViewPlan&, float struck);
    void countView(glm::uvec2 size, FrameStats::Totals&, render::Profiler*) const;
    bool submitView(const ViewRequest&, const ViewPlan&, EnvironmentReport&&, FrameStats::Totals*, render::Profiler*);

    template <class Policy>
    bool run(render::Renderer<1, Packet>& active, History& history, unsigned target, unsigned w,
             unsigned h, const render::ViewInput& input, const Lighting& given, const Effects& effects,
             Policy&& policy, const render::Bend* bend, FrameStats::Totals* stats,
             FieldFrame field = {}) {
        const render::Zone zone(target == UINT32_MAX ? render::ProfileName("Draw") : render::ProfileName("Draw a render target"));
        auto* const profiler = render::Profiler::active();
        FrameStats::Totals counted;
        if (profiler && !stats)
            stats = &counted;
        ViewRequest view{active, history, target, {w, h}, input, given, effects, bend, field};
        EnvironmentReport report;
        const auto plan = prepareView(view, report);
        if (!plan)
            return false;
        {
            // Only draw selection depends on the caller's policy. Keep it
            // borrowed and prevent its callbacks from replacing this view.
            const Preparing guard(preparing);
            const render::Zone choosing("Choose what to draw");
            active.prepare(view.input, {plan->sun}, std::forward<Policy>(policy));
        }
        return submitView(view, *plan, std::move(report), stats, profiler);
    }

    void chargeViewStorage(RasterStorage& storage) const noexcept;
    void reportTemporal(TemporalState& state) const noexcept;
    passes::Submission encodeView(const Packet& packet, const Lighting& light, const Effects& effects,
                                  unsigned slot, FrameStats::Totals* stats);
    bool submit(const Packet& packet, const Lighting& light, const Effects& effects, FrameStats::Totals* stats,
                EnvironmentReport&& report);
};
} // namespace raysynapse::gpu
