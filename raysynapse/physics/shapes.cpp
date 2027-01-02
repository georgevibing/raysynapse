#include "internal.hpp"

#include <Jolt/Geometry/IndexedTriangle.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/TriangleShape.h>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <map>

namespace raysynapse::physics {
namespace detail {
void refuse(const std::string& why) {
    throw std::invalid_argument("Physics: " + why);
}
std::string number(float value) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", double(value));
    return text;
}
std::optional<glm::quat> unit(glm::quat turn) {
    const float length = turn.x * turn.x + turn.y * turn.y + turn.z * turn.z + turn.w * turn.w;
    if (!std::isfinite(length) || length < 1e-12f)
        return std::nullopt;
    const float by = 1 / std::sqrt(length);
    return glm::quat(turn.w * by, turn.x * by, turn.y * by, turn.z * by);
}
glm::vec3 unit(glm::vec3 way, const char* what) {
    const float length = std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
    if (!std::isfinite(length) || length < 1e-6f)
        refuse(std::string(what) + " has an axis that is not finite or has no length");
    return way / length;
}
#ifdef JPH_ENABLE_ASSERTS
static bool failed(const char* expression, const char* message, const char* file, JPH::uint line) {
    std::fprintf(stderr, "Physics: %s:%u: (%s) %s\n", file, line, expression, message ? message : "");
    return true; // Breaks into the debugger.
}
#endif
void prepare() {
    static std::once_flag once;
    std::call_once(once, [] {
#ifdef JPH_ENABLE_ASSERTS
        JPH::AssertFailed = failed;
#endif
        JPH::PhysicsMaterial::sDefault = new Stuff(Stuff::none);
        // The order matters: later registrations replace pairs of earlier ones. Meshes and height fields are registered
        // on first use, so that the linker can drop them from builds without them.
        JPH::CollisionDispatch::sInit();
        JPH::CompoundShape::sRegister();
        JPH::ConvexShape::sRegister();
        JPH::StaticCompoundShape::sRegister();
        JPH::TriangleShape::sRegister();
        JPH::SphereShape::sRegister();
        JPH::BoxShape::sRegister();
        JPH::CapsuleShape::sRegister();
        JPH::CylinderShape::sRegister();
        JPH::ConvexHullShape::sRegister();
        JPH::RotatedTranslatedShape::sRegister();
        JPH::OffsetCenterOfMassShape::sRegister();
        JPH::ScaledShape::sRegister();
    });
}
Shape ShapeAccess::hold(const JPH::Shape* shape) {
    shape->AddRef();
    Shape made;
    made.held = std::shared_ptr<const void>(shape, [](const void* held) { static_cast<const JPH::Shape*>(held)->Release(); });
    return made;
}
Shape ShapeAccess::make(const JPH::ShapeSettings::ShapeResult& result, const char* what) {
    if (result.HasError())
        refuse(std::string(what) + ": " + result.GetError().c_str());
    return hold(result.Get());
}
static JPH::RefConst<JPH::PhysicsMaterial> stuff(Made material) {
    if (!material)
        return JPH::PhysicsMaterial::sDefault;
    return new Stuff(material->value);
}
static JPH::PhysicsMaterialList list(std::span<const Id> ids, std::vector<std::uint32_t>& index, const char* what) {
    JPH::PhysicsMaterialList out;
    std::vector<Id> seen;
    index.reserve(ids.size());
    for (const auto id : ids) {
        auto at = std::ranges::find(seen, id);
        if (at == seen.end()) {
            if (seen.size() == 32)
                refuse(std::string(what) + " has more than 32 materials. Split it");
            seen.push_back(id);
            out.push_back(new Stuff(id.value));
            at = seen.end() - 1;
        }
        index.push_back(std::uint32_t(at - seen.begin()));
    }
    return out;
}
static void size(float value, const char* what) {
    if (!std::isfinite(value) || value < .001f || value > 1e5f)
        refuse(std::string(what) + " is " + number(value) + " metres. It can be from 0.001 to 100000");
}
} // namespace detail
using namespace detail;

glm::mat4 Pose::matrix(glm::vec3 scale) const {
    glm::mat4 out = glm::mat4_cast(turn);
    for (int i = 0; i < 3; ++i)
        out[i] *= scale[i];
    out[3] = glm::vec4(at, 1);
    return out;
}
Pose Pose::inverse() const {
    const auto back = glm::conjugate(turn);
    return {back * -at, back};
}

