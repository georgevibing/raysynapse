#pragma once
// Collision shapes. Lengths are in metres. A Shape is immutable, cheap to copy and can be shared by many bodies. All
// functions are thread-safe. Invalid dimensions throw std::invalid_argument.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace raysynapse::physics {
// Index of a material or a layer. Converts from any enum.
struct Id {
    std::uint16_t value = 0;
    constexpr Id() = default;
    constexpr explicit Id(std::uint16_t value) : value(value) {}
    template <class T> requires std::is_enum_v<T> constexpr Id(T value) : value(std::uint16_t(value)) {}
    bool operator==(const Id&) const = default;
};

struct Pose {
    glm::vec3 at{0};
    glm::quat turn{1, 0, 0, 0};
    [[nodiscard]] glm::mat4 matrix(glm::vec3 scale = glm::vec3(1)) const;
    [[nodiscard]] glm::vec3 operator*(glm::vec3 point) const { return at + turn * point; } // From body space to world space.
    [[nodiscard]] Pose operator*(const Pose& child) const { return {at + turn * child.at, turn * child.turn}; }
    [[nodiscard]] Pose inverse() const;
    bool operator==(const Pose&) const = default;
};

namespace detail {
struct ShapeAccess;
}

class Shape {
  public:
    Shape() = default; // Empty.
    [[nodiscard]] explicit operator bool() const noexcept { return held != nullptr; }
    // False for meshes and height fields. They have no volume, so they cannot be used for Motion::moving.
    [[nodiscard]] bool solid() const;
    [[nodiscard]] float volume() const; // Cubic metres. 0 when the shape is not solid.
    [[nodiscard]] glm::vec3 minimum() const; // Bounds relative to the origin of the body.
    [[nodiscard]] glm::vec3 maximum() const;
    [[nodiscard]] std::uint32_t triangles() const; // Number of triangles of a mesh or a height field, otherwise 0.
    // Balls, capsules and cylinders accept only scales that keep their round sides circular.
    [[nodiscard]] Shape scaled(glm::vec3 scale) const;
    [[nodiscard]] Shape moved(const Pose& by) const;
    // Returns the shape with its centre of mass at `centre`.
    [[nodiscard]] Shape balanced(glm::vec3 centre) const;
    bool operator==(const Shape&) const = default;

  private:
    std::shared_ptr<const void> held;
    friend struct detail::ShapeAccess;
};

// Material of a shape. Without a value BodySettings::material applies.
using Made = std::optional<Id>;
// Width, height and depth. A box longer than 500 m becomes a mesh, which cannot be used for Motion::moving.
[[nodiscard]] Shape box(glm::vec3 size, Made material = {});
[[nodiscard]] Shape ball(float radius, Made material = {});
[[nodiscard]] Shape capsule(float height, float radius, Made material = {}); // Along y. `height` includes the round ends.
[[nodiscard]] Shape cylinder(float height, float radius, Made material = {});
// Convex hull of the points, with at most 256 corners. The cost of a contact grows with their number. Of more points
// the support points of evenly distributed directions are used.
[[nodiscard]] Shape hull(std::span<const glm::vec3> points, Made material = {});
// Triangle mesh for static geometry, with three indices per triangle and counterclockwise front faces. `materials` is
// empty or has one entry per triangle.
[[nodiscard]] Shape mesh(std::span<const glm::vec3> points, std::span<const std::uint32_t> indices,
                         std::span<const Id> materials = {});
// Height field with `columns` samples along x in `rows` rows along z, `spacing` metres apart. The first sample is at x
// = z = 0. A sample that is not finite is a hole.
[[nodiscard]] Shape heights(std::span<const float> samples, std::uint32_t columns, std::uint32_t rows, float spacing,
                            std::span<const Id> materials = {}); // Empty, or one per cell.
struct Part {
    Shape shape{};
    Pose pose{};
};
// Combines several shapes.
[[nodiscard]] Shape compound(std::span<const Part> parts);
[[nodiscard]] Shape compound(std::initializer_list<Part> parts);
} // namespace raysynapse::physics
