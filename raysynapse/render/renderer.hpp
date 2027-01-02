#pragma once
#include "profile.hpp"

#include "draw-queue.hpp"
#include "frame.hpp"
#include "lights.hpp"
#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstring>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <stdexcept>
#include <utility>

namespace raysynapse::render {
// World metres that cover a move of m.displacement mesh units under `world`: the displacement
// times an upper bound of the transform's largest stretch, sqrt of the largest row sum of
// |W^T W|. It is exact for rotations with axis scales. Throws naming the material when the
// result is not finite.
[[nodiscard]] inline float displacementPadding(const Material& m, const glm::mat4& world) {
    if (m.displacement == 0)
        return 0;
    const glm::mat3 w(world);
    const glm::mat3 g = glm::transpose(w) * w;
    float stretch = 0;
    for (int r = 0; r < 3; ++r)
        stretch = std::max(stretch, std::abs(g[0][r]) + std::abs(g[1][r]) + std::abs(g[2][r]));
    const float padding = m.displacement * std::sqrt(stretch);
    if (!std::isfinite(padding))
        throw std::invalid_argument("Material::displacement of " + m.name + " is not finite in world space");
    return padding;
}

// Number of outline styles that DrawStyle::outline can select.
constexpr std::uint32_t OUTLINES = 7;

struct DrawStyle {
    glm::vec4 base;
    glm::vec3 emissive;
    glm::vec4 detail{};
    bool visible = true, castsShadow = true, indirect = true;
    // Metres added to the draw's world bounds. Starts as Material::displacement times the
    // largest stretch of the draw's world transform (see displacementPadding). Add to it.
    float padding = 0;
    // Restrict only the direct ShadowView queues. A clipped background can
    // receive projected shadows while remaining a caster in local pages and rays.
    bool castsShadowMap = true;
    // Whether the surface receives screen-space reflections with Effects::reflections. Disable it for rough
    // surfaces with a host shader to reduce cost. Environment reflections, occlusion and its appearance in other
    // reflections are not affected.
    bool reflects = true;
    // Whether the surface participates in gpu::Effects::diffuseLight. If disabled, the draw still receives the
    // indirect light but does not occlude, reflect or emit it, and casts no traced contact shadow. Other shadows
    // and its emission are not affected. Useful for many small objects, because participating draws are limited by
    // gpu::Quality::diffuseDraws.
    bool bounces = true;
    // Light layers as a bit mask, 16 layers. A lamp or the sun affects the draw only if their masks share a bit. A
    // character in layers 1 and 2 receives the scene lights and an additional lamp of layer 2 that does not affect
    // the rest of the scene. See lights::Light::layers.
    std::uint32_t layers = 1;
    // Outline that is also visible through occluders. 1 to 7 selects an entry of gpu::Effects::outlines, zero
    // disables it. Draws with the same value share one outline.
    std::uint32_t outline = 0;
    // Cut open where it occludes one of gpu::Effects::cutaways, for example a roof above a character. Shadows and
    // reflections are not affected.
    bool cutaway = false;
    // Whether gpu::Effects::weather makes the surface wet or covers it with snow. Disable it for interiors and
    // water. See docs/rain-and-snow.md.
    bool weathers = true;
    // Marks a draw that moves or deforms in an otherwise static scene. With Quality::movingShadows its shadow is
    // updated without redrawing the static casters. Skinned draws and draws with a vertex-animating shader are
    // detected automatically. Keep it set while the object rests, because each change invalidates the cached
    // shadows around it.
    bool moves = false;
    // Effective blend. Starts as Material::blend. Setting it routes an opaque
    // material through the transparent queue. A derived packet's classify
    // receives the original material plus this style, so it must read
    // style.blend, not Material::blend. Clear castsShadow as well when fading a caster.
    bool blend = false;
    // Multiplies the material alpha cutoff for this instance only, written to
    // Instance::surface.w. Scale it by the same factor as base.a so a faded
    // cutout keeps its authored mask. [0, 1]. The material is never changed.
    float cutoffScale = 1;
    // Starts as Material::parameters. Read only by a host shader.
    glm::vec4 parameters{0};
    // Alternative triangle range of the scene, for example a simplified version. Must stay within the bounds of
    // the draw. Zero indexCount uses the range of the draw. Wireframe, bounce light and rays keep the original
    // range. Rays of an animated draw use `levels`.
    std::uint32_t firstIndex = 0, indexCount = 0;
    // Simplified versions of the draw in order of decreasing detail, with the same vertices. Each shadow page uses
    // the simplest version with an error of at most levelError shadow texels, independent of the camera view.
    // Ray-traced shadows of an animated draw use the simplest version with a projected error of at most levelError
    // pixels on the caster and in its shadow. levelShift is added to each firstIndex. The list must stay valid
    // until the frame is drawn.
    std::span<const MeshLevel> levels{};
    std::uint32_t levelShift = 0;
    float levelError = 0;
    // Mesh in Scene::clusters that replaces these triangles with Quality::virtualGeometry, and its maximum error
    // in pixels. Shadow pages use levelError, or one texel. The triangles above are the fallback.
    std::uint32_t clusters = clusters::NONE;
    float clusterError = 1;
    // For a skinned cluster mesh: skinning matrices from the bind pose to the current pose. They must match the
    // pose of the triangles above and stay valid until the frame is drawn. The pipeline keeps the previous ones
    // for motion vectors. Without them the triangles are drawn.
    std::span<const glm::mat4> joints{};
    // Reason why the draw does not use the clusters of its model, for example shape keys. Reported in
    // gpu::GeometryState::reason.
    const char* unclustered = nullptr;
    // Baked light at the position of this instance or moving object, with Quality::bakedLight. Sky and lamp
    // visibility multiply the vertex values, and the bounce is added to theirs in proportion to the sky
    // visibility. Materials with active lobes use the vertex values only.
    BakedLight baked{};
    // Dominant direction of the baked light. Zero is uniform. bakeSides() computes both.
    BakedLean bakedLean{};
};

// Derive from this policy to override only what the host needs. These calls
// are resolved at compile time. The default renders the scene as authored.
// A policy may also define
//   std::uint64_t history(const Scene&, unsigned id) const;
// Each renderer remembers the last value per draw. A changed value restarts
// that draw's motion history (Instance::previous = world) for one frame,
// leaving other draws untouched. Return 0 for no event and a value never
// reused for a new one, also across policy sources sharing a renderer.
// Policies without it skip the per-draw comparison. Every renderer still
// stores 8 bytes per draw for these values.
// A policy may also define
//   bool excludeDraw(unsigned id) const;
// Return true only for draws that never contribute to any pass in this view
// (including shadows, reflections, indirect light, outlines and secondary
// views). Excluded draws skip material preparation, world, history, configure,
// matrix inversion, classification and queue submission, clear stale per-draw
// packet state and disable stationary surface reuse. When an excluded draw
// re-enters it rebuilds its transform and normal matrix, resets motion history
// and runs ordinary validation and classification. Policies without it
// preserve existing behavior with no per-draw check.
struct ScenePolicy {
    void begin(const FrameView&, const Frustum&) const {}
    const glm::mat4& world(const Scene& scene, unsigned id) const {
        return scene.nodes[scene.draws[id].node].world;
    }
    void configure(unsigned, const Material&, DrawStyle&) const {}
};

namespace detail {
// Packs per-draw flags next to the emission. The magnitude holds the light layers, and a negative sign disables
// screen-space reflections. An empty layer mask is stored as 0.5 to preserve the sign. The three bits above the
// layers mark cutaway draws, deforming draws and draws that ignore weather. The next two hold Material::wetting. The
// magnitude must stay below 2^23, where a float still holds the 0.5.
[[nodiscard]] inline float packLayers(std::uint32_t layers, bool reflects, bool cutaway = false, bool bends = false,
                                      bool weathers = true, Wetting wetting = Wetting::automatic) {
    const float size = (layers ? float(layers) : .5f) + (cutaway ? float(lights::LAYERS + 1) : 0.f) +
                       (bends ? 2 * float(lights::LAYERS + 1) : 0.f) + (weathers ? 0.f : 4 * float(lights::LAYERS + 1)) +
                       8 * float(lights::LAYERS + 1) * float(std::uint32_t(wetting) & 3);
    return reflects ? size : -size;
}
[[nodiscard]] inline bool packedCutaway(float word) { return std::uint32_t(std::abs(word)) & (lights::LAYERS + 1); }
[[nodiscard]] inline bool packedBends(float word) { return std::uint32_t(std::abs(word)) & (2 * (lights::LAYERS + 1)); }
[[nodiscard]] inline bool packedWeathers(float word) { return !(std::uint32_t(std::abs(word)) & (4 * (lights::LAYERS + 1))); }
[[nodiscard]] inline Wetting packedWetting(float word) {
    return Wetting(std::uint32_t(std::abs(word)) / (8 * (lights::LAYERS + 1)) & 3);
}

inline void validate(const ViewInput& input) {
    if (!input.width || !input.height || !input.period || !(input.jitterScale > 0 && input.jitterScale <= 1) ||
        !std::isfinite(input.time) || !input.camera.valid())
        throw std::invalid_argument("Invalid render view");
}

// Change of a view between two frames.
struct ViewStep {
    glm::vec3 travel{0};
    glm::quat turn{1, 0, 0, 0}; // Rotation including roll.
    float zoom = 0;             // fovY in radians, or the relative change of an orthographic height.
    float seconds = 0;
    bool open = false; // The host declared a cut, so the speed of the following frame is unknown.
};

[[nodiscard]] inline glm::quat orientation(const Perspective& c) {
    const auto side = glm::normalize(glm::cross(c.forward, c.up));
    return glm::normalize(glm::quat_cast(glm::mat3(side, glm::cross(side, c.forward), -c.forward)));
}

[[nodiscard]] inline ViewStep viewStep(const ViewInput& in, const ViewInput& last) {
    const auto &c = in.camera, &prev = last.camera;
    const float zoom = c.orthographic() != prev.orthographic() ? 0
                       : c.orthographic() ? (c.orthoHeight - prev.orthoHeight) / prev.orthoHeight
                                          : c.fovY - prev.fovY;
    return {c.eye - prev.eye, orientation(c) * glm::conjugate(orientation(prev)), zoom, in.time - last.time};
}

// Whether this step matches the last one, scaled by the elapsed time or unscaled.
[[nodiscard]] inline bool explains(const ViewStep& last, const ViewStep& now, const CutPolicy& cuts) {
    const float ratio =
        now.seconds > 0 && last.seconds > 0 ? std::min(now.seconds / last.seconds, 16.f) : 1.f;
    const float angle = glm::angle(last.turn) > glm::pi<float>() ? glm::angle(last.turn) - glm::two_pi<float>()
                                                                 : glm::angle(last.turn);
    float travel = std::numeric_limits<float>::infinity(), zoom = travel, cosine = -1;
    for (const float pace : {1.f, ratio}) {
        travel = std::min(travel, glm::length(now.travel - pace * last.travel));
        zoom = std::min(zoom, std::abs(now.zoom - pace * last.zoom));
        const float w = glm::dot(now.turn, glm::angleAxis(pace * angle, glm::axis(last.turn)));
        cosine = std::max(cosine, 2 * w * w - 1);
    }
    return travel <= cuts.translation && zoom <= cuts.verticalFov && cosine >= cuts.directionCosine;
}

// The last step and the distinct one before it. Handles alternating steps, for example a fixed 60 Hz simulation on
// a faster display, and a resumed motion after a cut.
struct ViewPace {
    static constexpr unsigned memory = 8; // Frames until the older step is discarded.
    ViewStep last{}, other{};
    unsigned held = 0;
};

// A cut is a movement that recent frames do not explain. Standing still, high speed and long frames are not cuts.
[[nodiscard]] inline bool jumped(ViewPace& pace, const ViewStep& now, const CutPolicy& cuts) {
    if (pace.last.open) {
        pace = {now, now};
        return false;
    }
    const bool steady = explains(pace.last, now, cuts);
    const bool known = steady || explains({}, now, cuts) || explains(pace.other, now, cuts);
    if (!steady) {
        pace.other = pace.last;
        pace.held = 0;
    } else if (++pace.held > ViewPace::memory) {
        pace.other = now;
    }
    pace.last = now;
    return !known;
}

inline void advance(FrameView& out, ViewPace& pace, const ViewInput& in, const ViewInput& last,
                    const CutPolicy& cuts, bool fresh) {
    const auto& c = in.camera;
    const auto& prev = last.camera;
    const bool progressive = in.sampling == Sampling::progressive;
    // A parallel lens ignores fovY. Its zoom is a fraction of the previous
    // height, compared only when both frames are parallel.
    const bool parallel = c.orthographic();
    const bool cut = in.cut || (in.shot && in.shot != last.shot);
    const bool jump = !fresh && jumped(pace, viewStep(in, last), cuts) && !in.shot;
    const bool lensMoved = parallel ? prev.orthoHeight != c.orthoHeight : prev.fovY != c.fovY;
    const bool reset =
        fresh || cut || last.width != in.width || last.height != in.height ||
        last.sampling != in.sampling || last.jitter != in.jitter || last.period != in.period ||
        last.jitterScale != in.jitterScale || last.sobol != in.sobol || last.movingPeriod != in.movingPeriod ||
        prev.aspect != c.aspect || prev.nearClip != c.nearClip || prev.farClip != c.farClip ||
        prev.orthographic() != parallel || jump ||
        (progressive && (out.eyeTime != glm::vec4(c.eye, in.time) || prev.forward != c.forward ||
                         prev.up != c.up || lensMoved));
    if (cut || fresh)
        pace = {.last = {.open = cut}};
    out.sampling = in.sampling;
    out.reset = reset;
    if (reset)
        out.sample = 0;
    if (in.sampling != Sampling::single)
        ++out.sample;
    // Keep the first sample identical to a cold view. After an in-place
    // cut, cover the full footprint for one cycle before resuming the
    // shorter moving pattern. Re-entering it does not reset history.
    out.recovering = in.sampling == Sampling::temporal && in.jitter && in.sobol && in.movingPeriod &&
                     (reset ? !fresh && cut : out.recovering && out.sample <= in.movingPeriod);
    const auto w = float(in.width), h = float(in.height);
    auto proj = c.projection();
    if (progressive || (in.sampling == Sampling::temporal && in.jitter)) {
        // Change only the next sample. The saved projection and jitter
        // delta still refer to the sample actually used by the last view.
        const bool moving = in.movingPeriod &&
                            (reset || (!out.recovering && (prev.eye != c.eye || prev.forward != c.forward || prev.up != c.up || lensMoved)));
        const unsigned phase = (out.sample - 1) % (moving ? in.movingPeriod : in.period);
        const auto offset = progressive ? haltonJitter(out.sample)
                            : in.sobol && !moving ? sobolJitter(phase) * in.jitterScale
                                                  : haltonJitter(phase + 1) * in.jitterScale;
        if (parallel) {
            // Translation shifts every depth equally, matching the perspective image shift.
            proj[3][0] -= 2 * offset.x / w;
            proj[3][1] -= 2 * offset.y / h;
        } else {
            proj[2][0] += 2 * offset.x / w;
            proj[2][1] += 2 * offset.y / h;
        }
    }
    const auto jitter = parallel ? glm::vec2(.5f * proj[3][0], -.5f * proj[3][1])
                                 : glm::vec2(-.5f * proj[2][0], .5f * proj[2][1]);
    out.jitter = glm::vec4(jitter, reset ? glm::vec2(0) : jitter - glm::vec2(out.jitter));
    out.previousVP = out.viewProjection;
    out.viewProjection = proj * c.view();
    if (reset)
        out.previousVP = out.viewProjection;
    out.inverseVP = glm::inverse(out.viewProjection);
    out.screen = {w, h, 1 / w, 1 / h};
    out.previousTime = reset ? in.time : out.eyeTime.w;
    out.eyeTime = {c.eye, in.time};
}
} // namespace detail

// Parent-first nodes from `firstNode` on, and every draw inside the scene's arrays.
inline void checkTopology(const Scene& scene, size_t firstNode = 0) {
    for (size_t i = firstNode; i < scene.nodes.size(); ++i) {
        const int parent = scene.nodes[i].parent;
        if (parent < -1 || (parent >= 0 && static_cast<size_t>(parent) >= i))
            throw std::invalid_argument("Nodes must be parent first");
    }
    for (const auto& d : scene.draws)
        if (d.material >= scene.materials.size() || d.node >= scene.nodes.size() ||
            d.firstIndex > scene.indices.size() || d.indexCount > scene.indices.size() - d.firstIndex)
            throw std::invalid_argument("Invalid scene draw");
}

// One instance per view. The scene and its validated topology must outlive
// the renderer. Output is borrowed until the next prepare on this instance.
template <size_t Layers = 0, class Packet = FramePacket<Layers>>
    requires std::derived_from<Packet, FramePacket<Layers>>
class Renderer {
    const Scene& scene;
    std::vector<float> depths;
    std::vector<bool> visible;
    std::vector<std::uint64_t> stamps; // Last policy history value per draw.
    // Low two bits describe the normal matrix (1: custom parameters,
    // 2: lobes). Bits 2..4 retain visibility and shadow participation
    // for packets that need to detect a change at a stationary camera.
    // The high bit (excludedBit) marks a draw excluded on the previous frame.
    static constexpr std::uint8_t excludedBit = 0x80;
    std::vector<std::uint8_t> hosted;
    std::vector<glm::uvec2> chosen; // First index and count last drawn. Zero for the range of the draw.
    // Per-frame cache of material-only values, keyed by `materialStamp` so live
    // material edits are always observed on the next prepare().
    struct MaterialPrep {
        std::uint32_t stamp = 0;
        std::uint32_t packedStamp = 0;
        glm::vec4 detail{};
        glm::vec4 surface{};
        lobes::Packed packed{};
        bool lobed = false;
    };
    std::vector<MaterialPrep> materialPrep;
    std::vector<unsigned> reborn;      // Appended or reused draws that start without motion.
    Packet packet{};
    ViewInput previous{};
    detail::ViewPace pace{};
    CutPolicy cuts;
    std::uint32_t materialStamp = 0;
    bool fresh = true;

