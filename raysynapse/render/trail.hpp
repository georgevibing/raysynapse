#pragma once

#include "fx.hpp"

namespace raysynapse::render::fx {

struct TrailPoint {
    glm::vec3 position{};
    double seconds = 0;
    float width = 1;    // Full width, in metres
    glm::vec4 color{1}; // Linear RGB, straight alpha
    bool cut = false;   // Start another strip
};

struct TrailView {
    glm::vec3 eye{};
    double seconds = 0;
    double lifetime = 1;
    float repeatMetres = 1;
    float tailScale = 1;
    float tailOpacity = 1;
    std::uint32_t node = 0, material = 0;
};

// One bounded history per path. Camera changes rebuild vertices without
// changing the path.
class Trail {
    struct Sample {
        TrailPoint point;
        double distance;
    };

  public:
    explicit Trail(std::size_t capacity) {
        if (capacity < 2 || capacity > (1u << 20))
            throw std::invalid_argument("fx.trail capacity must be in [2,1048576]");
        points_.resize(capacity);
    }

    void clear() noexcept { first_ = count_ = 0; }
    [[nodiscard]] std::size_t size() const noexcept { return count_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return points_.size(); }

    void push(TrailPoint p) {
        if (!finite(p.position) || !std::isfinite(p.seconds) || !(p.width >= 0 && p.width <= 1e6f) ||
            !finite(glm::vec3(p.color)) || glm::any(glm::lessThan(glm::vec3(p.color), glm::vec3(0))) ||
            !(p.color.a >= 0 && p.color.a <= 1))
            throw std::invalid_argument("fx.trail invalid position, time, width or colour");
        double distance = 0;
        if (count_) {
            auto &prev = points_[index(count_ - 1)];
            if (p.seconds < prev.point.seconds)
                throw std::invalid_argument("fx.trail timestamps must be nondecreasing");
            if (!p.cut) {
                const double delta = glm::distance(glm::dvec3(p.position), glm::dvec3(prev.point.position));
                if (delta < 1e-7) {
                    // Preserve the anchor so sub-threshold drift cannot collapse the preceding edge.
                    p.position = prev.point.position;
                    p.cut = prev.point.cut;
                    prev.point = p;
                    return;
                }
                distance = prev.distance + delta;
            }
        }
        points_[index(count_)] = {p, distance};
        if (count_ == capacity())
            first_ = index(1);
        else
            ++count_;
    }

    // Reuses the caller's output buffers. U tracks arc length even after ring
    // eviction.
    void build(const TrailView &view, Geometry &out) const {
        if (!finite(view.eye) || !std::isfinite(view.seconds) || !(view.lifetime > 0) ||
            !std::isfinite(view.lifetime) || !(view.repeatMetres >= 1e-6f) ||
            !std::isfinite(view.repeatMetres) || !(view.tailScale >= 0 && view.tailScale <= 1) ||
            !(view.tailOpacity >= 0 && view.tailOpacity <= 1) ||
            (count_ && view.seconds < at(count_ - 1).point.seconds))
            throw std::invalid_argument("fx.trail invalid view or time before last point");
        out.indices.clear();
        out.vertices.clear();
        out.minimum = out.maximum = {};
        out.node = view.node;
        out.material = view.material;
        std::size_t start = 0;
        while (start < count_ && view.seconds - at(start).point.seconds >= view.lifetime)
            ++start;
        if (count_ - start < 2)
            return;
        out.vertices.reserve((count_ - start) * 2);
        out.indices.reserve((count_ - start - 1) * 6);
        while (start < count_) {
            auto end = start + 1;
            while (end < count_ && !at(end).point.cut)
                ++end;
            if (end > start + 1)
                strip(view, start, end, out);
            start = end;
        }
    }

  private:
    std::vector<Sample> points_;
    std::size_t first_ = 0, count_ = 0;
    [[nodiscard]] std::size_t index(std::size_t i) const { return (first_ + i) % capacity(); }
    [[nodiscard]] const Sample &at(std::size_t i) const { return points_[index(i)]; }
    static bool finite(glm::vec3 p) { return glm::all(glm::lessThanEqual(glm::abs(p), glm::vec3(1e12f))); }
    void strip(const TrailView &view, std::size_t begin, std::size_t end, Geometry &out) const {
        glm::vec3 side{};
        // Rebase by whole repeats to retain fractional texture precision on long
        // runs.
        const double offset = std::floor(at(begin).distance / view.repeatMetres);
        for (auto i = begin; i < end; ++i) {
            const auto &[p, distance] = at(i);
            const auto a = i == begin ? glm::vec3(0) : glm::normalize(p.position - at(i - 1).point.position);
            const auto b =
                i + 1 == end ? glm::vec3(0) : glm::normalize(at(i + 1).point.position - p.position);
            const auto tangent = glm::dot(a, b) < -.9999f ? b : glm::normalize(a + b);
            const auto eye = view.eye - p.position;
            auto next = glm::cross(eye, tangent);
            if (glm::dot(next, next) <= 1e-10f * std::max(1.f, glm::dot(eye, eye))) {
                next = side - tangent * glm::dot(side, tangent);
                if (glm::dot(next, next) < 1e-10f)
                    next = Billboard::facing(tangent).right;
            }
            next = glm::normalize(next);
            side = glm::dot(next, side) < 0 ? -next : next;
            const auto n = glm::cross(tangent, side);
            const float age = float((view.seconds - p.seconds) / view.lifetime);
            const float radius = .5f * p.width * glm::mix(1.f, view.tailScale, age);
            auto color = p.color;
            color.a *= glm::mix(1.f, view.tailOpacity, age);
            const auto k = static_cast<std::uint32_t>(out.vertices.size());
            for (float v : {0.f, 1.f}) {
                const glm::vec3 pos = p.position + side * ((2 * v - 1) * radius);
                out.vertices.push_back(
                    {pos, n, {float(distance / view.repeatMetres - offset), v}, {tangent, 1.f}, color});
                out.minimum = out.vertices.size() == 1 ? pos : glm::min(out.minimum, pos);
                out.maximum = out.vertices.size() == 1 ? pos : glm::max(out.maximum, pos);
            }
            if (i != begin)
                out.indices.insert(out.indices.end(), {k - 2, k, k - 1, k - 1, k, k + 1});
        }
    }
};
} // namespace raysynapse::render::fx
