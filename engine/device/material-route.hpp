// SPDX-License-Identifier: MIT
#pragma once
#include "../render/scene.hpp"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace engine::gpu::detail {
// Which program draws a material. -1 is the stock one and a host shader has its index in Quality::shaders. With
// Quality::lobes, `stock` is the program of lobed stock materials, behind all of those. The host shaders of
// `hosts`, see lobedShaders, have one each for their lobed materials after it, in the same order.
struct LobeRoute {
    int stock = -1;
    std::span<const uint8_t> hosts;
    LobeRoute(int stockProgram = -1, std::span<const uint8_t> lobedHosts = {}) : stock(stockProgram), hosts(lobedHosts) {}
    // Whether the lobes of a material with this shader can draw at all.
    [[nodiscard]] bool keeps(int shader) const {
        return shader < 0 || (stock >= 0 && size_t(shader) < hosts.size() && hosts[size_t(shader)]);
    }
    [[nodiscard]] int program(const render::Material& m) const {
        return stock >= 0 && keeps(m.shader) && m.lobes.active() ? stock + 1 + m.shader : m.shader;
    }
    [[nodiscard]] bool lobed(int program) const { return stock >= 0 && program >= stock; }
    // The host shader behind a program, or -1.
    [[nodiscard]] int host(int program) const { return lobed(program) ? program - stock - 1 : program; }
};

inline bool transmissive(const render::Material& m, const LobeRoute& route = {}) {
    return m.lobes.transmission > 0 && route.keeps(m.shader);
}
inline bool anyTransmissive(std::span<const unsigned> ids, const render::Scene& scene, const LobeRoute& route = {}) {
    return std::ranges::any_of(ids, [&](unsigned id) { return transmissive(scene.materials[scene.draws.at(id).material], route); });
}
inline bool seesBehind(std::span<const uint8_t> seeing, int shader) {
    return shader >= 0 && size_t(shader) < seeing.size() && seeing[size_t(shader)];
}
// `seeing` is that of seeingShaders.
inline bool anySeeing(std::span<const unsigned> ids, const render::Scene& scene, std::span<const uint8_t> seeing) {
    return !seeing.empty() && std::ranges::any_of(ids, [&](unsigned id) {
        return seesBehind(seeing, scene.materials[scene.draws.at(id).material].shader);
    });
}

// Within a lobe run, emit the surfaces of the opaque pass and keep those of a later one, in their
// original order: the transmissive ones for after the scene-colour copy, and the scattering ones for
// the pass that keeps their light apart. Null keeps none.
template <class Emit>
void holdLobes(std::span<const unsigned> ids, const render::Scene& scene, std::vector<unsigned>* glass,
               std::vector<unsigned>* skin, Emit&& emit) {
    size_t first = 0;
    for (size_t i = 0; i < ids.size(); ++i) {
        const auto& lobes = scene.materials[scene.draws.at(ids[i]).material].lobes;
        auto* const later = lobes.transmission > 0 ? glass : lobes.scatter > 0 ? skin : nullptr;
        if (!later)
            continue;
        if (i > first)
            emit(ids.subspan(first, i - first));
        later->push_back(ids[i]);
        first = i + 1;
    }
    if (first < ids.size())
        emit(ids.subspan(first));
}

// Split the blended draws where a filtered emitter (filterEmissiveSphere) starts or ends. Its light is
// integrated over the pixel in every frame, so it must not enter the history of the surface behind it.
template <class Instance, class Emit>
void splitEmitters(std::span<const unsigned> ids, std::span<const Instance> instances, Emit&& emit) {
    size_t first = 0;
    for (size_t i = 1; i <= ids.size(); ++i) {
        const bool emitter = instances[ids[first]].detail.w == 2;
        if (i < ids.size() && (instances[ids[i]].detail.w == 2) == emitter)
            continue;
        emit(ids.subspan(first, i - first), emitter);
        first = i;
    }
}

