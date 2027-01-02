#pragma once

#include "scene.hpp"
#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>

namespace raysynapse::render {
// Smoothly bend a uniformly scaled mesh along local Y, around a fixed
// collar. Turning angles are small displacements about the local X/Z axes.
// Each side can have its own stiffness, phase and vertical compliance.
struct Bend {
    glm::vec4 pivotScale{0, 0, 0, 1}; // local origin and metres per local unit
    glm::vec4 reach{1, -1, 1, 1};     // signed inverse lengths in metres, two vertical gains
    glm::vec4 top{}, bottom{};        // xy = tip angles, zw = phase offsets
    float collar{};                   // metres each side of the origin
    bool operator==(const Bend&) const = default;
    [[nodiscard]] bool compatible(const Bend& b) const {
        return pivotScale == b.pivotScale && reach == b.reach && collar == b.collar;
    }
    void validate() const {
        for (const auto& v : {pivotScale, reach, top, bottom})
            for (int k = 0; k < 4; ++k)
                if (!std::isfinite(v[k]))
                    throw std::invalid_argument("Nonfinite bend field");
        if (!(collar >= 0 && std::isfinite(collar) && pivotScale.w > 0 && reach.x > 0 && reach.y < 0 &&
              reach.z >= 0 && reach.z <= 1 && reach.w >= 0 && reach.w <= 1))
            throw std::invalid_argument("Invalid bend lengths or compliance");
    }

    struct Section {
        float x, z, dx, dz, verticalX, verticalZ, compliance;
        [[nodiscard]] glm::vec3 move(glm::vec3 point, glm::vec3 local) const {
            return {point.x - z * local.y, point.y + verticalZ * local.x - verticalX * local.z,
                    point.z + x * local.y};
        }
        // Only the y column of the deformation gradient has a slope term.
        // Apply its inverse transpose to the normal and the gradient to the tangent.
        void frame(glm::vec3 local, const Vertex& in, Vertex& out) const {
            const auto n = in.normal;
            const auto t = in.tangent;
            const float a = z + dz * local.y, b = 1 + compliance * (dz * local.x - dx * local.z),
                        c = x + dx * local.y;
            const float ny = (n.y + a * n.x - c * n.z) / (b + verticalZ * a + verticalX * c);
            out.normal = glm::normalize(glm::vec3(n.x - verticalZ * ny, ny, n.z + verticalX * ny));
            out.tangent =
                glm::vec4(glm::normalize(glm::vec3(t.x - a * t.y, verticalZ * t.x + b * t.y - verticalX * t.z,
                                                   t.z + c * t.y)),
                          t.w);
        }
    };
    [[nodiscard]] Section section(float height) const {
        const auto& end = height < 0 ? bottom : top;
        const float k = height < 0 ? reach.y : reach.x;
        const float h = std::clamp(k * (height * pivotScale.w) - std::abs(k) * collar, 0.f, 1.f);
        const float weight = h * h * (3 - 2 * h);
        const float slope = 6 * h * (1 - h) * k * pivotScale.w;
        const float compliance = height < 0 ? reach.w : reach.z;
        const glm::vec2 phase(end.z, end.w);
        const auto deflection = weight * (glm::vec2(end) + (1 - weight) * phase);
        // Express the curve relative to the upper endpoint's moving frame.
        const auto angle = deflection - glm::vec2(top);
        const auto vertical = compliance * deflection - glm::vec2(top);
        const auto rate = slope * (glm::vec2(end) + (1 - 2 * weight) * phase);
        return {angle.x, angle.y, rate.x, rate.y, vertical.x, vertical.y, compliance};
    }
    [[nodiscard]] glm::vec3 point(glm::vec3 p) const {
        const auto local = p - glm::vec3(pivotScale);
        return section(local.y).move(p, local);
    }
    // Compose with the original node pose to keep the collar fixed in world space.
    [[nodiscard]] glm::mat4 carrier() const {
        const float x = top.x, z = top.y;
        const auto a = glm::inverse(glm::mat3({1, -z, 0}, {z, 1, -x}, {0, x, 1}));
        glm::mat4 result(a);
        const glm::vec3 pivot(pivotScale);
        result[3] = glm::vec4(pivot - a * pivot, 1);
        return result;
    }
    [[nodiscard]] static float pack(glm::vec3 color) {
        const auto rgb = glm::uvec3(glm::clamp(color, 0.f, 1.f) * 255.f + .5f);
        return float(rgb.x | (rgb.y << 8) | (rgb.z << 16));
    }
    // The destination is prefilled with immutable UVs, tangent sign and
    // packed RGB8. Its incoming position is the previous submitted pose.
    void apply(std::span<const Vertex> source, std::span<Vertex> output) const {
        validate();
        if (source.size() != output.size())
            throw std::invalid_argument("Mismatched bend streams");
        const bool still = top == glm::vec4(0) && bottom == glm::vec4(0);
        for (size_t i = 0; i < source.size(); ++i) {
            const auto& b = source[i];
            auto& v = output[i];
            v.color = glm::vec4(v.position, v.color.w);
            if (still) {
                v.position = b.position;
                v.normal = b.normal;
                v.tangent = b.tangent;
                continue;
            }
            const auto local = b.position - glm::vec3(pivotScale);
            const auto part = section(local.y);
            v.position = part.move(b.position, local);
            part.frame(local, b, v);
        }
    }
};

// Constant layout shared by DXIL, WGSL and the CPU reference. Source and
// output offsets are in vertices, independent of the final byte destination.
struct BendProfile {
    glm::vec4 pivotScale{}, reach{};
    glm::vec4 top{}, bottom{}, priorTop{}, priorBottom{};
    uint32_t count{};
    float collar{};
    uint32_t inputBase{}, outputBase{};

    [[nodiscard]] static BendProfile pose(const Bend& field, const Bend& prior, size_t vertices,
                                          bool reset = false) {
        field.validate();
        if (!vertices || vertices > 65535u * 128u)
            throw std::invalid_argument("Invalid bend dispatch size");
        const auto& last = reset || !field.compatible(prior) ? field : prior;
        return {field.pivotScale,
                field.reach,
                field.top,
                field.bottom,
                last.top,
                last.bottom,
                static_cast<uint32_t>(vertices),
                field.collar};
    }
    [[nodiscard]] uint32_t groups(size_t sourceVertices, size_t destinationVertices) const {
        if (!count || count > 65535u * 128u || inputBase > sourceVertices ||
            count > sourceVertices - inputBase || outputBase > destinationVertices ||
            count > destinationVertices - outputBase)
            throw std::invalid_argument("Invalid bend range");
        Bend{pivotScale, reach, top, bottom, collar}.validate();
        Bend{pivotScale, reach, priorTop, priorBottom, collar}.validate();
        return (count + 127u) / 128u;
    }
};
static_assert(sizeof(BendProfile) == 112 && offsetof(BendProfile, count) == 96);
} // namespace raysynapse::render
