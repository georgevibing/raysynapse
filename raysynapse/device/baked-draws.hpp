#pragma once
#include "../render/scene.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace raysynapse::gpu::detail {
// Determines which draws have non-neutral values in Scene::baked. Clusters store corners instead of scene vertices and
// cannot use these values, so a draw that has any is drawn from its triangles.
//
// Queried per frame for each draw with clusters. The result is cached per mesh, shared by its instances, and
// recomputed after an edit that touches the mesh.
class BakedDraws {
  public:
    // Call after the device has read the scene.
    void begin(const render::Scene& from) {
        const auto count = from.bakedCount();
        scene = &from;
        size = count;
        meshes.clear();
        draws.clear();
    }
    // True when any vertex of the draw has a non-neutral baked value.
    [[nodiscard]] bool operator()(unsigned id) {
        if (!size)
            return false;
        if (draws.size() < scene->draws.size())
            draws.resize(scene->draws.size(), UNKNOWN);
        auto& known = draws[id];
        if (known == UNKNOWN)
            known = look(scene->draws[id]) ? VALUES : NEUTRAL;
        return known == VALUES;
    }
    // Call after the scene was edited.
    void edited(const render::SceneEdit& change) {
        const auto next = scene->bakedCount();
        const auto old = std::exchange(size, next);
        for (const auto& r : change.draws)
            for (std::size_t id = r.first; id < std::min(draws.size(), std::size_t(r.first) + r.count); ++id)
                draws[id] = UNKNOWN;
        // Added and removed entries count as changed, whether or not the edit lists them.
        const Runs vertices(change.vertices), indices(change.indices);
        const auto less = std::min(old, size), more = std::max(old, size);
        bool any = false;
        for (auto mesh = meshes.begin(); mesh != meshes.end();) {
            auto& [first, count] = mesh->first;
            auto& known = mesh->second;
            if (indices.touch(first, count)) {
                mesh = meshes.erase(mesh), any = true;
                continue;
            }
            if (known.state != UNKNOWN && (vertices.touch(known.low, known.high - known.low + 1) || (less < more && known.low < more && known.high >= less)))
                known.state = UNKNOWN, any = true;
            ++mesh;
        }
        if (any)
            std::ranges::fill(draws, UNKNOWN);
    }

  private:
    enum State : std::uint8_t { UNKNOWN, NEUTRAL, VALUES };
    struct Mesh {
        std::uint32_t low = 0, high = 0; // Inclusive vertex range.
        State state = UNKNOWN;
    };
    // Edit ranges with their common bounds for early rejection.
    struct Runs {
        std::span<const render::SceneEdit::Range> all;
        std::uint64_t from = UINT64_MAX, to = 0;
        explicit Runs(std::span<const render::SceneEdit::Range> ranges) : all(ranges) {
            for (const auto& r : all)
                if (r.count)
                    from = std::min(from, std::uint64_t(r.first)), to = std::max(to, std::uint64_t(r.first) + r.count);
        }
        [[nodiscard]] bool touch(std::uint64_t first, std::uint64_t count) const {
            const auto end = first + count;
            return first < to && from < end && std::ranges::any_of(all, [&](const auto& r) { return r.first < end && first < std::uint64_t(r.first) + r.count; });
        }
    };
    [[nodiscard]] bool look(const render::Draw& draw) {
        if (!draw.indexCount)
            return false;
        const auto& indices = scene->indices;
        // The caller released the source data. Drawing triangles is always correct.
        if (scene->bakedCount() < size || draw.firstIndex > indices.size() || draw.indexCount > indices.size() - draw.firstIndex)
            return true;
        const auto [at, fresh] = meshes.try_emplace({draw.firstIndex, draw.indexCount});
        auto& mesh = at->second;
        if (fresh) {
            const auto [low, high] = std::ranges::minmax(std::span(indices).subspan(draw.firstIndex, draw.indexCount));
            mesh.low = low, mesh.high = high;
        }
        if (mesh.state == UNKNOWN) {
            const auto end = std::min(size, std::size_t(mesh.high) + 1), first = std::min(end, std::size_t(mesh.low));
            bool plain = true;
            if (!scene->packedBaked.empty()) {
                std::array<render::BakedLight, render::detail::packedBakedChunk> scratch;
                for (std::size_t pos = first; pos < end && plain;) {
                    const std::size_t chunk = std::min(end - pos, scratch.size());
                    const auto slice = std::span(scratch).first(chunk);
                    scene->packedBaked.read(pos, slice);
                    plain = std::ranges::all_of(slice, [](const auto& entry) { return entry == render::BakedLight{}; });
                    pos += chunk;
                }
            } else {
                plain = std::ranges::all_of(std::span(scene->baked).subspan(first, end - first),
                                            [](const auto& entry) { return entry == render::BakedLight{}; });
            }
            mesh.state = plain ? NEUTRAL : VALUES;
        }
        return mesh.state == VALUES;
    }

    const render::Scene* scene = nullptr;
    std::size_t size = 0; // Entries read by the device.
    std::map<std::pair<std::uint32_t, std::uint32_t>, Mesh> meshes; // Keyed by first index and index count.
    std::vector<State> draws;
};
} // namespace raysynapse::gpu::detail
