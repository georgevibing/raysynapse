// SPDX-License-Identifier: MIT
#include "scene-data.hpp"

namespace raysynapse::gpu::passes::scene_data {
namespace {
bool covers(const render::Scene& scene, const stream::Edit& patch) {
    return std::ranges::any_of(patch.vertices, [&](auto r) { return !baked::allOpen(scene, r.first, r.count); });
}
// Whether the lamps already have one row per vertex. Until then one open value stands for all of them.
bool varies(const Held& held) { return held.bytes[Stream::lamps].used > sizeof(baked::Lamps); }

Each<std::uint64_t> sizes(const render::Scene& scene, const stream::Edit& patch, const Held& held, bool varying) {
    Each<std::uint64_t> out;
    out[Stream::vertices] = patch.vertexBytes;
    out[Stream::indices] = patch.indexBytes;
    if (held.light) {
        (void)scene.bakedCount(); // Throws if the scene has both kinds of baked light.
        out[Stream::light] = scene.vertices.size() * std::uint64_t(baked::stride(held.split));
        out[Stream::lamps] = !held.split ? 0 : varying ? scene.vertices.size() * sizeof(baked::Lamps) : sizeof(baked::Lamps);
    }
    return out;
}
} // namespace

Update::Update(const render::Scene& source, const render::SceneEdit& change, const Held& held, Beside beside)
    : patch(source, change, {std::size_t(held.bytes[Stream::vertices].used / sizeof(render::Vertex)),
                             std::size_t(held.bytes[Stream::indices].used / sizeof(std::uint32_t)), held.draws, held.materials, held.textures}),
      split(held.light && held.split), opens(split && !varies(held) && covers(source, patch)),
      varying(split && (opens || varies(held))), bytes(sizes(source, patch, held, varying)),
      staged(patch, held.light ? baked::stride(split) : 0, varying ? sizeof(baked::Lamps) : 0,
             opens ? std::min(bytes[Stream::lamps], beside.open) : 0, beside.numbers),
      scene(source) {
    for (const auto s : streams) {
        // Rows that start open were never stored individually, so there is nothing to copy into the larger buffer.
        const auto used = s == Stream::lamps && opens ? 0 : held.bytes[s].used;
        plans[s] = stream::growth(used, bytes[s], held.bytes[s].room);
    }
}

} // namespace raysynapse::gpu::passes::scene_data