    template <size_t... I> auto targets(std::index_sequence<I...>) {
        return std::array<ShadowTarget, Layers>{
            ShadowTarget{Frustum(packet.shadowVP[I]), packet.shadows[I], packet.refreshShadows[I]}...};
    }

  public:
    explicit Renderer(const Scene& source, size_t extraInstances = 0, CutPolicy policy = {})
        : scene(source), depths(source.draws.size()), visible(source.nodes.size()),
          stamps(source.draws.size()), hosted(source.draws.size()), chosen(source.draws.size()),
          materialPrep(source.materials.size()), cuts(policy) {
        const auto count = scene.draws.size();
        if (count > UINT32_MAX || extraInstances > UINT32_MAX - count)
            throw std::invalid_argument("Too many render instances");
        checkTopology(scene);
        packet.wireframe.resize(scene.materials.size());
        packet.instances.resize(count + extraInstances);
        packet.opaque.reserve(count);
        packet.transparent.reserve(count);
        for (auto& shadow : packet.shadows)
            shadow.reserve(count);
    }
    Renderer(Scene&&, size_t = 0, CutPolicy = {}) = delete;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    void reset() { fresh = true; }

    // After the caller appended nodes, draws or materials to the scene. Earlier draws keep
    // their history and appended draws start without motion. Trailing host instances are
    // not moved, so use this only with extraInstances == 0. `checked` says that checkTopology() has
    // passed the whole scene as it is now, so that several renderers need not repeat it.
    void grow(bool checked = false) {
        checkGrowth(checked);
        const auto count = scene.draws.size(), before = depths.size();
        reborn.reserve(reborn.size() + count - before);
        depths.resize(count);
        visible.resize(scene.nodes.size());
        stamps.resize(count);
        hosted.resize(count);
        chosen.resize(count);
        materialPrep.resize(scene.materials.size());
        packet.wireframe.resize(scene.materials.size());
        packet.instances.resize(count);
        packet.opaque.reserve(count);
        packet.transparent.reserve(count);
        for (auto& shadow : packet.shadows)
            shadow.reserve(count);
        for (size_t id = before; id < count; ++id)
            reborn.push_back(static_cast<unsigned>(id));
        compact();
    }
    // Throws what grow() would throw and changes nothing. Call it before committing other
    // state to the grown scene.
    void checkGrowth(bool checked = false) const {
        const auto count = scene.draws.size(), before = depths.size();
        if (count < before || scene.nodes.size() < visible.size() ||
            scene.materials.size() < packet.wireframe.size() || packet.instances.size() != before)
            throw std::invalid_argument("A scene can only grow under a renderer without trailing instances");
        if (count > UINT32_MAX)
            throw std::invalid_argument("Too many render instances");
        if (!checked)
            checkTopology(scene, visible.size());
    }
    // The draw uses another mesh from the next frame. Its motion history is reset.
    void restart(unsigned id) {
        if (id >= depths.size())
            throw std::out_of_range("Draw");
        reborn.push_back(id);
        compact();
    }

