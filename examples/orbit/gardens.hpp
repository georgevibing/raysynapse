// SPDX-License-Identifier: MIT
// Anemones emerge from the sand as the tide passes each sector. Their crown
// folds below the seabed before the second bloom opens with a new petal mesh.
#pragma once

#include "reef.hpp"
#include <raysynapse/render/stream.hpp>

namespace tidal {
class Gardens {
    using Stream = raysynapse::render::MeshStream;
    using Geometry = raysynapse::render::Geometry;
    using Texture = raysynapse::render::Texture;
    using Material = raysynapse::render::Material;
    static constexpr unsigned sectors = 24, beds = sectors / 2;
    static constexpr unsigned pageTriangles = 144, mapLimit = 16 * 1024;
    static constexpr double secondBloom = 6.5;

    struct Bed {
        Stream::Handle mesh;
        bool open{};
    };
    Stream pages;
    int finish = -1;
    std::array<Bed, sectors> sites{};
    double clock{};
    std::uint64_t added{}, removed{}, replaced{}, published{}, mapUploads{}, retries{};
    std::uint64_t vertexBytes{}, textureBytes{};
    std::size_t peak{};
    unsigned peakLive{};

    // Each petal spans two sectors of a cupped profile. Form the tips before
    // calculating the normal and the tangent frame used by the game shader.
    static Geometry flower(unsigned petals, float width, float flare) {
        auto g =
            art::lathe({{0, .23f}, {.105f, .28f}, {.29f, .42f}, {.26f, .355f}, {.095f, .18f}, {.05f, -.04f}},
                       2 * petals, [](float y) {
                           return glm::mix(art::palette().deep, glm::vec3(1), glm::smoothstep(.02f, .36f, y));
                       });
        for (auto& vertex : g.vertices) {
            auto& p = vertex.position;
            const float edge = glm::smoothstep(.28f, .42f, p.y);
            const float wave = std::cos(vertex.uv.x * float(petals) * 2 * pi);
            const float factor = width * (1 + edge * wave * flare);
            p.x *= factor;
            p.z *= factor;
            p.y += edge * wave * .073f;
        }
        art::smooth(g);
        art::orthogonal(g);
        return g;
    }

    static Texture stripes(unsigned phase) {
        return art::paint("Petal stripes", 16, raysynapse::render::Format::srgb8, [&](float u, float v) {
            const float stria = .5f + .5f * std::cos((u * float(3 + phase % 5) + v * .5f) * 2 * pi);
            const float pearl = glm::smoothstep(.16f, .34f, v) * (1 - glm::smoothstep(.4f, .55f, v));
            return glm::vec4(.8f + .2f * pearl, .48f + .28f * stria + .24f * pearl, .73f + .27f * stria, 1);
        });
    }

    void grow(Bed& bed, unsigned variation, bool open, const glm::mat4& world) {
        art::Dice dice{0x85e1u + variation * 37u};
        const float width = dice(.78f, 1.14f);
        const auto shape = flower(4 + variation % 4, width, dice(.22f, .36f));
        const auto& c = art::palette();
        const auto tint = std::array{c.pink, c.turquoise, c.cream, c.orange}[variation % 4];
        const Material look{.name = "Tide garden",
                            .base = glm::vec4(tint, 1),
                            .emissive = .09f * tint,
                            .roughness = dice(.25f, .48f),
                            .coat = .55f,
                            .shader = finish};
        if (pages.alive(bed.mesh)) {
            pages.replace(bed.mesh, shape);
            pages.material(bed.mesh, look);
            ++replaced;
        } else {
            bed.mesh = pages.add(shape, look, world);
            ++added;
        }
        pages.maps(bed.mesh, {.albedo = stripes(variation)});
        bed.open = open;
    }

  public:
    static constexpr std::size_t budget = 64 * 1024;
    // shader is the Material::shader of the petals, or -1 for the stock surface.
    explicit Gardens(raysynapse::render::Scene& scene, Stream::Prefix prefix = {}, int shader = -1)
        : pages(scene, {beds, pageTriangles, mapLimit}, prefix), finish(shader) {}
    void publishVertices(std::span<const raysynapse::render::Vertex> wings) { pages.publishVertices(wings); }
    auto policy(auto base) const { return pages.policy(std::move(base)); }

    // One resident half of the 24 sectors follows the current. Evictions
    // happen first, so a wrap never needs a thirteenth logical handle.
    template <class Device> void tick(float dt, bool stress, Device& device) {
        clock += double(dt) * (stress ? 4 : 1);
        const auto beat = static_cast<std::uint64_t>(clock);
        const auto offset = static_cast<unsigned>(beat % sectors);
        const auto phase = [&](unsigned i) { return (offset + i) % sectors; };
        for (unsigned i = 0; i < sectors; ++i) {
            auto& bed = sites[i];
            if (phase(i) >= beds && pages.alive(bed.mesh)) {
                pages.remove(bed.mesh);
                ++removed;
            }
        }
        for (unsigned i = 0; i < sectors; ++i) {
            if (phase(i) >= beds)
                continue;
            const double age = double(phase(i)) + (clock - double(beat));
            const bool open = age >= secondBloom;
            const float elapsed = float(open ? age - secondBloom : age);
            const float remaining = float((open ? beds : secondBloom) - age);
            const float size = glm::smoothstep(0.f, 1.2f, (std::min)(elapsed, remaining));
            const auto& reef = reefs[1 + i % 4];
            const float angle = 2 * pi * float(i / 4) / 6.f + .39f * float(i % 4);
            const auto p = reef.at + (reef.radius + .62f) * vec2(std::cos(angle), std::sin(angle));
            // The profile's highest point at rest is below every sand sample.
            const auto world =
                art::at({p.x, art::seabed - .26f + .22f * size, p.y}, glm::vec3(.09f + .91f * size));
            auto& bed = sites[i];
            if (!pages.alive(bed.mesh) || bed.open != open) {
                const auto lap = static_cast<unsigned>((beat + i) / sectors);
                grow(bed, i + lap * 17u + (open ? 7u : 0u), open, world);
            }
            pages.move(bed.mesh, world);
        }
        peakLive = (std::max)(pages.live(), peakLive);
        try {
            const auto update = pages.flush(budget, device);
            if (update.bytes > budget || update.required > budget)
                throw std::logic_error("Tide garden exceeded its frame budget");
            published += update.published;
            vertexBytes += update.vertexBytes;
            textureBytes += update.textureBytes;
            peak = (std::max)(peak, update.bytes);
            if (update.textureBytes)
                ++mapUploads;
        } catch (const std::length_error&) {
            // Previous submissions may still own the map allowance. Keep
            // drawing and return to the event loop before the next retry.
            ++retries;
        }
    }

    void report(auto number) const {
        number("streamLive", pages.live());
        number("streamCapacity", pages.capacity());
        number("streamPeakLive", peakLive);
        number("streamPending", pages.pending());
        number("streamAdds", added);
        number("streamRemoves", removed);
        number("streamReplacements", replaced);
        number("streamPublished", published);
        number("streamMapBatches", mapUploads);
        number("streamRetries", retries);
        number("streamVertexBytes", vertexBytes);
        number("streamTextureBytes", textureBytes);
        number("streamPeakBytes", peak);
        number("streamBudget", budget);
    }
};
} // namespace tidal
