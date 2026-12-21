#pragma once

#include "scene.hpp"
#include "thin.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace engine::render {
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
inline void staticRange(const std::vector<T>& dst, const std::vector<T>& src, std::uint32_t& first,
                        std::uint32_t& count) {
    const auto limit = (std::min)(dst.max_size(), static_cast<std::size_t>(INT32_MAX));
    if (src.size() > limit || dst.size() > limit - src.size())
        throw std::invalid_argument("Static attachment would exceed scene limits");
    first = static_cast<std::uint32_t>(dst.size());
    count = static_cast<std::uint32_t>(src.size());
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
        const auto m = p < 0 ? node.local : worlds[static_cast<std::size_t>(p)] * node.local;
        for (int i = 0; i < 4; ++i)
            if (glm::any(glm::isnan(m[i])) || glm::any(glm::isinf(m[i])) || m[i].w != (i == 3 ? 1.f : 0.f))
                throw std::invalid_argument("Invalid static transform");
        const auto det = glm::determinant(m);
        if (!std::isfinite(det) || det == 0.f)
            throw std::invalid_argument("Non-invertible static transform");
        worlds.push_back(m);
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
    StaticRange r;
    detail::staticRange(host.nodes, attachment.nodes, r.firstNode, r.nodeCount);
    detail::staticRange(host.draws, attachment.draws, r.firstDraw, r.drawCount);
    detail::staticRange(host.vertices, attachment.vertices, r.firstVertex, r.vertexCount);
    detail::staticRange(host.indices, attachment.indices, r.firstIndex, r.indexCount);
    detail::staticRange(host.materials, attachment.materials, r.firstMaterial, r.materialCount);
    detail::staticRange(host.textures, attachment.textures, r.firstTexture, r.textureCount);

    // Check each graph against its own indices. Compose from local transforms
    // because either input can have stale world caches, even at the mount.
    std::vector<glm::mat4> worlds;
    worlds.reserve(host.nodes.size() + attachment.nodes.size());
    detail::checkStatic(host, -1, worlds);
    detail::checkStatic(attachment, parent, worlds);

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
    if (!host.thin.empty() || !attachment.thin.empty()) {
        // Keep widths parallel with the vertices, even when only one mesh
        // supplies a stream. Finish all allocations before consuming inputs.
        const auto count = host.vertices.size() + attachment.vertices.size();
        host.thin.reserve(count);
        host.thin.resize(attachment.thin.empty() ? count : host.vertices.size());
        host.thin.insert(host.thin.end(), attachment.thin.begin(), attachment.thin.end());
    }
    if (!host.baked.empty() || !attachment.baked.empty()) {
        if (host.baked.size() > host.vertices.size() || attachment.baked.size() > attachment.vertices.size())
            throw std::invalid_argument("Scene::baked has more entries than vertices");
        host.baked.reserve(host.vertices.size() + attachment.baked.size());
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
    attachment = {};
    for (std::size_t i = 0; i < worlds.size(); ++i)
        host.nodes[i].world = worlds[i];
    return r;
}
} // namespace engine::render
