#pragma once

#include "draw-queue.hpp"
#include "frame.hpp"
#include <concepts>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace engine::render {
struct DrawStyle {
    glm::vec4 base;
    glm::vec3 emissive;
    glm::vec4 detail{};
    bool visible = true, castsShadow = true, indirect = true;
    float padding = 0;
    // Restrict only the direct ShadowView queues. A clipped background can
    // receive projected shadows while remaining a caster in local pages and rays.
    bool castsShadowMap = true;
};

// Derive from this policy to override only what the host needs. These calls
// are resolved at compile time. The default renders the scene as authored.
struct ScenePolicy {
    void begin(const FrameView&, const Frustum&) const {}
    const glm::mat4& world(const Scene& scene, unsigned id) const {
        return scene.nodes[scene.draws[id].node].world;
    }
    void configure(unsigned, const Material&, DrawStyle&) const {}
};

namespace detail {
inline void validate(const ViewInput& input) {
    const auto& c = input.camera;
    const auto finite = [](glm::vec3 v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    const auto side = glm::cross(c.forward, c.up);
    if (!input.width || !input.height || !input.period || !std::isfinite(input.time) || !finite(c.eye) ||
        !finite(c.forward) || !finite(c.up) || !finite(side) || !(glm::dot(side, side) > 0) ||
        std::abs(glm::dot(c.forward, c.forward) - 1.f) > .001f ||
        !(c.fovY > 0 && c.fovY < std::numbers::pi_v<float> && c.aspect > 0 && std::isfinite(c.aspect) &&
          c.nearClip > 0 && c.farClip > c.nearClip && std::isfinite(c.farClip)))
        throw std::invalid_argument("Invalid render view");
}

inline void advance(FrameView& out, const ViewInput& in, const ViewInput& last, const CutPolicy& cuts,
                    bool fresh) {
    const auto& c = in.camera;
    const auto& prev = last.camera;
    const bool progressive = in.sampling == Sampling::progressive;
    const bool reset = fresh || in.cut || last.width != in.width || last.height != in.height ||
                       last.sampling != in.sampling || last.jitter != in.jitter || last.period != in.period ||
                       prev.up != c.up || prev.aspect != c.aspect || prev.nearClip != c.nearClip ||
                       prev.farClip != c.farClip || glm::length(c.eye - prev.eye) > cuts.translation ||
                       glm::dot(prev.forward, c.forward) < cuts.directionCosine ||
                       std::abs(prev.fovY - c.fovY) > cuts.verticalFov ||
                       (progressive && (out.eyeTime != glm::vec4(c.eye, in.time) ||
                                        prev.forward != c.forward || prev.fovY != c.fovY));
    out.sampling = in.sampling;
    out.reset = reset;
    if (reset)
        out.sample = 0;
    if (in.sampling != Sampling::single)
        ++out.sample;
    const auto w = float(in.width), h = float(in.height);
    auto proj = c.projection();
    if (progressive || (in.sampling == Sampling::temporal && in.jitter)) {
        const auto offset = haltonJitter(progressive ? out.sample : (out.sample - 1) % in.period + 1);
        proj[2][0] += 2 * offset.x / w;
        proj[2][1] += 2 * offset.y / h;
    }
    const auto jitter = glm::vec2(-.5f * proj[2][0], .5f * proj[2][1]);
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

// One instance per view. The scene and its validated topology must outlive
// the renderer. Output is borrowed until the next prepare on this instance.
template <size_t Layers = 0, class Packet = FramePacket<Layers>>
    requires std::derived_from<Packet, FramePacket<Layers>>
class Renderer {
    const Scene& scene;
    std::vector<float> depths;
    std::vector<bool> visible;
    Packet packet{};
    ViewInput previous{};
    CutPolicy cuts;
    bool fresh = true;

    template <size_t... I> auto targets(std::index_sequence<I...>) {
        return std::array<ShadowTarget, Layers>{
            ShadowTarget{Frustum(packet.shadowVP[I]), packet.shadows[I], packet.refreshShadows[I]}...};
    }

  public:
    explicit Renderer(const Scene& source, size_t extraInstances = 0, CutPolicy policy = {})
        : scene(source), depths(source.draws.size()), visible(source.nodes.size()), cuts(policy) {
        const auto count = scene.draws.size();
        if (count > UINT32_MAX || extraInstances > UINT32_MAX - count)
            throw std::invalid_argument("Too many render instances");
        for (size_t i = 0; i < scene.nodes.size(); ++i) {
            const int parent = scene.nodes[i].parent;
            if (parent < -1 || (parent >= 0 && static_cast<size_t>(parent) >= i))
                throw std::invalid_argument("Nodes must be parent first");
        }
        for (const auto& d : scene.draws)
            if (d.material >= scene.materials.size() || d.node >= scene.nodes.size() ||
                d.firstIndex > scene.indices.size() || d.indexCount > scene.indices.size() - d.firstIndex)
                throw std::invalid_argument("Invalid scene draw");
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

    // Hosts may initialize extension fields and trailing instances, without
    // changing the sizes or history of the renderer's own buffers.
    Packet& output() { return packet; }

    template <class Policy = ScenePolicy>
    const Packet& prepare(const ViewInput& input, const std::array<ShadowView, Layers>& shadows = {},
                          Policy&& policy = Policy{}) {
        detail::validate(input);
        if (scene.nodes.size() != visible.size() || scene.draws.size() != depths.size() ||
            scene.materials.size() != packet.wireframe.size())
            throw std::invalid_argument("Rebuild renderer after scene topology changes");
        detail::advance(packet.view, input, previous, cuts, fresh);
        fresh = true; // A failed host callback invalidates the partial frame.
        for (size_t i = 0; i < Layers; ++i) {
            packet.refreshShadows[i] = shadows[i].refresh;
            packet.shadowVP[i] = shadows[i].viewProjection;
        }
        for (size_t i = 0; i < scene.materials.size(); ++i)
            packet.wireframe[i] = scene.materials[i].wireframe;
        packet.gpuDriven =
            input.gpuDriven && std::ranges::none_of(packet.wireframe, [](bool w) { return w; });
        scene.updateVisibility(visible);
        const Frustum view(packet.view.viewProjection);
        policy.begin(packet.view, view);
        const auto shadowTargets = targets(std::make_index_sequence<Layers>{});
        DrawQueue queue(input.camera, view, depths, packet.opaque, packet.transparent, shadowTargets);
        for (unsigned id = 0; id < scene.draws.size(); ++id) {
            const auto& d = scene.draws[id];
            const auto& m = scene.materials[d.material];
            const auto& world = policy.world(scene, id);
            auto& inst = packet.instances[id];
            inst.previous = packet.view.reset ? world : inst.world;
            // Static draws keep their normal matrix. The first frame, a cut or
            // any bit change (including a signed zero) rebuilds the transform.
            if (packet.view.reset || std::memcmp(&inst.world, &world, sizeof(world)) != 0) {
                inst.world = world;
                inst.inverseTranspose = glm::transpose(glm::inverse(world));
            }
            DrawStyle style{m.base, m.emissive};
            style.detail.z = std::max(0.f, m.coat);
            style.castsShadow = !m.blend;
            style.detail.w = m.unlit ? 1.f : 0.f;
            policy.configure(id, m, style);
            inst.base = style.base;
            inst.emissive = glm::vec4(style.emissive, m.reflection);
            inst.surface = m.surfaceFactors();
            inst.detail = style.detail;
            // Keep instance history and ray-visible data current even offscreen.
            const bool enabled = visible[d.node] && style.visible;
            if constexpr (requires { packet.classify(id, enabled, m, style); })
                packet.classify(id, enabled, m, style);
            if (!enabled)
                continue;
            const auto mode = m.blend                              ? DrawMode::transparent
                              : packet.gpuDriven && style.indirect ? DrawMode::indirect
                                                                   : DrawMode::opaque;
            queue.submit(id, d, world, mode, style.castsShadow && style.castsShadowMap, style.padding);
        }
        queue.finish(!packet.gpuDriven && !scene.instanceRuns && !scene.preserveOpaqueOrder);
        previous = input;
        fresh = false;
        return packet;
    }
};
} // namespace engine::render
