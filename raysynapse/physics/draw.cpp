#include "internal.hpp"

#include "../render/debug-draw.hpp"
#include "../render/debug.hpp"
#include "character.hpp"
#include "vehicle.hpp"
#include "water.hpp"

#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>

#include <algorithm>
#include <cstdio>

namespace raysynapse::physics {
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
// Collects the leaf shapes, each relative to its own centre of mass, with its scale. Jolt provides triangles only for
// leaf shapes.
template <class Leaf> void parts(const JPH::Shape& shape, const Pose& centre, JPH::Vec3 scale, Leaf&& leaf) {
    switch (shape.GetSubType()) {
    case JPH::EShapeSubType::StaticCompound:
        for (const auto& part : static_cast<const JPH::StaticCompoundShape&>(shape).GetSubShapes()) {
            const auto turn = part.GetRotation();
            parts(*part.mShape, centre * Pose{to(scale * part.GetPositionCOM()), to(turn)}, part.mShape->MakeScaleValid(JPH::ScaleHelpers::RotateScale(turn, scale)), leaf);
        }
        return;
    case JPH::EShapeSubType::RotatedTranslated: {
        const auto& moved = static_cast<const JPH::RotatedTranslatedShape&>(shape);
        const auto turn = moved.GetRotation();
        parts(*moved.GetInnerShape(), centre * Pose{glm::vec3(0), to(turn)}, moved.GetInnerShape()->MakeScaleValid(JPH::ScaleHelpers::RotateScale(turn, scale)), leaf);
        return;
    }
    case JPH::EShapeSubType::OffsetCenterOfMass: {
        const auto& moved = static_cast<const JPH::OffsetCenterOfMassShape&>(shape);
        parts(*moved.GetInnerShape(), centre * Pose{to(-(scale * moved.GetOffset())), {1, 0, 0, 0}}, scale, leaf);
        return;
    }
    case JPH::EShapeSubType::Scaled: {
        const auto& scaled = static_cast<const JPH::ScaledShape&>(shape);
        parts(*scaled.GetInnerShape(), centre, scale * scaled.GetScale(), leaf);
        return;
    }
    default:
        leaf(shape, centre, scale);
    }
}
void outline(Pen& pen, const JPH::Shape& shape, const Pose& centre, JPH::Vec3 scale) {
    const auto wide = to(scale.Abs());
    switch (shape.GetSubType()) {
    case JPH::EShapeSubType::Box: {
        const auto h = wide * to(static_cast<const JPH::BoxShape&>(shape).GetHalfExtent());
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
        const float r = wide.x * static_cast<const JPH::SphereShape&>(shape).GetRadius();
        pen.arc(centre, {r, 0, 0}, {0, r, 0}, 0, 2 * half);
        pen.arc(centre, {r, 0, 0}, {0, 0, r}, 0, 2 * half);
        pen.arc(centre, {0, r, 0}, {0, 0, r}, 0, 2 * half);
        return;
    }
    case JPH::EShapeSubType::Capsule:
    case JPH::EShapeSubType::Cylinder: {
        const bool round = shape.GetSubType() == JPH::EShapeSubType::Capsule;
        const float r = wide.x * (round ? static_cast<const JPH::CapsuleShape&>(shape).GetRadius() : static_cast<const JPH::CylinderShape&>(shape).GetRadius());
        const float h = wide.y * (round ? static_cast<const JPH::CapsuleShape&>(shape).GetHalfHeightOfCylinder() : static_cast<const JPH::CylinderShape&>(shape).GetHalfHeight());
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
                if (const auto a = corners[i], b = corners[(i + 1) % count]; a < b) // Each edge is shared by two faces.
                    pen.line(centre * to(scale * hull.GetPoint(a)), centre * to(scale * hull.GetPoint(b)));
        }
        return;
    }
    default: { // Triangles near the camera.
        JPH::Shape::GetTrianglesContext context;
        const auto near = JPH::AABox(to(pen.eye), pen.reach);
        shape.GetTrianglesStart(context, near, to(centre.at), to(centre.turn), scale);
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

glm::vec4 stateColour(const Slot& slot) {
    return slot.trigger                       ? glm::vec4(.2f, 1, .4f, 1)
           : slot.motion == Motion::still     ? glm::vec4(.55f, .55f, .55f, 1)
           : slot.motion == Motion::driven    ? glm::vec4(.7f, .5f, 1, 1)
           : slot.body->IsActive()            ? glm::vec4(1, .8f, .2f, 1)
                                              : glm::vec4(.3f, .6f, 1, 1);
}
// Hash that gives consecutive indices distinct colours.
glm::vec4 numberColour(std::uint32_t number) {
    const float hue = 6 * glm::fract(.08f + .61803399f * float(number));
    return {glm::clamp(glm::abs(hue - 3) - 1, .25f, 1.f), glm::clamp(2 - glm::abs(hue - 2), .25f, 1.f), glm::clamp(2 - glm::abs(hue - 4), .25f, 1.f), 1};
}
// Green to yellow to red.
glm::vec4 warmth(float share) {
    share = glm::clamp(share, 0.f, 1.f);
    return {glm::min(1.f, 2 * share + .2f), glm::min(1.f, 2 - 2 * share), .2f, 1};
}
render::DebugStyle styleOf(const Picture& picture, glm::vec4 colour, bool faces = false) {
    return {.color = colour, .width = picture.width, .fill = faces ? picture.fill : 0, .depth = picture.depth, .channel = picture.channel};
}
std::string words(const char* format, auto... values) {
    char text[128];
    std::snprintf(text, sizeof(text), format, values...);
    return text;
}

struct Brush {
    render::DebugDraw& draws;
    const Picture& picture;
    float reach;
    [[nodiscard]] bool near(glm::vec3 at) const { return glm::length(at - picture.eye) < reach; }

    void solid(const JPH::Shape& whole, const Pose& centre, const render::DebugStyle& style) const { // `centre` is the pose of the centre of mass.
        parts(whole, centre, JPH::Vec3::sOne(), [&](const JPH::Shape& part, const Pose& at, JPH::Vec3 scale) { simple(part, at, scale, style); });
    }
    void simple(const JPH::Shape& shape, const Pose& centre, JPH::Vec3 scale, const render::DebugStyle& style) const {
        const auto wide = to(scale.Abs());
        switch (shape.GetSubType()) {
        case JPH::EShapeSubType::Box: {
            const auto h = wide * to(static_cast<const JPH::BoxShape&>(shape).GetHalfExtent());
            draws.box(-h, h, centre.matrix(), style);
            return;
        }
        case JPH::EShapeSubType::Sphere:
            draws.sphere(centre.at, wide.x * static_cast<const JPH::SphereShape&>(shape).GetRadius(), style);
            return;
        case JPH::EShapeSubType::Capsule: {
            const auto& own = static_cast<const JPH::CapsuleShape&>(shape);
            const glm::vec3 up(0, wide.y * own.GetHalfHeightOfCylinder(), 0);
            draws.capsule(centre * -up, centre * up, wide.x * own.GetRadius(), style);
            return;
        }
        case JPH::EShapeSubType::Cylinder: {
            const auto& own = static_cast<const JPH::CylinderShape&>(shape);
            const glm::vec3 up(0, wide.y * own.GetHalfHeight(), 0);
            draws.cylinder(centre * -up, centre * up, wide.x * own.GetRadius(), style);
            return;
        }
        case JPH::EShapeSubType::ConvexHull: {
            const auto& hull = static_cast<const JPH::ConvexHullShape&>(shape);
            auto faces = style, edges = style;
            faces.width = 0, edges.fill = 0;
            for (JPH::uint face = 0; face < hull.GetNumFaces(); ++face) {
                JPH::uint corners[JPH::ConvexHullShape::cMaxPointsInHull];
                const auto count = std::min(hull.GetFaceVertices(face, JPH::uint(std::size(corners)), corners), JPH::uint(std::size(corners)));
                std::array<glm::vec3, JPH::ConvexHullShape::cMaxPointsInHull> points;
                for (JPH::uint i = 0; i < count; ++i)
                    points[i] = centre * to(scale * hull.GetPoint(corners[i]));
                if (style.fill > 0)
                    draws.polygon(std::span(points).first(count), faces);
                for (JPH::uint i = 0; i < count; ++i)
                    if (corners[i] < corners[(i + 1) % count]) // Each edge is shared by two faces.
                        draws.line(points[i], points[(i + 1) % count], edges);
            }
            return;
        }
        default: { // Triangles near the camera.
            JPH::Shape::GetTrianglesContext context;
            shape.GetTrianglesStart(context, JPH::AABox(to(picture.eye), reach), to(centre.at), to(centre.turn), scale);
            constexpr int most = 256;
            JPH::Float3 corners[3 * most];
            while (const int count = shape.GetTrianglesNext(context, most, corners))
                for (int t = 0; t < count; ++t) {
                    const auto corner = [&](int i) { return glm::vec3(corners[3 * t + i].x, corners[3 * t + i].y, corners[3 * t + i].z); };
                    const auto a = corner(0), b = corner(1), c = corner(2);
                    if (near(glm::clamp(picture.eye, glm::min(a, glm::min(b, c)), glm::max(a, glm::max(b, c)))))
                        draws.triangle(a, b, c, style);
                }
        }
        }
    }

    // Draws the anchor points, the limits and the current value of a joint.
    void joint(const WorldData& world, const Tie& tie) const {
        const auto& one = *tie.constraint->GetBody1();
        const auto& two = *tie.constraint->GetBody2();
        const auto frame = [](const JPH::Body& body, JPH::Mat44Arg own) {
            const auto whole = JPH::Mat44(body.GetCenterOfMassTransform().ToMat44()) * own;
            return Pose{to(whole.GetTranslation()), glm::quat_cast(glm::mat3(to(whole.GetAxisX()), to(whole.GetAxisY()), to(whole.GetAxisZ())))};
        };
        // Pins, ropes and welds have no axes of their own, so the axes of the body are used.
        const auto a = frame(one, tie.constraint->GetConstraintToBody1Matrix()), b = frame(two, tie.constraint->GetConstraintToBody2Matrix());
        if (!near(a.at) && !near(b.at))
            return;
        // Violet, turning red towards the breaking load.
        const auto [push, turn] = WorldData::effort(tie);
        const float share = glm::clamp(std::max(tie.settings.force > 0 ? push / (tie.settings.force * world.settings.tick) : 0,
                                                tie.settings.torque > 0 ? turn / (tie.settings.torque * world.settings.tick) : 0), 0.f, 1.f);
        const auto style = styleOf(picture, glm::mix(glm::vec4(.9f, .3f, 1, 1), glm::vec4(1, .1f, .1f, 1), share));
        auto limit = style, now = style;
        limit.color = {.3f, .9f, .9f, 1}, limit.fill = picture.fill;
        now.width *= 2;
        float size = .25f;
        for (const auto& [body, at] : {std::pair(tie.a, a.at), std::pair(tie.b, b.at)})
            if (const auto* slot = world.find(body)) {
                const auto centre = to(JPH::Vec3(slot->body->GetCenterOfMassPosition()));
                draws.line(centre, at, style);
                size = glm::clamp(.5f * glm::length(centre - at), .08f, .4f);
            }
        draws.cross(a.at, .25f * size, style);
        const glm::vec3 x(1, 0, 0), y(0, 1, 0);
        switch (tie.type) {
        case Tie::Type::hinge: {
            const auto& hinge = static_cast<const JPH::HingeConstraint&>(*tie.constraint);
            draws.line(a * (-size * x), a * (size * x), style);
            if (hinge.HasLimits())
                draws.arc(a.at, a.turn * x, a.turn * glm::angleAxis(hinge.GetLimitsMin(), x) * y, hinge.GetLimitsMax() - hinge.GetLimitsMin(), size, limit);
            draws.line(b.at, b * (size * y), now);
            break;
        }
        case Tie::Type::slider: {
            const auto& slider = static_cast<const JPH::SliderConstraint&>(*tie.constraint);
            if (slider.HasLimits()) {
                const auto low = a * (glm::max(slider.GetLimitsMin(), -reach) * x), high = a * (glm::min(slider.GetLimitsMax(), reach) * x);
                draws.line(low, high, limit).cross(low, .3f * size, limit).cross(high, .3f * size, limit);
            } else
                draws.line(a * (-size * x), a * (size * x), limit);
            draws.cross(b.at, .5f * size, now);
            break;
        }
        case Tie::Type::rope: {
            const auto& rope = static_cast<const JPH::DistanceConstraint&>(*tie.constraint);
            const bool tight = glm::length(b.at - a.at) > .999f * rope.GetMaxDistance();
            draws.line(a.at, b.at, tight ? now : style);
            break;
        }
        case Tie::Type::limb: {
            const auto& limb = static_cast<const JPH::SwingTwistConstraint&>(*tie.constraint);
            // The swing limit is an ellipse in the half angles of the rotation.
            const float e1 = std::sin(.5f * limb.GetNormalHalfConeAngle()), e2 = std::sin(.5f * limb.GetPlaneHalfConeAngle());
            constexpr int parts = 24;
            std::array<glm::vec3, parts> ring;
            for (int i = 0; i < parts; ++i) {
                const float angle = 2 * half * float(i) / parts, qy = e2 * std::cos(angle), qz = e1 * std::sin(angle);
                ring[std::size_t(i)] = a * (size * (glm::quat(std::sqrt(glm::max(0.f, 1 - qy * qy - qz * qz)), 0, qy, qz) * x));
            }
            for (int i = 0; i < parts; ++i) {
                const auto here = ring[std::size_t(i)], next = ring[std::size_t((i + 1) % parts)];
                auto face = limit;
                face.width = 0;
                draws.triangle(a.at, here, next, face).line(here, next, limit);
                if (i % 6 == 0)
                    draws.line(a.at, here, limit);
            }
            draws.line(b.at, b * (1.2f * size * x), now);
            draws.arc(a.at, a.turn * x, a.turn * glm::angleAxis(limb.GetTwistMinAngle(), x) * y, limb.GetTwistMaxAngle() - limb.GetTwistMinAngle(), .5f * size, style);
            draws.line(b.at, b * (.5f * size * y), style);
            break;
        }
        case Tie::Type::weld:
        case Tie::Type::pin:
            draws.line(a.at, b.at, now); // Not visible while the joint holds.
        }
    }
};
std::string nameOf(std::uint32_t id, const auto& list, const char* what) {
    for (const auto& one : list)
        if (one.id.value == id && !one.name.empty())
            return one.name;
    return words("%s %u", what, id);
}
} // namespace

void World::draw(render::DebugDraw& draws, const Picture& picture) const {
    std::vector<WorldData::Question> questions;
    if (data->asking) {
        const std::scoped_lock lock(data->questionGuard);
        questions.swap(data->questions);
    }
    const std::shared_lock lock(data->guard);
    if (!finite(picture.eye) || !(picture.distance > 0) || !draws.enabled())
        return;
    const Brush brush{draws, picture, std::min(picture.distance, 1e5f)};
    // The number of lines is limited: the rarer items are drawn first, then the bodies from near to far.
    if (picture.contacts)
        for (const auto& dot : data->dots)
            if (brush.near(dot.at)) {
                const auto style = styleOf(picture, {1, .3f, .1f, 1});
                draws.cross(dot.at, .05f, style).arrow(dot.at, dot.at + .25f * dot.normal, style);
            }
    if (picture.questions)
        for (const auto& question : questions) {
            const auto style = styleOf(picture, question.found.empty() ? glm::vec4(.5f, .75f, 1, 1) : glm::vec4(1, .35f, .3f, 1));
            for (const auto& dot : question.found)
                draws.cross(dot.at, .06f, style);
            // Skips queries that pass through the camera, which would cover the view.
            const float around = question.shape.solid() ? .5f * glm::length(question.shape.maximum() - question.shape.minimum()) : 0;
            const float along = glm::dot(question.way, question.way);
            const float part = along > 0 ? glm::clamp(glm::dot(picture.eye - question.from, question.way) / along, 0.f, 1.f) : 0;
            if (glm::length(question.from + part * question.way - picture.eye) <= around + .5f)
                continue;
            if (question.shape.solid()) {
                const auto& shape = *ShapeAccess::get(question.shape);
                const Pose start{question.from, question.turn}, end{question.from + question.way, question.turn};
                const auto centre = to(shape.GetCenterOfMass());
                brush.solid(shape, {start * centre, start.turn}, style);
                if (!question.overlap) {
                    brush.solid(shape, {end * centre, end.turn}, style);
                    draws.line(question.from, end.at, style);
                }
            } else if (question.found.empty())
                draws.ray(question.from, question.way, {}, glm::vec3(0), style);
            else
                draws.ray(question.from, question.way, question.found[0].at, question.found[0].normal, style);
        }
    if (picture.joints)
        for (const auto& tie : data->ties)
            if (tie.version)
                brush.joint(*data, tie);

    struct Near {
        float distance;
        std::uint32_t slot;
    };
    std::vector<Near> close;
    const bool all = picture.shapes || picture.centres || picture.speeds || picture.bounds;
    for (std::uint32_t i = 0; i < data->slots.size(); ++i) {
        const auto& slot = data->slots[i];
        if (!slot.version || !(all || data->handle(i) == picture.chosen))
            continue;
        const float distance = (slot.body->GetWorldSpaceBounds().GetClosestPoint(to(picture.eye)) - to(picture.eye)).Length();
        if (distance <= brush.reach)
            close.push_back({distance, i});
    }
    std::ranges::sort(close, {}, [](const Near& one) { return std::pair(one.distance, one.slot); });
    for (const auto& [distance, index] : close) {
        const auto& slot = data->slots[index];
        const auto& shape = *slot.body->GetShape();
        const bool chosen = data->handle(index) == picture.chosen;
        const auto pose = data->smooth(slot);
        const Pose centre{pose * to(shape.GetCenterOfMass()), pose.turn};
        if (picture.shapes || chosen) {
            using enum Picture::Paint;
            auto style = styleOf(picture, picture.paint == layer      ? numberColour(slot.layer.value)
                                          : picture.paint == material ? numberColour(slot.material.value)
                                                                      : stateColour(slot), true);
            if (chosen)
                style.color = glm::vec4(1), style.width *= 2, style.depth = render::DebugDepth::always;
            brush.solid(shape, centre, style);
        }
        const auto velocity = to(slot.body->GetLinearVelocity());
        if (picture.centres || chosen)
            draws.axes(centre.matrix(), .25f, styleOf(picture, glm::vec4(1)));
        if ((picture.speeds || chosen) && glm::length(velocity) > .05f)
            draws.arrow(centre.at, centre.at + .25f * velocity, styleOf(picture, {1, 1, .4f, 1}));
        const auto box = slot.body->GetWorldSpaceBounds();
        if (picture.bounds)
            draws.box(to(box.mMin), to(box.mMax), glm::mat4(1), styleOf(picture, {.4f, .5f, .6f, 1}));
        if (!chosen)
            continue;
        const auto touching = std::ranges::count_if(data->touches, [&](const Touch& touch) { return touch.pair.a == index || touch.pair.b == index; });
        auto text = words("body %u, ", index) + nameOf(slot.material.value, data->settings.materials, "material") + ", " +
                    nameOf(slot.layer.value, data->settings.layers, "layer") + '\n';
        text += slot.trigger ? "trigger" : slot.motion == Motion::still ? "still" : slot.motion == Motion::driven ? "driven" : slot.body->IsActive() ? "awake" : "asleep";
        if (slot.motion == Motion::moving && slot.body->GetMotionProperties()->GetInverseMass() > 0)
            text += words(", %.4g kg", double(1 / slot.body->GetMotionProperties()->GetInverseMass()));
        text += words("\n%.2f m/s, spin %.2f\ntouches %u", double(glm::length(velocity)), double(slot.body->GetAngularVelocity().Length()), unsigned(touching));
        if (slot.tag)
            text += words(", tag %llu", static_cast<unsigned long long>(slot.tag));
        auto style = styleOf(picture, glm::vec4(1));
        style.depth = render::DebugDepth::always;
        draws.text({centre.at.x, box.mMax.GetY() + .25f, centre.at.z}, text, style, 9);
    }
}

void Vehicle::draw(render::DebugDraw& draws, const Picture& picture) const {
    glm::vec3 middle(0);
    float carried = 0;
    for (unsigned i = 0; i < wheels(); ++i)
        middle += wheel(i).pose.at / float(wheels()), carried += wheel(i).load / float(wheels());
    if (!finite(picture.eye) || !(glm::length(middle - picture.eye) < picture.distance))
        return;
    for (unsigned i = 0; i < wheels(); ++i) {
        const auto now = wheel(i);
        const auto& made = settings().wheels[i];
        // A slip angle of 0.2 rad has the same colour as a locked wheel.
        const float slides = std::max(std::abs(now.slip), std::abs(now.slide) * 5);
        const auto style = styleOf(picture, now.touches ? warmth(slides) : glm::vec4(.6f, .6f, .6f, 1), true);
        const glm::vec3 side(.5f * made.width, 0, 0);
        draws.cylinder(now.pose * -side, now.pose * side, made.radius, style);
        if (!now.touches)
            continue;
        draws.cross(now.at, .08f, style);
        if (carried > 0) // 0.5 m is the average load of all wheels.
            draws.arrow(now.at, now.at + now.normal * glm::min(1.5f, .5f * now.load / carried), styleOf(picture, {.4f, .8f, 1, 1}));
    }
    const int in = gear();
    const auto text = words("%.0f km/h, %s", double(speed() * 3.6f), in < 0 ? "reverse" : in == 0 ? "neutral" : words("gear %d", in).c_str()) +
                      words("\n%.0f turns, throttle %.0f%%", double(turns()), double(100 * throttle()));
    draws.text(middle + glm::vec3(0, 1.8f, 0), text, styleOf(picture, glm::vec4(1)), 9);
}

void Character::draw(render::DebugDraw& draws, const Picture& picture) const {
    const auto feet = where();
    if (!finite(picture.eye) || !(glm::length(feet - picture.eye) < picture.distance))
        return;
    const auto& s = settings();
    const glm::vec3 up(0, 1, 0);
    const auto colour = ground().steep ? glm::vec4(1, .4f, .2f, 1) : grounded() ? glm::vec4(.3f, 1, .4f, 1) : glm::vec4(1, .8f, .2f, 1);
    draws.capsule(feet + s.radius * up, feet + (height() - s.radius) * up, s.radius, styleOf(picture, colour, true));
    draws.circle(feet + s.stair * up, up, 1.1f * s.radius, styleOf(picture, {.6f, .6f, .6f, 1})); // Maximum step height.
    if (const auto& below = ground())
        draws.arrow(below.at, below.at + .4f * below.normal, styleOf(picture, colour));
    const auto speed = velocity();
    if (glm::length(speed) > .05f)
        draws.arrow(feet + .5f * height() * up, feet + .5f * height() * up + .25f * speed, styleOf(picture, {1, 1, .4f, 1}));
    draws.text(feet + (height() + .25f) * up, words("%.1f m/s, %s", double(glm::length(glm::vec2(speed.x, speed.z))),
               ground().steep ? "too steep" : !grounded() ? words("%.1f s in the air", double(airborne())).c_str() : crouched() ? "crouched" : "walks"), styleOf(picture, glm::vec4(1)), 9);
}

void Water::draw(render::DebugDraw& draws, const Picture& picture) const {
    if (!finite(picture.eye) || !(picture.distance > 0))
        return;
    const auto& s = settings();
    const float reach = std::min(picture.distance, 100.f);
    const auto low = glm::max(glm::vec2(s.minimum.x, s.minimum.z), glm::vec2(picture.eye.x, picture.eye.z) - reach);
    const auto high = glm::min(glm::vec2(s.maximum.x, s.maximum.z), glm::vec2(picture.eye.x, picture.eye.z) + reach);
    if (!(low.x < high.x && low.y < high.y))
        return;
    constexpr int cells = 32;
    std::array<std::array<glm::vec3, cells + 1>, cells + 1> points;
    for (int z = 0; z <= cells; ++z)
        for (int x = 0; x <= cells; ++x) {
            const auto at = glm::mix(low, high, glm::vec2(x, z) / float(cells));
            const glm::vec3 place(at.x, s.maximum.y, at.y);
            points[std::size_t(z)][std::size_t(x)] = place + glm::vec3(0, surface(place), 0);
        }
    const auto style = styleOf(picture, {.2f, .7f, 1, .7f});
    for (std::size_t z = 0; z <= cells; ++z)
        for (std::size_t x = 0; x <= cells; ++x) {
            if (x < cells)
                draws.line(points[z][x], points[z][x + 1], style);
            if (z < cells)
                draws.line(points[z][x], points[z + 1][x], style);
        }
    if (s.flow != glm::vec3(0))
        draws.arrow(points[cells / 2][cells / 2], points[cells / 2][cells / 2] + s.flow, style);
}

void World::draw(render::DebugLines& lines, const Picture& picture) const {
    const std::shared_lock lock(data->guard);
    if (!finite(picture.eye) || !(picture.distance > 0))
        return;
    Pen pen{lines, picture.eye, std::min(picture.distance, 1e5f)};
    const auto near = [&](glm::vec3 at, float more = 0) { return glm::length(at - pen.eye) < pen.reach + more; };
    if (picture.contacts) // Drawn first because the number of lines is limited.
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
        pen.colour = stateColour(slot);
        const auto pose = data->smooth(slot);
        const auto& shape = *slot.body->GetShape();
        parts(shape, {pose * to(shape.GetCenterOfMass()), pose.turn}, JPH::Vec3::sOne(), [&](const JPH::Shape& part, const Pose& centre, JPH::Vec3 scale) { outline(pen, part, centre, scale); });
    }
}
} // namespace raysynapse::physics