  private:
    // A view that is not prepared for a while keeps each restarted draw once.
    void compact() {
        if (reborn.size() <= depths.size() + 64)
            return;
        std::ranges::sort(reborn);
        const auto repeated = std::ranges::unique(reborn);
        reborn.erase(repeated.begin(), repeated.end());
    }

  public:
    // Hosts may initialize extension fields and trailing instances, without
    // changing the sizes or history of the renderer's own buffers.
    Packet& output() { return packet; }
    [[nodiscard]] const Scene& source() const noexcept { return scene; }

    template <class Policy = ScenePolicy>
    const Packet& prepare(const ViewInput& input, const std::array<ShadowView, Layers>& shadows = {},
                          Policy&& policy = Policy{}) {
        detail::validate(input);
        if (scene.nodes.size() != visible.size() || scene.draws.size() != depths.size() ||
            scene.materials.size() != packet.wireframe.size())
            throw std::invalid_argument("Rebuild renderer after scene topology changes");
        if constexpr (requires { packet.unchangedSurfaces; }) {
            if (fresh || !reborn.empty())
                packet.unchangedSurfaces = false;
        }
        // A reconstruction pass can keep an unchanged output grid when its first
        // samples were drawn at output size. Never ignore an arbitrary resize.
        const auto advance = [&](const ViewInput& last) { detail::advance(packet.view, pace, input, last, cuts, fresh); };
        if constexpr (requires { packet.resumeOutput; }) {
            if (!fresh && !input.cut && packet.resumeOutput == glm::uvec2(previous.width, previous.height) &&
                input.width < previous.width && input.height < previous.height) {
                auto aligned = previous;
                aligned.width = input.width;
                aligned.height = input.height;
                advance(aligned);
            } else {
                advance(previous);
            }
        } else {
            advance(previous);
        }
        fresh = true; // A failed host callback invalidates the partial frame.
        for (size_t i = 0; i < Layers; ++i) {
            packet.refreshShadows[i] = shadows[i].refresh;
            packet.shadowVP[i] = shadows[i].viewProjection;
        }
        bool anyWireframe = false;
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            scene.materials[i].checkDisplacement();
            const bool wire = scene.materials[i].wireframe;
            packet.wireframe[i] = wire;
            anyWireframe = anyWireframe || wire;
        }
        packet.gpuDriven = input.gpuDriven && !anyWireframe;
        render::Zone setupTrees("Update visibility");
        scene.updateVisibility(visible);
        const Frustum view(packet.view.viewProjection);
        policy.begin(packet.view, view);
        const auto shadowTargets = targets(std::make_index_sequence<Layers>{});
        DrawQueue queue(input.camera, view, depths, packet.opaque, packet.transparent, shadowTargets);
        const bool ordered = packet.gpuDriven || scene.instanceRuns || scene.preserveOpaqueOrder;
        if constexpr (requires { packet.retainBounds(queue, ordered); })
            packet.retainBounds(queue, ordered);
        packet.ranges.clear();
        packet.scatter.clear();
        if (++materialStamp == 0) {
            for (auto& entry : materialPrep) {
                entry.stamp = 0;
                entry.packedStamp = 0;
            }
            materialStamp = 1;
        }
        setupTrees.end();
        render::Zone classifyDraws("Classify draws");
        const glm::vec3 neutralBaked = detail::packBaked({}, {});
        for (unsigned id = 0; id < scene.draws.size(); ++id) {
            if constexpr (requires {
                              { policy.excludeDraw(id) } -> std::convertible_to<bool>;
                          }) {
                if (policy.excludeDraw(id)) {
                    hosted[id] = excludedBit;
                    stamps[id] = 0;
                    chosen[id] = {0, 0};
                    if constexpr (requires { packet.unchangedSurfaces; })
                        packet.unchangedSurfaces = false;
                    if constexpr (requires { packet.exclude(id); })
                        packet.exclude(id);
                    continue;
                }
            }
            const bool wasExcluded = (hosted[id] & excludedBit) != 0;
            const auto& d = scene.draws[id];
            const auto& m = scene.materials[d.material];
            auto& prep = materialPrep[d.material];
            if (prep.stamp != materialStamp) {
                prep.stamp = materialStamp;
                prep.lobed = m.shader < 0 && m.lobes.active();
                prep.detail = {0.f, 0.f, m.lobes.hair > 0 ? 0.f : std::max(0.f, m.coat), m.unlit ? 1.f : 0.f};
                if (m.lobes.anisotropy > 0) { // glTF direction times strength, read like the brush.
                    prep.detail.x = m.lobes.anisotropy * std::cos(m.lobes.anisotropyRotation);
                    prep.detail.y = m.lobes.anisotropy * std::sin(m.lobes.anisotropyRotation);
                }
                if (m.lobes.hair > 0) {
                    // Tangent across hair strands that run along v. The shader applies the anisotropy map. Without
                    // Quality::lobes this gives an anisotropic highlight across the strands.
                    prep.detail.x = .75f * std::cos(m.lobes.hairRotation);
                    prep.detail.y = -.75f * std::sin(m.lobes.hairRotation);
                }
                prep.surface = m.surfaceFactors();
            }
            const auto& world = policy.world(scene, id);
            auto& inst = packet.instances[id];
            bool restart = packet.view.reset || wasExcluded;
            if constexpr (requires {
                              { policy.history(scene, id) } -> std::convertible_to<std::uint64_t>;
                          }) {
                // Compare with this renderer's last value, so a view that
                // skipped frames still restarts a respawned draw once.
                const std::uint64_t stamp = policy.history(scene, id);
                if (stamp != stamps[id]) {
                    restart = true;
                    stamps[id] = stamp;
                }
            }
            if constexpr (requires { packet.unchangedSurfaces; }) {
                // Check before a camera phase reset copies the new transform
                // into both slots. A reset on its own says nothing about motion.
                if (packet.unchangedSurfaces && (wasExcluded || inst.world != world))
                    packet.unchangedSurfaces = false;
            }
            inst.previous = restart ? world : inst.world;
            // Static draws keep their normal matrix. The first frame, a cut,
            // re-entry from exclusion or any bit change (including a signed zero)
            // rebuilds the transform.
            const bool lobed = prep.lobed;
            const glm::vec3 lastBaked(inst.inverseTranspose[0][3], inst.inverseTranspose[1][3],
                                      inst.inverseTranspose[2][3]);
            if (packet.view.reset || wasExcluded || ((hosted[id] & 3) == 1 && m.shader < 0) ||
                ((hosted[id] & 3) == 2 && !lobed) || std::memcmp(&inst.world, &world, sizeof(world)) != 0) {
                inst.world = world;
                inst.inverseTranspose = glm::transpose(glm::inverse(world));
            }
            DrawStyle style{m.base, m.emissive, prep.detail};
            // With Quality::lobes a transmissive lobed surface casts no shadow when 1 - transmission
            // x (1 - metallic) is below 0.5 and a full one otherwise; without it a full one. See
            // lobes::shadowStrength.
            style.castsShadow = !m.blend;
            style.blend = m.blend;
            style.parameters = m.parameters;
            style.padding = displacementPadding(m, world);
            policy.configure(id, m, style);
            if constexpr (requires { packet.keepsLobes(m); }) {
                // A host shadow shader has no access to the lobes, so surfaces that cast no shadow because of their
                // transmission are excluded here.
                if (packet.keepsLobes(m) && lobes::shadowStrength(m.lobes.transmission, m.metallic) == 0)
                    style.castsShadow = false;
            }
            if (m.wireframe || packet.gpuDriven)
                style.indexCount = 0;
            if (style.indexCount) {
                if (style.indexCount % 3 || style.firstIndex > scene.indices.size() ||
                    style.indexCount > scene.indices.size() - style.firstIndex)
                    throw std::invalid_argument("DrawStyle triangles lie outside the scene");
                if (packet.ranges.empty())
                    packet.ranges.assign(scene.draws.begin(), scene.draws.end());
                packet.ranges[id].firstIndex = style.firstIndex;
                packet.ranges[id].indexCount = style.indexCount;
            } else {
                style.firstIndex = 0;
            }
            if constexpr (requires { packet.unchangedSurfaces; }) {
                if (chosen[id] != glm::uvec2(style.firstIndex, style.indexCount))
                    packet.unchangedSurfaces = false;
            }
            chosen[id] = {style.firstIndex, style.indexCount};
            const glm::vec3 baked = lobed ? glm::vec3(0)
                                    : (style.baked == BakedLight{} && style.bakedLean == BakedLean{})
                                        ? neutralBaked
                                        : detail::packBaked(style.baked, style.bakedLean);
            const bool enabled = visible[d.node] && style.visible;
            if (style.layers > lights::LAYERS)
                throw std::invalid_argument("DrawStyle::layers of " + m.name + " names a light layer above 16");
            if (style.outline > OUTLINES)
                throw std::invalid_argument("DrawStyle::outline of " + m.name + " must be 0 to 7");
            const auto emission = glm::vec4(style.emissive, detail::packLayers(style.layers, style.reflects, style.cutaway,
                                                                                  id >= scene.deform.firstDraw, style.weathers, m.wetting));
            auto surface = prep.surface;
            surface.w *= style.cutoffScale;
            // A negative value disables the alpha test and marks a blended surface for the reflection passes.
            if (style.blend && surface.w <= 0)
                surface.w = -1;
            std::uint8_t state = 0;
            if constexpr (requires { packet.unchangedSurfaces; }) {
                state = (enabled ? 4 : 0) | (style.castsShadow ? 8 : 0) | (style.castsShadowMap ? 16 : 0);
                if (packet.unchangedSurfaces &&
                    ((hosted[id] & ~3) != state || inst.base != style.base || inst.emissive != emission ||
                     inst.surface != surface || inst.detail != style.detail ||
                     (!lobed && lastBaked != baked)))
                    packet.unchangedSurfaces = false;
            }
            inst.base = style.base;
            inst.emissive = emission;
            inst.surface = surface;
            inst.detail = style.detail;
            // Normals are directions, so the stock programs do not read this column.
            hosted[id] = state | (m.shader >= 0 ? 1 : lobed ? 2 : 0);
            if (m.shader >= 0) {
                inst.inverseTranspose[3] = style.parameters;
            } else if (lobed) {
                if (prep.packedStamp != materialStamp) {
                    prep.packed = lobes::pack(m.lobes, lobes::scatterProfile(packet.scatter, m.lobes));
                    prep.packedStamp = materialStamp;
                }
                lobes::store(prep.packed, inst.inverseTranspose);
            }
            if (!lobed) {
                // The three words that lobes use otherwise. The last element tells the stock programs which layout
                // applies.
                for (int i = 0; i < 3; ++i)
                    inst.inverseTranspose[i][3] = baked[i];
                if (m.shader < 0)
                    inst.inverseTranspose[3][3] = 1;
            }
            // A packet that keeps per-draw history can also take the restart flag.
            if constexpr (requires { packet.classify(id, enabled, m, style, restart); })
                packet.classify(id, enabled, m, style, restart);
            else if constexpr (requires { packet.classify(id, enabled, m, style); })
                packet.classify(id, enabled, m, style);
            if (!enabled)
                continue;
            const auto mode = style.blend                          ? DrawMode::transparent
                              : packet.gpuDriven && style.indirect ? DrawMode::indirect
                                                                   : DrawMode::opaque;
            queue.submit(id, d, world, mode, style.castsShadow && style.castsShadowMap, style.padding);
        }
        classifyDraws.end();
        render::Zone finishLists("Finish draw lists");
        queue.finish(!ordered);
        for (const auto id : reborn) {
            if (hosted[id] & excludedBit)
                continue;
            packet.instances[id].previous = packet.instances[id].world;
            if constexpr (requires { packet.invalidateMotion(id); })
                packet.invalidateMotion(id);
        }
        reborn.clear();
        previous = input;
        fresh = false;
        return packet;
    }
};
} // namespace raysynapse::render