bool Shape::solid() const {
    return held && !ShapeAccess::get(*this)->MustBeStatic();
}
float Shape::volume() const {
    return solid() ? ShapeAccess::get(*this)->GetVolume() : 0;
}
glm::vec3 Shape::minimum() const {
    const auto* shape = ShapeAccess::get(*this);
    return shape ? to(shape->GetLocalBounds().mMin + shape->GetCenterOfMass()) : glm::vec3(0);
}
glm::vec3 Shape::maximum() const {
    const auto* shape = ShapeAccess::get(*this);
    return shape ? to(shape->GetLocalBounds().mMax + shape->GetCenterOfMass()) : glm::vec3(0);
}
std::uint32_t Shape::triangles() const {
    return held && !solid() ? ShapeAccess::get(*this)->GetStats().mNumTriangles : 0;
}
Shape Shape::scaled(glm::vec3 scale) const {
    if (!held)
        refuse("There is no shape to scale");
    if (!finite(scale) || std::min({std::abs(scale.x), std::abs(scale.y), std::abs(scale.z)}) < 1e-4f)
        refuse("The scale of a shape has to be finite and at least 0.0001 on each axis");
    if (scale == glm::vec3(1))
        return *this;
    const auto* shape = ShapeAccess::get(*this);
    if (!shape->IsValidScale(to(scale)))
        refuse("This shape is round, so it cannot be scaled by " + number(scale.x) + ", " + number(scale.y) + ", " + number(scale.z) +
               ". Use the same factor for all axes, or a hull");
    return ShapeAccess::make(shape->ScaleShape(to(scale)), "The scaled shape");
}
constexpr float longest = 250; // Maximum edge length of a mesh triangle, m. See split().

Shape Shape::moved(const Pose& by) const {
    const auto turn = unit(by.turn);
    if (!held || !finite(by.at) || !turn)
        refuse(held ? "The position or rotation of a moved shape is not finite" : "There is no shape to move");
    return ShapeAccess::make(JPH::RotatedTranslatedShapeSettings(to(by.at), to(*turn), ShapeAccess::get(*this)).Create(), "The moved shape");
}
Shape Shape::balanced(glm::vec3 centre) const {
    if (!held || !finite(centre) || !solid())
        refuse(held ? "balanced() needs a finite position and a shape with a volume" : "There is no shape to balance");
    return ShapeAccess::make(JPH::OffsetCenterOfMassShapeSettings(to(centre) - ShapeAccess::get(*this)->GetCenterOfMass(), ShapeAccess::get(*this)).Create(), "The balanced shape");
}

