#pragma once

#include "scene.hpp"
#include "thin.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace raysynapse::render {
struct StaticRange {
    std::uint32_t firstNode, nodeCount;
    std::uint32_t firstDraw, drawCount;
    std::uint32_t firstVertex, vertexCount;
    std::uint32_t firstIndex, indexCount;
    std::uint32_t firstMaterial, materialCount;
    std::uint32_t firstTexture, textureCount;
};

namespace detail {
// Check size_t addition, the allocator's element limit and signed references
// before narrowing. Use the same combined limits as animated mesh imports.
template <class T>
inline std::uint32_t staticOffset(const std::vector<T>& dst, const std::vector<T>& src) {
    const auto limit = (std::min)(dst.max_size(), static_cast<std::size_t>(INT32_MAX));
    if (src.size() > limit || dst.size() > limit - src.size())
        throw std::invalid_argument("Static attachment would exceed scene limits");
    return static_cast<std::uint32_t>(dst.size());
}

template <class T>
inline void staticRange(const std::vector<T>& dst, const std::vector<T>& src, std::uint32_t& first,
                        std::uint32_t& count) {
    first = staticOffset(dst, src);
    count = static_cast<std::uint32_t>(src.size());
}

inline void staticWorld(const Node& node, int p, std::vector<glm::mat4>& worlds) {
    const auto m = p < 0 ? node.local : worlds[static_cast<std::size_t>(p)] * node.local;
    for (int i = 0; i < 4; ++i)
        if (glm::any(glm::isnan(m[i])) || glm::any(glm::isinf(m[i])) || m[i].w != (i == 3 ? 1.f : 0.f))
            throw std::invalid_argument("Invalid static transform");
    const auto det = glm::determinant(m);
    if (!std::isfinite(det) || det == 0.f)
        throw std::invalid_argument("Non-invertible static transform");
    worlds.push_back(m);
}

inline void checkStatic(const Scene& scene, int parent, std::vector<glm::mat4>& worlds) {
    if (scene.deform.firstDraw != UINT32_MAX || scene.deform.firstVertex != UINT32_MAX ||
        scene.deform.revision != 0)
        throw std::invalid_argument("Assemble static geometry before adding deformation ranges");

    validateThinFeatures(scene);
    const auto first = worlds.size();
    for (const auto& node : scene.nodes) {
        if (node.parent < -1 ||
            (node.parent >= 0 && first + static_cast<std::size_t>(node.parent) >= worlds.size()))
            throw std::invalid_argument("Static nodes must be parent first");
        const auto p = node.parent < 0 ? parent : static_cast<int>(first) + node.parent;
        staticWorld(node, p, worlds);
    }
    for (const auto& draw : scene.draws) {
        if (draw.node >= scene.nodes.size() || draw.material >= scene.materials.size() || !draw.indexCount ||
            draw.indexCount % 3 || draw.firstIndex > scene.indices.size() ||
            draw.indexCount > scene.indices.size() - draw.firstIndex)
            throw std::invalid_argument("Invalid static draw");
        if (!glm::all(glm::lessThanEqual(draw.minimum, draw.maximum)) || glm::any(glm::isinf(draw.minimum)) ||
            glm::any(glm::isinf(draw.maximum)))
            throw std::invalid_argument("Invalid static bounds");
    }
    for (auto index : scene.indices)
        if (index >= scene.vertices.size())
            throw std::invalid_argument("Invalid static vertex reference");
    for (const auto& material : scene.materials) {
        for (const auto map : {material.albedo, material.normal, material.orm})
            if (map >= 0 && static_cast<std::size_t>(map) >= scene.textures.size())
                throw std::invalid_argument("Invalid static texture reference");
        for (const auto map : material.lobes.maps())
            if (map >= 0 && static_cast<std::size_t>(map) >= scene.textures.size())
                throw std::invalid_argument("Invalid static texture reference");
    }
}
} // namespace detail

