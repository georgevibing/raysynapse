// SPDX-License-Identifier: MIT
#pragma once
// Level of detail selection for the ray-traced shadows of animated meshes. Each animated mesh has its own bottom-level
// acceleration structure (BLAS) that is updated with the pose, and a simpler version reduces its build, update and
// traversal cost. Its error is visible where the shadow lands, which can be much closer to the camera than the caster,
// so the selection follows the light direction within the view frustum.

#include "error-scale.hpp"
#include "scene.hpp"
#include "visibility.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace raysynapse::render {
// Projected scale of a caster's geometric error in one view, in pixels per unit, on the caster and in its shadow.
class ShadowScale {
    ErrorScale scale;
    std::array<glm::dvec4, 6> planes{}; // Frustum planes, positive inside.
    glm::dvec3 eye{0};
    struct Light {
        glm::dvec3 place; // Direction toward the sun, or the position of a lamp.
        double range;     // Range of a lamp in metres. Negative for the sun.
    };
    std::vector<Light> lights;
    static constexpr double REACH = 1e5; // Maximum ray length, metres.

    // Largest scale inside the view along a line, while the sphere and its error grow by `growth` per metre.
    [[nodiscard]] double along(glm::dvec3 center, double radius, glm::dvec3 way, double length, double growth) const {
        double from = 0, to = length;
        for (const auto& plane : planes) {
            const double size = glm::length(glm::dvec3(plane)) * radius;
            const double here = glm::dot(plane, glm::dvec4(center, 1)) + size, change = glm::dot(glm::dvec3(plane), way) + size * growth;
            if (change > 0)
                from = (std::max)(from, -here / change);
            else if (change < 0)
                to = (std::min)(to, here / -change);
            else if (here < 0)
                return 0;
        }
        if (!(from <= to))
            return 0;
        // Error and depth are both linear along the line, so the maximum of their ratio is at an end point.
        const auto at = [&](double s) {
            const double grown = 1 + growth * s, depth = scale.depth(center + way * s) - scale.spread() * radius * grown;
            return depth > 0 ? scale.unit() * grown / depth : std::numeric_limits<double>::infinity();
        };
        return (std::max)(at(from), at(to));
    }

  public:
    ShadowScale() = default;
    ShadowScale(const glm::mat4& viewProjection, glm::vec2 viewport, glm::vec3 from) : scale(viewProjection, viewport), eye(from) {
        const glm::dmat4 m = glm::transpose(glm::dmat4(viewProjection));
        planes = {m[3] + m[0], m[3] - m[0], m[3] + m[1], m[3] - m[1], m[2], m[3] - m[2]};
    }
    void sun(glm::vec3 towards) { lights.push_back({glm::normalize(glm::dvec3(towards)), -1}); }
    void lamp(glm::vec3 place, float range) { lights.push_back({glm::dvec3(place), range > 0 ? range : REACH}); }
    // Pixels per metre at the point of the box closest to the camera, independent of the view direction.
    [[nodiscard]] double metre(const Bounds& box) const {
        const glm::dvec3 center(box.center), half(box.half);
        const double away = scale.spread() > 0 ? scale.spread() * glm::distance(eye, glm::clamp(eye, center - half, center + half)) : 1;
        return away > 0 ? scale.unit() / away : std::numeric_limits<double>::infinity();
    }
    // Largest number of pixels per unit for a caster in this box, over direct view and all shadows.
    [[nodiscard]] double pixels(const Bounds& box) const {
        const glm::dvec3 center(box.center);
        const double radius = glm::length(glm::dvec3(box.half));
        // Depends on the distance only. A caster outside the frustum can enter it when the camera rotates.
        const double away = scale.spread() > 0 ? scale.spread() * (glm::distance(center, eye) - radius) : 1;
        double most = away > 0 ? scale.unit() / away : std::numeric_limits<double>::infinity();
        most = (std::max)(most, along(center, radius, glm::dvec3(0), 0, 0));
        for (const auto& light : lights) {
            if (light.range < 0) {
                most = (std::max)(most, along(center, radius, -light.place, REACH, 0));
                continue;
            }
            const auto way = center - light.place;
            const double length = glm::length(way);
            if (length - radius > light.range)
                continue;
            most = (std::max)(most, length > radius ? along(center, radius, way / length, (std::max)(light.range - length, 0.), 1 / length)
                                                    : std::numeric_limits<double>::infinity());
        }
        return most;
    }
};

// Selected version per animated draw, kept between frames. The BLAS must match the selected version in the same frame.
// New draws take the required version at once, and so do versions that are too coarse after a cut. Other changes are
// limited per frame by BUDGET.
class RayVersions {
  public:
    // Bounds the BLAS builds of a frame, in triangles. Further changes wait for later frames. One larger BLAS is allowed.
    static constexpr std::uint64_t BUDGET = 500'000;
    // Hysteresis: a simpler version is selected only when its error is below this fraction of the allowed error.
    static constexpr double SIMPLER = .75;
    // Full detail is used above this many pixels per metre, whatever Caster::allowed is. Near the camera this sets the
    // cost of animated draws. At grazing light angles a simplified mesh with an error below one pixel still causes thin
    // light leaks that are much longer than the error.
    static constexpr double CLOSE = 215;
    // Decay factor per frame of the recorded requirement, so that views that render every few frames do not alternate
    // versions.
    static constexpr double FADE = .95;
    // Upper bound of the recorded requirement, as a multiple of the allowed error. It limits the decay time.
    static constexpr double MOST = 4;