// Split an ordered pass where the program changes. Instanced runs share a material, so a split never divides one.
// Emit receives the program of LobeRoute.
template <class Emit>
void splitShaders(std::span<const unsigned> ids, const render::Scene& scene, bool custom, const LobeRoute& route, Emit&& emit) {
    if (ids.empty())
        return;
    if (!custom) {
        emit(ids, -1);
        return;
    }
    const auto shader = [&](unsigned id) { return route.program(scene.materials.at(scene.draws.at(id).material)); };
    size_t first = 0;
    int active = shader(ids.front());
    for (size_t i = 1; i < ids.size(); ++i) {
        const int next = shader(ids[i]);
        if (next != active) {
            emit(ids.subspan(first, i - first), active);
            first = i;
            active = next;
        }
    }
    emit(ids.subspan(first), active);
}
template <class Emit>
void splitShaders(std::span<const unsigned> ids, const render::Scene& scene, bool custom, Emit&& emit) {
    splitShaders(ids, scene, custom, -1, std::forward<Emit>(emit));
}
// Within a lobe run, tell glass from the rest, in order. What stands behind glass shows through it, so
// glass never writes its depth first.
template <class Emit>
void splitGlass(std::span<const unsigned> ids, const render::Scene& scene, Emit&& emit) {
    const auto glass = [&](unsigned id) { return scene.materials.at(scene.draws.at(id).material).lobes.transmission > 0; };
    for (size_t first = 0, i = 0; first < ids.size(); first = i) {
        const bool clear = glass(ids[first]);
        while (i < ids.size() && glass(ids[i]) == clear)
            ++i;
        emit(ids.subspan(first, i - first), clear);
    }
}
// Choose from the resolved instances each frame. Preserve sorted draw IDs and
// split before the backend can batch consecutive draws by material alone.
template <class States, class Emit>
void splitCoverage(std::span<const unsigned> ids, const auto& masked,
                   const States& ordinary, const std::optional<States>& cutouts, Emit&& emit,
                   const std::type_identity_t<States>* integrated = nullptr,
                   const std::type_identity_t<States>* uncut = nullptr) {
    if (ids.empty())
        return;
    if (!cutouts && !integrated && !uncut) {
        emit(ids, ordinary);
        return;
    }
    // Alpha testing always retains its own pipeline, including legacy pixel-frequency masks.
    // uncut holds the states for draws without a cutoff, where the backend has its own for them.
    const auto& solid = integrated ? *integrated : uncut ? *uncut : ordinary;
    const auto& coverage = cutouts ? *cutouts : ordinary;
    size_t first = 0;
    bool active = masked(ids.front());
    for (size_t i = 1; i < ids.size(); ++i) {
        const bool next = masked(ids[i]);
        if (next != active) {
            emit(ids.subspan(first, i - first), active ? coverage : solid);
            first = i;
            active = next;
        }
    }
    emit(ids.subspan(first), active ? coverage : solid);
}

// Whether drawing the depth of solid surfaces before their colour costs less than it saves: their
// triangles go through twice, and in return no hidden pixel is shaded. The two were even at about
// one triangle a pixel on an RTX 4090 with D3D12.
// In the browser nothing tests depth before the program otherwise, so there it pays for longer.
inline bool depthPays(std::span<const unsigned> ids, std::span<const render::Draw> draws, size_t width, size_t height,
                      float perPixel = .75f) {
    size_t triangles = 0;
    for (const auto id : ids)
        triangles += draws[id].indexCount / 3;
    return float(triangles) < perPixel * float(width * height);
}

// The same choice for the reflection pass, whose short program costs less. On an RTX 4090 the depth first
// gained 0.5 ms of 11 where many surfaces with several textures overlap at one triangle a pixel, and lost
// up to 0.1 ms where they do not.
constexpr float SURFACE_PAYS = 2;

// What the reflection pass draws of the opaque surfaces. `ahead` marks those with a program for depth
// alone. Of these the ones that reflect nothing are `depth`, and the ones that can reflect are `behind`:
// they shade behind their own depth or write it while they shade. The rest goes `whole`, also what
// reflects nothing, because its program writes the depth that hides a mirror.
struct ReceiverDraws {
    std::vector<std::uint8_t> ahead; // By draw.
    std::vector<unsigned> whole, depth, behind;
    // `receivers` is in the order of `opaque`.
    void split(std::span<const unsigned> opaque, std::span<const unsigned> receivers) {
        whole.clear();
        depth.clear();
        behind.clear();
        auto next = receivers.begin();
        for (const auto id : opaque) {
            const bool receives = next != receivers.end() && *next == id;
            if (receives)
                ++next;
            (!ahead[id] ? whole : receives ? behind : depth).push_back(id);
        }
    }
};
} // namespace engine::gpu::detail