// Assemble at load time, before creating any rig, device, renderer or editor
// that borrows storage, or later for a gpu::Pipeline, which takes the returned
// ranges through Pipeline::edit. All roots attach to parent, or stay roots for -1.
inline StaticRange appendStatic(Scene& host, Scene&& attachment, int parent = -1) {
    if (&host == &attachment || parent < -1 ||
        (parent >= 0 && static_cast<std::size_t>(parent) >= host.nodes.size()))
        throw std::invalid_argument("Invalid static attachment or parent");
    (void)host.bakedCount();
    (void)attachment.bakedCount();
    if (!host.packedBaked.empty() || !attachment.packedBaked.empty())
        throw std::invalid_argument("Call Scene::expandBaked() before appendStatic on a scene with packedBaked");
    StaticRange r;
    detail::staticRange(host.nodes, attachment.nodes, r.firstNode, r.nodeCount);
    detail::staticRange(host.draws, attachment.draws, r.firstDraw, r.drawCount);
    detail::staticRange(host.vertices, attachment.vertices, r.firstVertex, r.vertexCount);
    detail::staticRange(host.indices, attachment.indices, r.firstIndex, r.indexCount);
    detail::staticRange(host.materials, attachment.materials, r.firstMaterial, r.materialCount);
    detail::staticRange(host.textures, attachment.textures, r.firstTexture, r.textureCount);
    detail::staticOffset(host.levels, attachment.levels);
    const auto firstLevelIndex = detail::staticOffset(host.levelIndices, attachment.levelIndices);
    const auto firstMesh = detail::staticOffset(host.clusters.meshes, attachment.clusters.meshes);

    // Check each graph against its own indices. Compose from local transforms
    // because either input can have stale world caches, even at the mount.
    std::vector<glm::mat4> worlds;
    worlds.reserve(host.nodes.size() + attachment.nodes.size());
    detail::checkStatic(host, -1, worlds);
    detail::checkStatic(attachment, parent, worlds);
    try {
        checkLevels(host);
        checkLevels(attachment);
        clusters::check(host.clusters, host.draws.size());
        clusters::check(attachment.clusters, attachment.draws.size());
    } catch (const std::runtime_error& error) {
        throw std::invalid_argument(error.what());
    }

    if (host.baked.size() > host.vertices.size() || attachment.baked.size() > attachment.vertices.size())
        throw std::invalid_argument("Scene::baked has more entries than vertices");

    // Finish allocating before rebasing any references. Keep pre-reserved
    // geometry storage and move texture payloads without duplicating them.
    const auto reserve = [](auto& dst, const auto& src) {
        if (dst.capacity())
            dst.reserve(dst.size() + src.size());
    };
    reserve(host.nodes, attachment.nodes);
    reserve(host.draws, attachment.draws);
    reserve(host.vertices, attachment.vertices);
    reserve(host.indices, attachment.indices);
    reserve(host.materials, attachment.materials);
    reserve(host.textures, attachment.textures);
    reserve(host.levels, attachment.levels);
    reserve(host.levelIndices, attachment.levelIndices);
    reserve(host.clusters.meshes, attachment.clusters.meshes);
    const bool lookup = !host.clusters.empty() || !attachment.clusters.empty() ||
                        !host.clusters.draws.empty() || !attachment.clusters.draws.empty();
    if (lookup)
        host.clusters.draws.reserve(host.draws.size() + attachment.draws.size());
    if (!attachment.baked.empty())
        host.baked.reserve(host.vertices.size() + attachment.baked.size());
    if (!host.thin.empty() || !attachment.thin.empty()) {
        // Keep widths parallel with the vertices, even when only one mesh
        // supplies a stream. Finish all allocations before consuming inputs.
        const auto count = host.vertices.size() + attachment.vertices.size();
        host.thin.reserve(count);
        host.thin.resize(attachment.thin.empty() ? count : host.vertices.size());
        host.thin.insert(host.thin.end(), attachment.thin.begin(), attachment.thin.end());
    }
    // A missing suffix is already neutral. Only bridge a gap when data follows.
    if (!attachment.baked.empty()) {
        host.baked.resize(host.vertices.size()); // Fill a short stream before the attachment's.
        host.baked.insert(host.baked.end(), attachment.baked.begin(), attachment.baked.end());
    }
    for (auto& node : attachment.nodes)
        node.parent = node.parent < 0 ? parent : node.parent + static_cast<int>(r.firstNode);
    for (auto& draw : attachment.draws) {
        draw.node += r.firstNode;
        draw.material += r.firstMaterial;
        draw.firstIndex += r.firstIndex;
    }
    for (auto& index : attachment.indices)
        index += r.firstVertex;
    for (auto& level : attachment.levels) {
        level.draw += r.firstDraw;
        level.firstIndex += firstLevelIndex;
    }
    for (auto& index : attachment.levelIndices)
        index += r.firstVertex;
    if (lookup) {
        // A lookup is either absent or parallel to every draw, including those without clusters.
        host.clusters.draws.resize(host.draws.size() + attachment.draws.size(), clusters::NONE);
        for (std::size_t i = 0; i < attachment.clusters.draws.size(); ++i)
            if (const auto mesh = attachment.clusters.draws[i]; mesh != clusters::NONE)
                host.clusters.draws[r.firstDraw + i] = firstMesh + mesh;
    }
    for (auto& material : attachment.materials) {
        for (auto* slot : {&material.albedo, &material.normal, &material.orm})
            if (*slot >= 0)
                *slot += static_cast<int>(r.firstTexture);
        for (auto* slot : material.lobes.mapSlots())
            if (*slot >= 0)
                *slot += static_cast<int>(r.firstTexture);
    }

    const auto transfer = [](auto& dst, auto& src) {
        if (!dst.capacity())
            dst = std::move(src);
        else
            for (auto& item : src)
                dst.push_back(std::move(item));
    };
    transfer(host.nodes, attachment.nodes);
    transfer(host.draws, attachment.draws);
    transfer(host.vertices, attachment.vertices);
    transfer(host.indices, attachment.indices);
    transfer(host.materials, attachment.materials);
    transfer(host.textures, attachment.textures);
    transfer(host.levels, attachment.levels);
    transfer(host.levelIndices, attachment.levelIndices);
    transfer(host.clusters.meshes, attachment.clusters.meshes);
    attachment = {};
    for (std::size_t i = 0; i < worlds.size(); ++i)
        host.nodes[i].world = worlds[i];
    return r;
}