    struct Caster {
        std::uint32_t id = 0;              // Dense index of the animated draw, from 0.
        std::span<const MeshLevel> levels; // In order of decreasing detail.
        std::uint32_t triangles = 0;       // Of the full mesh.
        double pixels = 0;                 // ShadowScale::pixels times the scale of the mesh transform.
        double allowed = 1;                // Maximum error of a version in pixels. 0 always selects the full mesh.
        double metre = 0;                  // ShadowScale::metre.
    };

  private:
    static constexpr std::uint8_t NEW = 255;
    struct Mesh {
        double need = 0;          // Largest scale over recent views.
        double close = 0;         // Largest ratio of Caster::metre to CLOSE.
        std::uint8_t level = NEW; // 0 is the full mesh.
        bool seen = false;
    };
    struct Wish {
        double order;
        std::uint32_t caster;
        std::uint8_t level;
    };
    std::vector<Mesh> meshes;
    std::vector<Wish> wishes;
    std::vector<bool> drawn; // Pictures already drawn in this frame.
    std::uint64_t spent = 0;

    // Error relative to the allowed error. Above 1 is too coarse.
    [[nodiscard]] static double off(const Caster& c, const Mesh& mesh, unsigned level) {
        const double error = level ? c.levels[level - 1].error : 0;
        return error > 0 ? (std::max)(error * mesh.need / c.allowed, mesh.close) : 0;
    }
    [[nodiscard]] static std::uint8_t simplest(const Caster& c, const Mesh& mesh, double share) {
        unsigned level = 0;
        while (c.allowed > 0 && level < c.levels.size() && level + 1 < NEW && off(c, mesh, level + 1) <= share)
            ++level;
        return std::uint8_t(level);
    }
    // Upper bound of Mesh::need: the scale at which the first simplified version has MOST times the allowed error.
    [[nodiscard]] static double enough(const Caster& c) {
        for (const auto& level : c.levels)
            if (level.error > 0)
                return MOST * c.allowed / level.error;
        return 0;
    }
    void next() {
        for (auto& mesh : meshes)
            mesh.need *= FADE, mesh.close *= FADE, mesh.level = std::exchange(mesh.seen, false) ? mesh.level : NEW;
        drawn.assign(drawn.size(), false);
        spent = 0;
    }

  public:
    // Selects versions for one view. `picture` is FrameView::picture. A repeated value starts a new frame. `cut` allows
    // immediate changes, because the previous picture is not comparable.
    void choose(std::span<const Caster> casters, unsigned picture, bool cut) {
        if (drawn.size() <= picture)
            drawn.resize(std::size_t(picture) + 1);
        if (drawn[picture])
            next();
        drawn[picture] = true;
        wishes.clear();
        for (std::uint32_t i = 0; i < casters.size(); ++i) {
            const auto& c = casters[i];
            if (meshes.size() <= c.id)
                meshes.resize(std::size_t(c.id) + 1);
            auto& mesh = meshes[c.id];
            const bool fresh = mesh.level > c.levels.size() || !(c.allowed > 0);
            const double pixels = (std::min)(c.pixels, enough(c)), close = (std::min)(c.metre / CLOSE, MOST);
            mesh.need = fresh ? pixels : (std::max)(pixels, mesh.need);
            mesh.close = fresh ? close : (std::max)(close, mesh.close), mesh.seen = true;
            const auto goal = simplest(c, mesh, 1);
            const double wrong = fresh ? 0 : off(c, mesh, mesh.level);
            if (fresh || (cut && wrong > 1))
                mesh.level = goal;
            else if (wrong > 1)
                wishes.push_back({-wrong, i, goal});
            else if (const auto less = simplest(c, mesh, SIMPLER); less > mesh.level)
                wishes.push_back({1 / (1. + c.triangles), i, less});
        }
        // Largest error first, then the largest savings. Sorting by distance instead would spend the budget on full
        // meshes nearby while casters with larger errors wait.
        std::ranges::sort(wishes, {}, [](const Wish& w) { return std::pair(w.order, w.caster); });
        for (const auto& w : wishes) {
            const auto& c = casters[w.caster];
            const std::uint64_t cost = w.level ? c.levels[w.level - 1].indexCount / 3 : c.triangles;
            if (spent && spent + cost > BUDGET)
                continue;
            spent += cost;
            meshes[c.id].level = w.level;
        }
    }
    // 0 is the full mesh, also for a draw without a selection.
    [[nodiscard]] unsigned level(std::uint32_t id) const { return id < meshes.size() && meshes[id].level != NEW ? meshes[id].level : 0; }
};
} // namespace raysynapse::render
