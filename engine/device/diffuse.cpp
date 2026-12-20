// SPDX-License-Identifier: MIT
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::gpu {
namespace {
using glm::vec3;
using glm::vec4;
using Word = std::uint32_t;
// The immutable part of the list is uploaded every draw. Only compute writes
// the cells and visibility links after it. See shaders/diffuse-grid.slang.
constexpr unsigned header = 32, stride = 32, maxDraws = 64, maxCells = 16384;

// An ellipsoid uses a continuous cubical parameterization. Require both the
// positions and the face normals to agree before replacing a solid box.
bool rounded(const render::Scene& scene, const render::Draw& draw, vec3 middle, vec3 halfSize) {
    if (draw.indexCount < 96 || glm::any(glm::lessThan(halfSize, vec3(.0001f))))
        return false;
    for (unsigned i = 0; i < 24; ++i) {
        const auto at = draw.firstIndex + i * (draw.indexCount / 24);
        if (at >= scene.indices.size() || scene.indices[at] >= scene.vertices.size())
            return false;
        const auto& v = scene.vertices[scene.indices[at]];
        const auto radius = (v.position - middle) / halfSize;
        if (std::abs(glm::dot(radius, radius) - 1) > .04f || glm::dot(radius, v.normal) < .85f)
            return false;
    }
    return true;
}
} // namespace

void Pipeline::prepareDiffuse(Packet& packet, const Lighting& lighting, const Effects& effects) {
    const auto& scene = renderer.source();
    if (scene.draws.size() > maxDraws)
        throw std::invalid_argument("Effects::diffuseLight needs at most 64 draws including hidden slots. "
                                    "Split the scene into smaller levels or disable diffuseLight");
    const auto count = unsigned(scene.draws.size());
    const bool low = effects.diffuseLight == DiffuseLight::low;
    const unsigned samples = low ? 2 : effects.diffuseSamples;
    auto& words = diffuseWords;
    words.assign(packet.lightWords.begin(), packet.lightWords.end());
    const auto start = unsigned(words.size());
    const auto tiles = start + header + count * stride;
    words.resize(tiles, 0);
    const auto put = [&](unsigned at, vec4 v) {
        const auto value = std::bit_cast<std::array<Word, 4>>(v);
        std::copy(value.begin(), value.end(), words.begin() + at);
    };
    words[start] = count;
    words[start + 2] = samples;
    words[start + 4] = tiles;
    words[start + 7] = unsigned(std::min<size_t>(4, sources.size()));
    // Include all inputs to the solve, but no camera or jitter, in the reuse key.
    put(start + 16, {lighting.direction, 0});
    put(start + 20, {lighting.radiance, 0});
    put(start + 24, {lighting.pointPosition, 0});
    put(start + 28, {lighting.pointIntensity, 0});
    words[start + 8] = unsigned(effects.diffuseLight);
    std::array<vec3, maxDraws> sizes{};
    std::array<bool, maxDraws> round{};
    unsigned emitters = 0;
    for (unsigned id = 0; id < count; ++id) {
        if (!packet.masks[id])
            continue;
        const auto at = start + header + stride * id;
        const auto& draw = scene.draws[id];
        const auto& instance = packet.instances[id];
        const auto middle = (draw.maximum + draw.minimum) * .5f;
        const auto halfSize = (draw.maximum - draw.minimum) * .5f;
        const auto center = vec3(instance.world * vec4(middle, 1));
        if (!glm::all(glm::lessThanEqual(glm::abs(center), vec3(1.e6f))))
            throw std::invalid_argument("Effects::diffuseLight needs finite draw centres within 1000 km");
        std::array<vec3, 3> axes;
        for (unsigned k = 0; k < 3; ++k) {
            const auto v = vec3(instance.world[k]);
            const auto scale = glm::length(v);
            const auto extent = halfSize[k] * scale;
            if (!(scale > 0 && extent >= 0 && extent <= 1.e6f && std::isfinite(scale)))
                throw std::invalid_argument("Effects::diffuseLight needs finite, non-singular draw bounds");
            sizes[id][k] = std::max(.0001f, extent);
            axes[k] = v / scale;
            put(at + 4 + k * 4, {axes[k], sizes[id][k]});
        }
        const bool curved = round[id] = rounded(scene, draw, middle, halfSize);
        const auto kind = packet.masks[id] & 1 ? (curved ? 2.f : 1.f) : 3.f;
        put(at, {center, kind});
        put(at + 16, {glm::clamp(vec3(instance.base), 0.f, 1.f) *
                          (instance.detail.w > 0 ? 0.f : 1.f - glm::clamp(instance.surface.y, 0.f, 1.f)), 0});
        const auto emission = vec3(instance.emissive);
        if (glm::any(glm::greaterThan(emission, vec3(0))) && emitters < 4) {
            unsigned k = 0;
            if (sizes[id].y < sizes[id][k]) k = 1;
            if (sizes[id].z < sizes[id][k]) k = 2;
            // Flat emitters radiate on the authored side. Approximate a
            // volumetric emitter by a two-sided rectangle on its broad face.
            float side = 0;
            if (halfSize[k] == 0 && draw.indexCount && draw.firstIndex < scene.indices.size()) {
                const auto vertex = scene.indices[draw.firstIndex];
                if (vertex < scene.vertices.size())
                    side = scene.vertices[vertex].normal[k] < 0 ? -1.f : 1.f;
            }
            put(at + 20, {glm::clamp(emission, 0.f, 1.e12f), side});
            words[at + 19] = k;
            words[start + 12 + emitters++] = id;
        }
    }
    words[start + 3] = emitters;
    // Resolution follows physical length. Scale all faces together until
    // both the cell cap and the shared local-light storage contract fit.
    const auto room = render::lights::MAX_BYTES / 4;
    const auto perCell = 16 + 2 * samples;
    const auto cap = std::min(maxCells, unsigned((room - std::min(room, tiles)) / (perCell * 16 + 1)) * 16);
    unsigned cells = 0;
    for (float density = low ? 2.f : 5.f;; density *= .8f) {
        cells = 0;
        for (unsigned id = 0; id < count; ++id) {
            if (!packet.masks[id])
                continue;
            const auto at = start + header + stride * id;
            const auto edge = [&](unsigned k) {
                // Resolve the normal variation on curved faces, even on small objects.
                const float length = std::max(sizes[id][k % 3], round[id] ? 1.25f : 0.f);
                return 4 * unsigned(std::clamp(std::round(length * density * .5f), 1.f, 16.f));
            };
            for (unsigned face = 0; face < 6; ++face) {
                const unsigned w = edge(face / 2 + 1), h = edge(face / 2 + 2);
                words[at + 24 + face] = cells | (w << 16) | (h << 24);
                cells += w * h;
                if (cells > cap)
                    break;
            }
            if (cells > cap)
                break;
        }
        if (cells <= cap)
            break;
        if (density < 1.e-6f)
            throw std::length_error("Effects::diffuseLight and light grid exceed 4 MiB. Increase lights::Options::tileSize");
    }
    if (!cells)
        return;
    words[start + 1] = cells;
    words[start + 5] = tiles + cells / 16;
    words[start + 6] = words[start + 5] + cells * 16;
    for (unsigned id = 0; id < count; ++id) {
        if (!packet.masks[id])
            continue;
        const auto at = start + header + stride * id;
        for (unsigned face = 0; face < 6; ++face) {
            const auto info = words[at + 24 + face];
            words.insert(words.end(), ((info >> 16) & 255) * (info >> 24) / 16, id * 6 + face);
        }
    }
    packet.diffuseOffset = start;
    packet.diffuseCells = cells;
    const auto tail = std::min(count, scene.deform.firstDraw);
    const bool posed = std::any_of(packet.masks.begin() + tail, packet.masks.end(), [](auto mask) { return mask != 0; });
    packet.diffuseReuse = !posed && words == lastDiffuse;
    packet.lightWords = words;
    packet.diffuseStorage = (words.size() - start + cells * perCell) * 4;
}
} // namespace engine::gpu
