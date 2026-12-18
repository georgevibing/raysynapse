#pragma once

#include "material.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::render {
struct Vertex {
    glm::vec3 position, normal;
    glm::vec2 uv;
    glm::vec4 tangent, color;
};
static_assert(sizeof(Vertex) == 64);
struct Node {
    std::string name;
    int parent = -1; // parents precede children
    glm::mat4 local{1}, world{1};
    bool visible = true;
};
struct Draw {
    std::uint32_t node, material, firstIndex, indexCount; // indices address global vertex array
    glm::vec3 minimum, maximum;                           // local bounds
};
enum class Format : std::uint32_t { rgba8, srgb8, rgba16f, bc7, bc7srgb };
struct Texture {
    std::string name;
    std::uint32_t width, height, levels;
    Format format;
    std::vector<std::uint8_t> bytes; // tightly packed mip chain
};

// The host supplies validated, parent-first storage. Node, draw and material
// indices remain stable for the lifetime of a scene.
struct Scene {
    std::vector<Node> nodes;
    std::vector<Draw> draws;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Material> materials;
    std::vector<Texture> textures;
    // Optional contiguous range of CPU-skinned geometry. Each device tracks
    // the most recent revision it uploaded independently.
    struct Deformation {
        std::uint32_t firstDraw = UINT32_MAX, firstVertex = UINT32_MAX;
        std::uint64_t revision{};
    } deform;

    // Opt in before constructing a renderer or device. Keep opaque submission
    // order so adjacent copies can use a single indexed instance range.
    bool instanceRuns = false;
    bool preserveOpaqueOrder = false; // Also keep submission order for individual draws.

    void updateWorld() {
        for (auto& n : nodes)
            n.world = n.parent < 0 ? n.local : nodes[static_cast<std::size_t>(n.parent)].world * n.local;
    }
    void updateVisibility(std::vector<bool>& visible) const {
        visible.resize(nodes.size());
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& node = nodes[i];
            visible[i] = node.visible && (node.parent < 0 || visible[static_cast<std::size_t>(node.parent)]);
        }
    }
};
} // namespace engine::render
