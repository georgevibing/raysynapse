#include "internal.hpp"

#include "../render/debug.hpp"

#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>

namespace engine::physics {
using namespace detail;
namespace {
struct Pen {
    render::DebugLines& lines;
    glm::vec3 eye;
    float reach;
    glm::vec4 colour{1};
    void line(glm::vec3 a, glm::vec3 b) {
        if (lines.lines().size() < render::DebugLines::capacity)
            lines.line(a, b, colour);
    }
    void arc(const Pose& at, glm::vec3 u, glm::vec3 v, float from, float to) {
        constexpr int parts = 24;
        glm::vec3 last{};
        for (int i = 0; i <= parts; ++i) {
            const float angle = from + (to - from) * float(i) / parts;
            const auto point = at * (u * std::cos(angle) + v * std::sin(angle));
            if (i)
                line(last, point);
            last = point;
        }
    }
};
constexpr float half = 3.14159265f;
void outline(Pen& pen, const JPH::Shape& shape, const Pose& centre) { // From the centre of its mass.
    switch (shape.GetSubType()) {
    case JPH::EShapeSubType::Box: {
        const auto h = to(static_cast<const JPH::BoxShape&>(shape).GetHalfExtent());
        for (int i = 0; i < 8; ++i)
            for (int axis = 0; axis < 3; ++axis)
                if (!(i >> axis & 1)) {
                    const glm::vec3 a(i & 1 ? h.x : -h.x, i & 2 ? h.y : -h.y, i & 4 ? h.z : -h.z);
                    auto b = a;
                    b[axis] = -b[axis];
                    pen.line(centre * a, centre * b);
                }
        return;
    }
    case JPH::EShapeSubType::Sphere: {
        const float r = static_cast<const JPH::SphereShape&>(shape).GetRadius();
        pen.arc(centre, {r, 0, 0}, {0, r, 0}, 0, 2 * half);
        pen.arc(centre, {r, 0, 0}, {0, 0, r}, 0, 2 * half);
        pen.arc(centre, {0, r, 0}, {0, 0, r}, 0, 2 * half);
        return;
    }
    case JPH::EShapeSubType::Capsule:
    case JPH::EShapeSubType::Cylinder: {
        const bool round = shape.GetSubType() == JPH::EShapeSubType::Capsule;
        const float r = round ? static_cast<const JPH::CapsuleShape&>(shape).GetRadius() : static_cast<const JPH::CylinderShape&>(shape).GetRadius();
        const float h = round ? static_cast<const JPH::CapsuleShape&>(shape).GetHalfHeightOfCylinder() : static_cast<const JPH::CylinderShape&>(shape).GetHalfHeight();
        for (const float end : {-h, h}) {
            const Pose there{centre * glm::vec3(0, end, 0), centre.turn};
            pen.arc(there, {r, 0, 0}, {0, 0, r}, 0, 2 * half);
            if (round) {
                pen.arc(there, {r, 0, 0}, {0, end > 0 ? r : -r, 0}, 0, half);
                pen.arc(there, {0, 0, r}, {0, end > 0 ? r : -r, 0}, 0, half);
            }
        }
        for (const glm::vec3 side : {glm::vec3(r, 0, 0), glm::vec3(-r, 0, 0), glm::vec3(0, 0, r), glm::vec3(0, 0, -r)})
            pen.line(centre * (side - glm::vec3(0, h, 0)), centre * (side + glm::vec3(0, h, 0)));
        return;
    }
    case JPH::EShapeSubType::ConvexHull: {
        const auto& hull = static_cast<const JPH::ConvexHullShape&>(shape);
        for (JPH::uint face = 0; face < hull.GetNumFaces(); ++face) {
            JPH::uint corners[JPH::ConvexHullShape::cMaxPointsInHull];
            const auto count = std::min(hull.GetFaceVertices(face, JPH::uint(std::size(corners)), corners), JPH::uint(std::size(corners)));
            for (JPH::uint i = 0; i < count; ++i)
                if (const auto a = corners[i], b = corners[(i + 1) % count]; a < b) // Two faces share an edge.
                    pen.line(centre * to(hull.GetPoint(a)), centre * to(hull.GetPoint(b)));
        }
        return;
    }
    case JPH::EShapeSubType::StaticCompound:
        for (const auto& part : static_cast<const JPH::StaticCompoundShape&>(shape).GetSubShapes())
            outline(pen, *part.mShape, centre * Pose{to(part.GetPositionCOM()), to(part.GetRotation())});
        return;
    case JPH::EShapeSubType::RotatedTranslated: {
        const auto& moved = static_cast<const JPH::RotatedTranslatedShape&>(shape);
        outline(pen, *moved.GetInnerShape(), centre * Pose{glm::vec3(0), to(moved.GetRotation())});
        return;
    }
    default: { // Triangles near the eye.
        JPH::Shape::GetTrianglesContext context;
        const auto near = JPH::AABox(to(pen.eye), pen.reach);
        shape.GetTrianglesStart(context, near, to(centre.at), to(centre.turn), JPH::Vec3::sOne());
        constexpr int most = 256;
        JPH::Float3 corners[3 * most];
        while (const int count = shape.GetTrianglesNext(context, most, corners))
            for (int t = 0; t < count; ++t) {
                const auto corner = [&](int i) { return glm::vec3(corners[3 * t + i].x, corners[3 * t + i].y, corners[3 * t + i].z); };
                const auto a = corner(0), b = corner(1), c = corner(2);
                const auto nearest = glm::clamp(pen.eye, glm::min(a, glm::min(b, c)), glm::max(a, glm::max(b, c)));
                if (glm::dot(nearest - pen.eye, nearest - pen.eye) > pen.reach * pen.reach)
                    continue;
                pen.line(a, b);
                pen.line(b, c);
                pen.line(c, a);
            }
    }
    }
}
} // namespace

void World::draw(render::DebugLines& lines, const Picture& picture) const {
    const std::shared_lock lock(data->guard);
    if (!finite(picture.eye) || !(picture.distance > 0))
        return;
    Pen pen{lines, picture.eye, std::min(picture.distance, 1e5f)};
    const auto near = [&](glm::vec3 at, float more = 0) { return glm::length(at - pen.eye) < pen.reach + more; };
    if (picture.contacts) // First, because there is only room for so many lines.
        for (const auto& dot : data->dots)
            if (near(dot.at)) {
                pen.colour = {1, .3f, .1f, 1};
                pen.line(dot.at - .1f * dot.normal, dot.at + .1f * dot.normal);
            }
    if (picture.joints)
        for (const auto& tie : data->ties) {
            if (!tie.version)
                continue;
            const auto a = to(JPH::Vec3(tie.constraint->GetBody1()->GetCenterOfMassTransform() * tie.constraint->GetConstraintToBody1Matrix().GetTranslation()));
            const auto b = to(JPH::Vec3(tie.constraint->GetBody2()->GetCenterOfMassTransform() * tie.constraint->GetConstraintToBody2Matrix().GetTranslation()));
            if (!near(a))
                continue;
            pen.colour = {.9f, .3f, 1, 1};
            pen.line(data->find(tie.a) ? to(JPH::Vec3(tie.constraint->GetBody1()->GetCenterOfMassPosition())) : a, a);
            pen.line(a, b);
            if (data->find(tie.b))
                pen.line(b, to(JPH::Vec3(tie.constraint->GetBody2()->GetCenterOfMassPosition())));
        }
    if (!picture.shapes)
        return;
    for (const auto& slot : data->slots) {
        if (!slot.version)
            continue;
        const auto box = slot.body->GetWorldSpaceBounds();
        if ((box.GetClosestPoint(to(pen.eye)) - to(pen.eye)).Length() > pen.reach)
            continue;
        pen.colour = slot.trigger                       ? glm::vec4(.2f, 1, .4f, 1)
                     : slot.motion == Motion::still     ? glm::vec4(.55f, .55f, .55f, 1)
                     : slot.motion == Motion::driven    ? glm::vec4(.7f, .5f, 1, 1)
                     : slot.body->IsActive()            ? glm::vec4(1, .8f, .2f, 1)
                                                        : glm::vec4(.3f, .6f, 1, 1);
        const auto pose = data->smooth(slot);
        const auto& shape = *slot.body->GetShape();
        outline(pen, shape, {pose * to(shape.GetCenterOfMass()), pose.turn});
    }
}
} // namespace engine::physics
