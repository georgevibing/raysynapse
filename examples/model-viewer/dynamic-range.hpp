#pragma once

#include <raysynapse/render/scene.hpp>
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace model_viewer {

// Topology is fixed at attachment. Keep the draw-to-vertex mapping, never pointers
// into the vectors that move when the next producer appends its geometry.
class DynamicRange {
    using Scene = raysynapse::render::Scene;
    struct Part {
        std::uint32_t node, material, firstIndex, indexCount;
        bool blend;
    };
    std::uint32_t firstDraw_ = 0, firstVertex_ = 0;
    std::size_t vertexCount_ = 0;
    std::vector<Part> parts_;
    std::vector<std::uint32_t> indices_;

  public:
    DynamicRange() = default;
    DynamicRange(const Scene& scene, std::uint32_t draw, std::size_t drawCount,
                 std::uint32_t vertex, std::size_t vertexCount)
        : firstDraw_(draw), firstVertex_(vertex), vertexCount_(vertexCount) {
        if (!drawCount || !vertexCount || draw >= scene.draws.size() || vertex >= scene.vertices.size() ||
            drawCount > scene.draws.size() - draw || vertexCount > scene.vertices.size() - vertex)
            throw std::invalid_argument("Invalid dynamic draw or vertex range");
        for (const auto& d : std::span(scene.draws).subspan(draw, drawCount)) {
            if (d.node >= scene.nodes.size() || d.material >= scene.materials.size() ||
                d.firstIndex >= scene.indices.size() || !d.indexCount || d.indexCount % 3 ||
                d.indexCount > scene.indices.size() - d.firstIndex)
                throw std::invalid_argument("Invalid dynamic draw");
            const auto indices = std::span(scene.indices).subspan(d.firstIndex, d.indexCount);
            for (const auto i : indices)
                if (i < vertex || i - vertex >= vertexCount)
                    throw std::invalid_argument("Dynamic draw crosses its vertex range");
            parts_.push_back({d.node, d.material, d.firstIndex, d.indexCount, scene.materials[d.material].blend});
            indices_.insert(indices_.end(), indices.begin(), indices.end());
        }
    }

    [[nodiscard]] bool empty() const { return parts_.empty(); }
    [[nodiscard]] auto firstDraw() const { return firstDraw_; }
    [[nodiscard]] auto firstVertex() const { return firstVertex_; }
    [[nodiscard]] auto vertexCount() const { return vertexCount_; }
    [[nodiscard]] bool opaque() const {
        return std::ranges::none_of(parts_, [](const auto& part) { return part.blend; });
    }
    [[nodiscard]] bool startsTail(const Scene& scene) const {
        return firstDraw_ == scene.deform.firstDraw && firstVertex_ == scene.deform.firstVertex;
    }
    [[nodiscard]] bool endsAt(std::size_t draw, std::size_t vertex) const {
        return firstDraw_ <= draw && parts_.size() == draw - firstDraw_ &&
               firstVertex_ <= vertex && vertexCount_ == vertex - firstVertex_;
    }
    [[nodiscard]] bool matches(const Scene& scene) const {
        if (firstDraw_ > scene.draws.size() || parts_.size() > scene.draws.size() - firstDraw_ ||
            firstVertex_ > scene.vertices.size() || vertexCount_ > scene.vertices.size() - firstVertex_)
            return false;
        auto expected = indices_.begin();
        for (std::size_t i = 0; i < parts_.size(); ++i) {
            const auto& d = scene.draws[firstDraw_ + i];
            const auto& p = parts_[i];
            if (d.node != p.node || d.material != p.material || d.firstIndex != p.firstIndex ||
                d.indexCount != p.indexCount || d.node >= scene.nodes.size() ||
                d.material >= scene.materials.size() || scene.materials[d.material].blend != p.blend ||
                d.firstIndex > scene.indices.size() || d.indexCount > scene.indices.size() - d.firstIndex)
                return false;
            const auto indices = std::span(scene.indices).subspan(d.firstIndex, d.indexCount);
            if (!std::equal(indices.begin(), indices.end(), expected))
                return false;
            expected += d.indexCount;
        }
        return true;
    }
};

} // namespace model_viewer
