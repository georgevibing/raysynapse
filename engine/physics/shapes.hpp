#pragma once
// What a body is made of. Sizes are metres. A Shape is cheap to copy and many bodies can share one. Every call can run
// on any thread, so a level can prepare its shapes while the game plays. Wrong sizes throw std::invalid_argument.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace engine::physics {
// The number of a material or a layer. Any enum of yours works.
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
    [[nodiscard]] glm::vec3 operator*(glm::vec3 point) const { return at + turn * point; } // From the body to the world.
    [[nodiscard]] Pose operator*(const Pose& child) const { return {at + turn * child.at, turn * child.turn}; }
    [[nodiscard]] Pose inverse() const;
    bool operator==(const Pose&) const = default;
};

namespace detail {
struct ShapeAccess;
}

class Shape {
  public:
    Shape() = default; // Nothing. Fill it with one of the calls below.
    [[nodiscard]] explicit operator bool() const noexcept { return held != nullptr; }
    // Meshes and heights are surfaces without an inside. They stand, or the game moves them, but they never fall.
    [[nodiscard]] bool solid() const;
    [[nodiscard]] float volume() const; // Cubic metres. 0 for a surface.
    [[nodiscard]] glm::vec3 minimum() const; // The box around it, from the origin of the body.
    [[nodiscard]] glm::vec3 maximum() const;
    [[nodiscard]] std::uint32_t triangles() const; // Of a mesh or of heights, or 0.
    // Balls, capsules and cylinders keep their round sides, so they take only scales that do.
    [[nodiscard]] Shape scaled(glm::vec3 scale) const;
    [[nodiscard]] Shape moved(const Pose& by) const;
    // With the centre of its weight there. Low for a ship, in the head for a hammer.
    [[nodiscard]] Shape balanced(glm::vec3 centre) const;
    bool operator==(const Shape&) const = default;

  private:
    std::shared_ptr<const void> held;
    friend struct detail::ShapeAccess;
};

// `material` is what this shape is made of. Without one it is what BodySettings::material says.
using Made = std::optional<Id>;
// Width, height and depth. One of more than 500 metres is ground: a mesh, which stands and never falls.
[[nodiscard]] Shape box(glm::vec3 size, Made material = {});
[[nodiscard]] Shape ball(float radius, Made material = {});
[[nodiscard]] Shape capsule(float height, float radius, Made material = {}); // Upright, with its round ends in `height`.
[[nodiscard]] Shape cylinder(float height, float radius, Made material = {});
// The tightest wrapping without dents. A few dozen points are plenty. Inner ones are dropped.
[[nodiscard]] Shape hull(std::span<const glm::vec3> points, Made material = {});
// Exactly these triangles, counterclockwise from the front, three indices each. For levels. `materials` has one entry
// for each triangle, or is empty.
[[nodiscard]] Shape mesh(std::span<const glm::vec3> points, std::span<const std::uint32_t> indices,
                         std::span<const Id> materials = {});
// Ground from a grid of heights, with `columns` along x and then rows along z, `spacing` metres apart. The first one
// is at x and z 0. A height that is not a number is a hole.
[[nodiscard]] Shape heights(std::span<const float> samples, std::uint32_t columns, std::uint32_t rows, float spacing,
                            std::span<const Id> materials = {}); // One for each square between the samples, or none.
struct Part {
    Shape shape{};
    Pose pose{};
};
// Several shapes as one. A table is a box on four boxes.
[[nodiscard]] Shape compound(std::span<const Part> parts);
[[nodiscard]] Shape compound(std::initializer_list<Part> parts);
} // namespace engine::physics