// Mount a rigid assembly under each parent before creating a renderer, rig or
// editor. Only nodes, draws and draw lookups are new. Every result names the
// original geometry, materials and textures. Edits to those affect all copies.
[[nodiscard]] inline std::vector<StaticRange> instanceStatic(Scene& host, StaticRange original,
                                                             std::span<const int> parents) {
    if (parents.empty())
        return {};
    const auto fits = [](std::size_t extent, std::uint32_t first, std::uint32_t count) {
        return first <= extent && count <= extent - first;
    };
    if (!original.nodeCount || !original.drawCount ||
        !fits(host.nodes.size(), original.firstNode, original.nodeCount) ||
        !fits(host.draws.size(), original.firstDraw, original.drawCount) ||
        !fits(host.vertices.size(), original.firstVertex, original.vertexCount) ||
        !fits(host.indices.size(), original.firstIndex, original.indexCount) ||
        !fits(host.materials.size(), original.firstMaterial, original.materialCount) ||
        !fits(host.textures.size(), original.firstTexture, original.textureCount) ||
        host.vertices.size() > INT32_MAX || host.indices.size() > INT32_MAX ||
        host.materials.size() > INT32_MAX || host.textures.size() > INT32_MAX ||
        host.bakedCount() > host.vertices.size() || host.poser)
        throw std::invalid_argument("Invalid static instance range");
    const auto room = [&](const auto& items, std::size_t per) {
        const auto limit = (std::min)(items.max_size(), std::size_t(INT32_MAX));
        if (items.size() > limit || (per && parents.size() > (limit - items.size()) / per))
            throw std::length_error("Too many static instances");
        return items.size() + parents.size() * per;
    };
    const auto nodes = room(host.nodes, original.nodeCount);
    const auto draws = room(host.draws, original.drawCount);
    for (const int parent : parents)
        if (parent < -1 || (parent >= 0 && std::size_t(parent) >= host.nodes.size()))
            throw std::invalid_argument("Invalid static instance parent");

    // Validate once for the whole batch. Recompose worlds from the current
    // local transforms, including parents whose world caches are stale.
    std::vector<glm::mat4> worlds;
    worlds.reserve(nodes);
    detail::checkStatic(host, -1, worlds);
    checkLevels(host);
    clusters::check(host.clusters, host.draws.size());
    const auto checkVertices = [&](std::span<const std::uint32_t> indices) {
        for (const auto index : indices)
            if (index - original.firstVertex >= original.vertexCount)
                throw std::invalid_argument("Static vertex outside instance range");
    };
    checkVertices(std::span(host.indices).subspan(original.firstIndex, original.indexCount));
    const auto checkMap = [&](int id) {
        if (id < -1 || (id >= 0 && std::uint32_t(id) - original.firstTexture >= original.textureCount))
            throw std::invalid_argument("Static texture outside instance range");
    };
    for (const auto& m : std::span(host.materials).subspan(original.firstMaterial, original.materialCount)) {
        for (const auto id : {m.albedo, m.normal, m.orm})
            checkMap(id);
        for (const auto id : m.lobes.maps())
            checkMap(id);
    }
    const auto endDraw = original.firstDraw + original.drawCount;
    for (auto id = original.firstDraw; id < endDraw; ++id) {
        const auto& d = host.draws[id];
        if (d.node - original.firstNode >= original.nodeCount ||
            d.material - original.firstMaterial >= original.materialCount ||
            !fits(original.indexCount, d.firstIndex - original.firstIndex, d.indexCount))
            throw std::invalid_argument("Static draw outside instance range");
    }
    const auto begin = std::ranges::lower_bound(host.levels, original.firstDraw, {}, &DrawLevel::draw);
    const auto end = std::ranges::lower_bound(host.levels, endDraw, {}, &DrawLevel::draw);
    const auto firstLevel = std::size_t(begin - host.levels.begin());
    const auto levelCount = std::size_t(end - begin);
    for (auto it = begin; it != end; ++it)
        checkVertices(std::span(host.levelIndices).subspan(it->firstIndex, it->indexCount));
    const auto levels = room(host.levels, levelCount);
    // Finish copying names and checking transforms before publishing anything.
    std::vector<Node> added;
    std::vector<StaticRange> result;
    result.reserve(parents.size());
    added.reserve(nodes - host.nodes.size());
    for (const int parent : parents) {
        auto r = original;
        r.firstNode = std::uint32_t(worlds.size());
        r.firstDraw = std::uint32_t(host.draws.size() + result.size() * original.drawCount);
        for (std::uint32_t i = 0; i < original.nodeCount; ++i) {
            auto& n = added.emplace_back(host.nodes[original.firstNode + i]);
            const auto inner = std::uint32_t(n.parent) - original.firstNode;
            n.parent = inner < original.nodeCount ? int(r.firstNode + inner) : parent;
            detail::staticWorld(n, n.parent, worlds);
        }
        result.push_back(r);
    }
    host.nodes.reserve(nodes);
    host.draws.reserve(draws);
    host.levels.reserve(levels);
    if (!host.clusters.draws.empty())
        host.clusters.draws.reserve(draws);
    for (auto& n : added)
        host.nodes.push_back(std::move(n));
    for (std::size_t i = 0; i < worlds.size(); ++i)
        host.nodes[i].world = worlds[i];
    for (const auto& r : result) {
        for (auto id = original.firstDraw; id < endDraw; ++id) {
            auto d = host.draws[id];
            d.node = r.firstNode + (d.node - original.firstNode);
            host.draws.push_back(d);
            if (!host.clusters.draws.empty())
                host.clusters.draws.push_back(host.clusters.draws[id]);
        }
        for (std::size_t i = 0; i < levelCount; ++i) {
            auto level = host.levels[firstLevel + i];
            level.draw = r.firstDraw + (level.draw - original.firstDraw);
            host.levels.push_back(level);
        }
    }
    return result;
}
} // namespace raysynapse::render
