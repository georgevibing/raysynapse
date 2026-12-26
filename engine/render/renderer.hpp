#pragma once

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

namespace engine::render {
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

// Looks that DrawStyle::outline can choose from.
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
    // Whether the surface shows reflections of the picture with Effects::reflections. A draw that never
    // needs them, such as rough ground with a host shader, costs less without. It keeps the light of
    // its surroundings, hides what is behind it and still shows in the reflections of others.
    bool reflects = true;
    // Whether the surface takes part in gpu::Effects::diffuseLight. Without it the draw receives that light like
    // any other, and neither stops, returns nor gives it. For what is small and many: a bolt, a sheet of paper, a
    // cable. It leaves its place among gpu::Quality::diffuseDraws to something that counts, and casts no traced
    // contact shadow. Its other shadows and its glow stay.
    bool bounces = true;
    // The light layers this draw is in, one bit each, 16 in all. A lamp or the sun lights it only where
    // its own layers share a bit. A hero in layers 1 and 2 takes the light of the world and that of a
    // lamp for layer 2, which leaves the floor alone. See lights::Light::layers.
    std::uint32_t layers = 1;
    // Draws a line around this draw, also where something hides it: 1 to 7 picks an entry of
    // gpu::Effects::outlines, zero leaves it alone. Draws of one number share one line.
    std::uint32_t outline = 0;
    // Opens where it hides one of gpu::Effects::cutaways from the camera, such as a roof above a hero. Its
    // shadow and its reflection stay whole. Keep it set: a change draws its shadows again.
    bool cutaway = false;
    // Rain wets it and snow lies on it where gpu::Effects::weather says so and nothing keeps them off. Clear it for
    // what the weather never reaches, such as somebody indoors, and for water. See docs/rain-and-snow.md.
    bool weathers = true;
    // This draw moves, turns or changes its shape while the rest of the place stands still. With
    // Quality::movingShadows its shadow is drawn again without the place around it. Skinned draws and
    // those whose shader moves their vertices count as moving without it. Leave it set while the draw
    // rests: each change of it draws the shadows around it again in full.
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
    // Draw these triangles of the scene in place of the draw's own, such as a simpler version. They must
    // stay inside its bounds. Zero indexCount keeps its own, and so do wireframes, bounce light and rays.
    std::uint32_t firstIndex = 0, indexCount = 0;
    // Simpler versions of these triangles for shadow pages, finest first. Each page draws the simplest
    // one whose error is at most levelError of its own texels, whatever the camera draws. levelShift is
    // added to each firstIndex. The list has to live until the frame is drawn.
    std::span<const MeshLevel> levels{};
    std::uint32_t levelShift = 0;
    float levelError = 0;
    // The mesh in Scene::clusters that a Pipeline with Quality::virtualGeometry draws in place of these
    // triangles, and the largest error it may show in pixels. Shadow pages use levelError, or a texel.
    // Without that setting, or where it cannot draw them, the triangles above draw.
    std::uint32_t clusters = clusters::NONE;
    float clusterError = 1;
    // For a mesh there that follows joints: a matrix for each, which takes the mesh as it was made to where the joint has
    // it in this frame. They have to be those that posed the triangles above, and live until the frame is drawn. A
    // Pipeline remembers them to know how the body moved. Without them the triangles draw.
    std::span<const glm::mat4> joints{};
    // Why a draw has no clusters although its model has some, for example that shape keys move it. For
    // gpu::GeometryState::reason.
    const char* unclustered = nullptr;
    // With Quality::bakedLight, the light at the place of this copy or moving object. Its sky
    // and lamp shares multiply those of the vertices, and its bounce adds to theirs where they
    // see the sky. A material with active lobes keeps its vertices' values alone.
    BakedLight baked{};
    // Which side that light comes from. Zero lights every side alike. bakeSides() works out both.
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
struct ScenePolicy {
    void begin(const FrameView&, const Frustum&) const {}
    const glm::mat4& world(const Scene& scene, unsigned id) const {
        return scene.nodes[scene.draws[id].node].world;
    }
    void configure(unsigned, const Material&, DrawStyle&) const {}
};

namespace detail {
// What the programs read beside a draw's emission. The size holds its light layers and a value below
// zero keeps out reflections of the picture. No layer at all is a half, so that the sign survives. The bit
// above the layers marks DrawStyle::cutaway, the next one a draw that changes its shape, such as a skinned body, and
// the third one a draw that rain and snow leave alone.
[[nodiscard]] inline float packLayers(std::uint32_t layers, bool reflects, bool cutaway = false, bool bends = false,
                                      bool weathers = true) {
    const float size = (layers ? float(layers) : .5f) + (cutaway ? float(lights::LAYERS + 1) : 0.f) +
                       (bends ? 2 * float(lights::LAYERS + 1) : 0.f) + (weathers ? 0.f : 4 * float(lights::LAYERS + 1));
    return reflects ? size : -size;
}
[[nodiscard]] inline bool packedCutaway(float word) { return std::uint32_t(std::abs(word)) & (lights::LAYERS + 1); }
[[nodiscard]] inline bool packedBends(float word) { return std::uint32_t(std::abs(word)) & (2 * (lights::LAYERS + 1)); }
[[nodiscard]] inline bool packedWeathers(float word) { return !(std::uint32_t(std::abs(word)) & (4 * (lights::LAYERS + 1))); }

inline void validate(const ViewInput& input) {
    if (!input.width || !input.height || !input.period || !(input.jitterScale > 0 && input.jitterScale <= 1) ||
        !std::isfinite(input.time) || !input.camera.valid())
        throw std::invalid_argument("Invalid render view");
}

// How a view moved from one frame to the next.
struct ViewStep {
    glm::vec3 travel{0};
    glm::quat turn{1, 0, 0, 0}; // The whole rotation, a roll included.
    float zoom = 0;             // fovY in radians, or the share of a parallel height.
    float seconds = 0;
    bool open = false; // The host declared a cut. It knows the pace of what follows, the renderer does not.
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

// Repeating the last step, over the time that passed or once more, comes close enough to this one.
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

// The last step and the different one before it. A car goes on after the camera beside it changed. A game
// that moves 60 times a second stands and steps by turns on a faster screen. Neither is a second jump.
struct ViewPace {
    static constexpr unsigned memory = 8; // Frames until only the last pace counts.
    ViewStep last{}, other{};
    unsigned held = 0;
};

// A jump is movement that the frames before do not explain. A view may always rest.
// So neither speed nor a slow frame is one.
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
    // 2: lobes). The other bits retain visibility and shadow participation
    // for packets that need to detect a change at a stationary camera.
    std::vector<std::uint8_t> hosted;
    std::vector<glm::uvec2> chosen; // First index and count of the triangles last drawn, zero for the draw's own.
    std::vector<unsigned> reborn;      // Appended or reused draws that start without motion.
    Packet packet{};
    ViewInput previous{};
    detail::ViewPace pace{};
    CutPolicy cuts;
    bool fresh = true;