Shape box(glm::vec3 size, Made material) {
    prepare();
    detail::size(size.x, "The width of a box");
    detail::size(size.y, "The height of a box");
    detail::size(size.z, "The depth of a box");
    if (std::max({size.x, size.y, size.z}) > 2 * longest) { // Converted to a mesh, whose triangles can be split.
        glm::vec3 points[8];
        for (int i = 0; i < 8; ++i)
            points[i] = .5f * size * glm::vec3(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
        const std::uint32_t faces[]{0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6};
        const std::vector<Id> materials(material ? 12 : 0, material.value_or(Id{}));
        return mesh(points, faces, materials);
    }
    const float round = std::min(JPH::cDefaultConvexRadius, .1f * std::min({size.x, size.y, size.z}));
    return ShapeAccess::make(JPH::BoxShapeSettings(to(.5f * size), round, stuff(material)).Create(), "The box");
}
Shape ball(float radius, Made material) {
    prepare();
    size(radius, "The radius of a ball");
    return ShapeAccess::make(JPH::SphereShapeSettings(radius, stuff(material)).Create(), "The ball");
}
Shape capsule(float height, float radius, Made material) {
    prepare();
    size(radius, "The radius of a capsule");
    size(height, "The height of a capsule");
    if (height < 2 * radius)
        refuse("A capsule with a radius of " + number(radius) + " is at least " + number(2 * radius) + " metres high, not " + number(height));
    if (height - 2 * radius < 1e-3f)
        return ball(radius, material);
    return ShapeAccess::make(JPH::CapsuleShapeSettings(.5f * height - radius, radius, stuff(material)).Create(), "The capsule");
}
Shape cylinder(float height, float radius, Made material) {
    prepare();
    size(radius, "The radius of a cylinder");
    size(height, "The height of a cylinder");
    const float round = std::min(JPH::cDefaultConvexRadius, .1f * std::min(height, 2 * radius));
    return ShapeAccess::make(JPH::CylinderShapeSettings(.5f * height, radius, round, stuff(material)).Create(), "The cylinder");
}
Shape hull(std::span<const glm::vec3> points, Made material) {
    prepare();
    JPH::Array<JPH::Vec3> corners;
    glm::vec3 low(1e30f), high(-1e30f);
    for (const auto& p : points) {
        if (!finite(p) || std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) > 1e5f)
            refuse("A point of the hull is not finite, or is more than 100000 metres from the origin");
        low = glm::min(low, p);
        high = glm::max(high, p);
    }
    if (points.size() < 4)
        refuse("A hull needs at least 4 points, not " + std::to_string(points.size()));
    // Of more points than Jolt accepts for a hull, the support points of evenly distributed directions are kept.
    constexpr std::size_t most = JPH::ConvexHullShape::cMaxPointsInHull;
    if (points.size() <= most) {
        for (const auto& p : points)
            corners.push_back(to(p));
    } else {
        std::vector<std::size_t> kept;
        for (std::size_t i = 0; i < most; ++i) {
            const float y = 1 - (2 * float(i) + 1) / float(most), around = 2.39996323f * float(i); // The golden angle.
            const float side = std::sqrt(std::max(0.f, 1 - y * y));
            const glm::vec3 way(side * JPH::Cos(around), y, side * JPH::Sin(around));
            std::size_t best = 0;
            float far = -1e30f;
            for (std::size_t p = 0; p < points.size(); ++p) {
                const float d = points[p].x * way.x + points[p].y * way.y + points[p].z * way.z;
                if (d > far)
                    far = d, best = p;
            }
            if (!std::ranges::contains(kept, best))
                kept.push_back(best);
        }
        for (const auto p : kept)
            corners.push_back(to(points[p]));
    }
    const auto extent = high - low;
    const float smallest = std::min({extent.x, extent.y, extent.z}), largest = std::max({extent.x, extent.y, extent.z});
    if (smallest < 1e-4f)
        refuse("The points of the hull lie in a plane. Give them a thickness, or use a thin box");
    JPH::ConvexHullShapeSettings settings(corners, std::min(JPH::cDefaultConvexRadius, .1f * smallest), stuff(material));
    settings.mHullTolerance = std::min(1e-3f, 1e-3f * largest);
    return ShapeAccess::make(settings.Create(), "The hull");
}
// The precision of contact points decreases with the size of a triangle, which disturbs wheels and characters. Long
// edges are bisected until all are short enough. Triangles that share an edge split it at the same point.
static void split(JPH::VertexList& corners, JPH::IndexedTriangleList& triangles) {
    const auto length = [&](std::uint32_t a, std::uint32_t b) { return (JPH::Vec3(corners[a]) - JPH::Vec3(corners[b])).Length(); };
    float widest = 0;
    for (const auto& t : triangles)
        widest = std::max({widest, length(t.mIdx[0], t.mIdx[1]), length(t.mIdx[1], t.mIdx[2]), length(t.mIdx[2], t.mIdx[0])});
    if (widest <= longest)
        return;
    const float most = std::max(longest, widest / 64);
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> middles;
    for (std::size_t i = 0; i < triangles.size();) {
        const auto t = triangles[i];
        int edge = 0;
        for (int e = 1; e < 3; ++e)
            if (length(t.mIdx[e], t.mIdx[(e + 1) % 3]) > length(t.mIdx[edge], t.mIdx[(edge + 1) % 3]))
                edge = e;
        const auto a = t.mIdx[edge], b = t.mIdx[(edge + 1) % 3], c = t.mIdx[(edge + 2) % 3];
        if (length(a, b) <= most) {
            ++i;
            continue;
        }
        const auto [found, added] = middles.try_emplace(std::minmax(a, b), std::uint32_t(corners.size()));
        if (added) {
            const auto m = .5f * (JPH::Vec3(corners[a]) + JPH::Vec3(corners[b]));
            corners.push_back({m.GetX(), m.GetY(), m.GetZ()});
        }
        triangles[i] = {a, found->second, c, t.mMaterialIndex};
        triangles.push_back({found->second, b, c, t.mMaterialIndex});
    }
}
Shape mesh(std::span<const glm::vec3> points, std::span<const std::uint32_t> indices, std::span<const Id> materials) {
    prepare();
    static std::once_flag once;
    std::call_once(once, [] { JPH::MeshShape::sRegister(); });
    if (indices.empty() || indices.size() % 3)
        refuse("A mesh needs three indices for each triangle, not " + std::to_string(indices.size()) + " in all");
    if (!materials.empty() && materials.size() != indices.size() / 3)
        refuse("The mesh has " + std::to_string(indices.size() / 3) + " triangles and " + std::to_string(materials.size()) + " materials");
    JPH::VertexList corners;
    corners.reserve(JPH::uint(points.size()));
    for (const auto& p : points) {
        if (!finite(p))
            refuse("A point of the mesh is not finite");
        corners.push_back({p.x, p.y, p.z});
    }
    std::vector<std::uint32_t> made;
    auto kinds = list(materials, made, "The mesh");
    JPH::IndexedTriangleList triangles;
    triangles.reserve(JPH::uint(indices.size() / 3));
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        const auto a = indices[i], b = indices[i + 1], c = indices[i + 2];
        if (std::max({a, b, c}) >= points.size())
            refuse("Triangle " + std::to_string(i / 3) + " of the mesh uses point " + std::to_string(std::max({a, b, c})) + ", but there are only " + std::to_string(points.size()));
        triangles.push_back({a, b, c, made.empty() ? 0u : made[i / 3]});
    }
    split(corners, triangles);
    JPH::MeshShapeSettings settings(std::move(corners), std::move(triangles), std::move(kinds));
    if (settings.mIndexedTriangles.empty())
        refuse("No triangle of the mesh has an area");
    return ShapeAccess::make(settings.Create(), "The mesh");
}
Shape heights(std::span<const float> samples, std::uint32_t columns, std::uint32_t rows, float spacing, std::span<const Id> materials) {
    prepare();
    static std::once_flag once;
    std::call_once(once, [] { JPH::HeightFieldShape::sRegister(); });
    if (columns < 2 || rows < 2 || columns > 16385 || rows > 16385 || samples.size() != std::size_t(columns) * rows)
        refuse("The ground has " + std::to_string(samples.size()) + " heights for " + std::to_string(columns) + " columns and " + std::to_string(rows) + " rows, each from 2 to 16385");
    if (!materials.empty() && materials.size() != std::size_t(columns - 1) * (rows - 1))
        refuse("The ground needs one material for each of its " + std::to_string(std::size_t(columns - 1) * (rows - 1)) + " squares, not " + std::to_string(materials.size()));
    size(spacing, "The spacing of the ground");
    std::vector<std::uint32_t> made;
    auto kinds = list(materials, made, "The ground");
    // Jolt height fields are square. Samples outside of the given grid are holes.
    const std::uint32_t side = std::max(4u, (std::max(columns, rows) + 1) / 2 * 2);
    JPH::HeightFieldShapeSettings settings;
    settings.mSampleCount = side;
    settings.mScale = JPH::Vec3(spacing, 1, spacing);
    settings.mHeightSamples.resize(std::size_t(side) * side, JPH::HeightFieldShapeConstants::cNoCollisionValue);
    if (!made.empty())
        settings.mMaterialIndices.resize(std::size_t(side - 1) * (side - 1), 0);
    bool any = false;
    for (std::uint32_t z = 0; z < rows; ++z)
        for (std::uint32_t x = 0; x < columns; ++x) {
            const float height = samples[std::size_t(z) * columns + x];
            if (std::isfinite(height))
                settings.mHeightSamples[std::size_t(z) * side + x] = height, any = true;
            if (!made.empty() && x + 1 < columns && z + 1 < rows)
                settings.mMaterialIndices[std::size_t(z) * (side - 1) + x] = JPH::uint8(made[std::size_t(z) * (columns - 1) + x]);
        }
    if (!any)
        refuse("Every sample of the ground is a hole");
    settings.mMaterials = std::move(kinds);
    settings.mBitsPerSample = std::max(4u, settings.CalculateBitsPerSampleForError(.002f));
    return ShapeAccess::make(settings.Create(), "The ground");
}
Shape compound(std::span<const Part> parts) {
    prepare();
    if (parts.empty())
        refuse("A compound needs at least one part");
    if (parts.size() > 65535)
        refuse("A compound can have up to 65535 parts, not " + std::to_string(parts.size()));
    JPH::StaticCompoundShapeSettings settings;
    for (const auto& part : parts) {
        const auto turn = unit(part.pose.turn);
        if (!part.shape || !finite(part.pose.at) || !turn)
            refuse("Part " + std::to_string(&part - parts.data()) + " of the compound has " + (part.shape ? "a position or rotation that is not finite" : "no shape"));
        settings.AddShape(to(part.pose.at), to(*turn), ShapeAccess::get(part.shape), JPH::uint32(&part - parts.data()));
    }
    if (parts.size() == 1)
        return parts[0].shape.moved(parts[0].pose);
    return ShapeAccess::make(settings.Create(), "The compound");
}
Shape compound(std::initializer_list<Part> parts) {
    return compound(std::span(parts.begin(), parts.size()));
}
} // namespace raysynapse::physics