    template <size_t... I> auto targets(std::index_sequence<I...>) {
        return std::array<ShadowTarget, Layers>{
            ShadowTarget{Frustum(packet.shadowVP[I]), packet.shadows[I], packet.refreshShadows[I]}...};
    }

  public:
    explicit Renderer(const Scene& source, size_t extraInstances = 0, CutPolicy policy = {})
        : scene(source), depths(source.draws.size()), visible(source.nodes.size()),
          stamps(source.draws.size()), hosted(source.draws.size()), chosen(source.draws.size()), cuts(policy) {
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
    // The draw shows another mesh from the next frame. It starts without motion.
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
        detail::advance(packet.view, pace, input, previous, cuts, fresh);
        fresh = true; // A failed host callback invalidates the partial frame.
        for (size_t i = 0; i < Layers; ++i) {
            packet.refreshShadows[i] = shadows[i].refresh;
            packet.shadowVP[i] = shadows[i].viewProjection;
        }
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            scene.materials[i].checkDisplacement();
            packet.wireframe[i] = scene.materials[i].wireframe;
        }
        packet.gpuDriven =
            input.gpuDriven && std::ranges::none_of(packet.wireframe, [](bool w) { return w; });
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
        for (unsigned id = 0; id < scene.draws.size(); ++id) {
            const auto& d = scene.draws[id];
            const auto& m = scene.materials[d.material];
            const auto& world = policy.world(scene, id);
            auto& inst = packet.instances[id];
            bool restart = packet.view.reset;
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
                if (packet.unchangedSurfaces && inst.world != world)
                    packet.unchangedSurfaces = false;
            }
            inst.previous = restart ? world : inst.world;
            // Static draws keep their normal matrix. The first frame, a cut or
            // any bit change (including a signed zero) rebuilds the transform.
            const bool lobed = m.shader < 0 && m.lobes.active();
            const glm::vec3 lastBaked(inst.inverseTranspose[0][3], inst.inverseTranspose[1][3],
                                      inst.inverseTranspose[2][3]);
            if (packet.view.reset || ((hosted[id] & 3) == 1 && m.shader < 0) || ((hosted[id] & 3) == 2 && !lobed) ||
                std::memcmp(&inst.world, &world, sizeof(world)) != 0) {
                inst.world = world;
                inst.inverseTranspose = glm::transpose(glm::inverse(world));
            }
            DrawStyle style{m.base, m.emissive};
            style.detail.z = m.lobes.hair > 0 ? 0.f : std::max(0.f, m.coat); // Hair has no coat.
            // With Quality::lobes a transmissive lobed surface casts no shadow when 1 - transmission
            // x (1 - metallic) is below 0.5 and a full one otherwise; without it a full one. See
            // lobes::shadowStrength.
            style.castsShadow = !m.blend;
            style.detail.w = m.unlit ? 1.f : 0.f;
            if (m.lobes.anisotropy > 0) // glTF direction times strength, read like the brush.
                style.detail = {m.lobes.anisotropy * std::cos(m.lobes.anisotropyRotation),
                                m.lobes.anisotropy * std::sin(m.lobes.anisotropyRotation), style.detail.z,
                                style.detail.w};
            if (m.lobes.hair > 0) {
                // The way across strands that run along v. Their map turns it in the shader. Without
                // Quality::lobes it is the brush of a highlight that runs round the head.
                style.detail.x = .75f * std::cos(m.lobes.hairRotation);
                style.detail.y = -.75f * std::sin(m.lobes.hairRotation);
            }
            style.blend = m.blend;
            style.parameters = m.parameters;
            style.padding = displacementPadding(m, world);
            policy.configure(id, m, style);
            if constexpr (requires { packet.keepsLobes(m); }) {
                // The shadow program of a host shader knows no lobes, so clear glass is left out here.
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
            const auto baked = detail::packBaked(style.baked, style.bakedLean);
            const bool enabled = visible[d.node] && style.visible;
            if (style.layers > lights::LAYERS)
                throw std::invalid_argument("DrawStyle::layers of " + m.name + " names a light layer above 16");
            if (style.outline > OUTLINES)
                throw std::invalid_argument("DrawStyle::outline of " + m.name + " must be 0 to 7");
            const auto emission = glm::vec4(style.emissive, detail::packLayers(style.layers, style.reflects, style.cutaway,
                                                                                  id >= scene.deform.firstDraw, style.weathers));
            auto surface = m.surfaceFactors();
            surface.w *= style.cutoffScale;
            // Below zero no sample is cut. It tells the reflection passes that the surface blends.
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
            // Normals are directions, so the stock programs never read this column.
            hosted[id] = state | (m.shader >= 0 ? 1 : lobed ? 2 : 0);
            if (m.shader >= 0)
                inst.inverseTranspose[3] = style.parameters;
            else if (lobed)
                lobes::store(lobes::pack(m.lobes, lobes::scatterProfile(packet.scatter, m.lobes)), inst.inverseTranspose);
            if (!lobed) {
                // The three words lobes use otherwise. The corner tells the stock programs which.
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
        queue.finish(!ordered);
        for (const auto id : reborn) {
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
} // namespace engine::render
