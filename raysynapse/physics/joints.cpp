#include "internal.hpp"

#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>

#include <algorithm>
#include <numbers>

namespace raysynapse::physics {
namespace detail {
namespace {
constexpr float pi = std::numbers::pi_v<float>;
JPH::SpringSettings spring(const Spring& s) {
    return {JPH::ESpringMode::FrequencyAndDamping, s.speed, s.damping};
}
void check(const Spring& s, const char* what) {
    if (!(s.speed >= 0 && s.speed <= 30) || !(s.damping >= 0 && s.damping <= 100))
        refuse(std::string("The spring of ") + what + " has a speed of " + number(s.speed) + " and a damping of " + number(s.damping) + ". The speed can be from 0 to 30 Hz, the damping from 0 to 100");
}
void check(float value, const char* what) {
    if (!(value >= 0) || !finite(value))
        refuse(std::string(what) + " is " + number(value) + ". It has to be 0 or more");
}
JPH::Vec3 across(JPH::Vec3 axis) {
    return axis.GetNormalizedPerpendicular();
}
struct Ends {
    JPH::Body *a, *b;
};
Ends ends(WorldData& world, Body a, Body b, const JointSettings& settings) {
    auto* first = world.find(a);
    auto* second = b == Body{} ? nullptr : world.find(b);
    if (!first || (b != Body{} && !second))
        refuse("The joint needs two bodies of this world, or one body and an empty Body for the world itself");
    if (a == b)
        refuse("A body cannot be joined to itself");
    if (first->motion != Motion::moving && (!second || second->motion != Motion::moving))
        refuse("One of the two bodies of a joint has to be Motion::moving");
    check(settings.force, "JointSettings::force");
    check(settings.torque, "JointSettings::torque");
    if (settings.rounds < 0 || settings.rounds > 255)
        refuse("JointSettings::rounds can be from 0 to 255");
    return {first->body, second ? second->body : &JPH::Body::sFixedToWorld};
}
} // namespace
Joint WorldData::addTie(Tie tie) {
    std::uint32_t index = 0;
    if (!freeTies.empty()) {
        index = freeTies.back();
        freeTies.pop_back();
    } else {
        index = std::uint32_t(ties.size());
        ties.emplace_back();
    }
    made = nullptr;
    tie.version = ++versions;
    system.AddConstraint(tie.constraint);
    wakeTie(tie);
    if (tie.b && !tie.settings.touch)
        part(tie.a.slot, tie.b.slot, true);
    ties[index] = std::move(tie);
    return {index, ties[index].version, owner};
}
void WorldData::removeTie(std::uint32_t index) {
    auto& tie = ties[index];
    wakeTie(tie);
    if (tie.b && !tie.settings.touch)
        part(tie.a.slot, tie.b.slot, false);
    system.RemoveConstraint(tie.constraint);
    made = nullptr;
    tie = {};
    freeTies.push_back(index);
}
void WorldData::moveTie(Tie& tie, const JPH::BodyID& body, JPH::Vec3 by) {
    tie.constraint->NotifyShapeChanged(body, by);
    const bool first = tie.constraint->GetBody1()->GetID() == body;
    const auto move = [&](JPH::RVec3& one, JPH::RVec3& two) { (first ? one : two) -= by; };
    switch (tie.type) {
    case Tie::Type::weld: {
        auto& s = static_cast<JPH::FixedConstraintSettings&>(*tie.how);
        return move(s.mPoint1, s.mPoint2);
    }
    case Tie::Type::pin: {
        auto& s = static_cast<JPH::PointConstraintSettings&>(*tie.how);
        return move(s.mPoint1, s.mPoint2);
    }
    case Tie::Type::hinge: {
        auto& s = static_cast<JPH::HingeConstraintSettings&>(*tie.how);
        return move(s.mPoint1, s.mPoint2);
    }
    case Tie::Type::slider: {
        auto& s = static_cast<JPH::SliderConstraintSettings&>(*tie.how);
        return move(s.mPoint1, s.mPoint2);
    }
    case Tie::Type::rope: {
        auto& s = static_cast<JPH::DistanceConstraintSettings&>(*tie.how);
        return move(s.mPoint1, s.mPoint2);
    }
    case Tie::Type::limb: {
        auto& s = static_cast<JPH::SwingTwistConstraintSettings&>(*tie.how);
        return move(s.mPosition1, s.mPosition2);
    }
    }
}
void WorldData::wakeTie(const Tie& tie) {
    for (const auto body : {tie.a, tie.b})
        if (auto* slot = find(body))
            wake(*slot);
}
bool WorldData::joined(std::uint32_t a, std::uint32_t b) const {
    return std::ranges::binary_search(apart, Pair{std::min(a, b), std::max(a, b)});
}
void WorldData::part(std::uint32_t a, std::uint32_t b, bool on) {
    const Pair pair{std::min(a, b), std::max(a, b)};
    const auto at = std::ranges::lower_bound(apart, pair);
    if (on)
        apart.insert(at, pair), ++slots[a].partners, ++slots[b].partners;
    else if (at != apart.end() && *at == pair)
        apart.erase(at), --slots[a].partners, --slots[b].partners;
    sortGroup(a);
    sortGroup(b);
}
WorldData::Effort WorldData::effort(const Tie& tie) {
    float push = 0, turn = 0;
    const auto& c = *tie.constraint;
    switch (tie.type) {
    case Tie::Type::weld: {
        const auto& w = static_cast<const JPH::FixedConstraint&>(c);
        push = w.GetTotalLambdaPosition().Length(), turn = w.GetTotalLambdaRotation().Length();
        break;
    }
    case Tie::Type::pin:
        push = static_cast<const JPH::PointConstraint&>(c).GetTotalLambdaPosition().Length();
        break;
    case Tie::Type::hinge: {
        const auto& h = static_cast<const JPH::HingeConstraint&>(c);
        push = h.GetTotalLambdaPosition().Length();
        const auto side = h.GetTotalLambdaRotation();
        turn = std::sqrt(side[0] * side[0] + side[1] * side[1] + h.GetTotalLambdaRotationLimits() * h.GetTotalLambdaRotationLimits());
        break;
    }
    case Tie::Type::slider: {
        const auto& s = static_cast<const JPH::SliderConstraint&>(c);
        const auto side = s.GetTotalLambdaPosition();
        push = std::sqrt(side[0] * side[0] + side[1] * side[1] + s.GetTotalLambdaPositionLimits() * s.GetTotalLambdaPositionLimits());
        turn = s.GetTotalLambdaRotation().Length();
        break;
    }
    case Tie::Type::rope:
        push = std::abs(static_cast<const JPH::DistanceConstraint&>(c).GetTotalLambdaPosition());
        break;
    case Tie::Type::limb: {
        const auto& l = static_cast<const JPH::SwingTwistConstraint&>(c);
        push = l.GetTotalLambdaPosition().Length();
        turn = std::sqrt(l.GetTotalLambdaTwist() * l.GetTotalLambdaTwist() + l.GetTotalLambdaSwingY() * l.GetTotalLambdaSwingY() + l.GetTotalLambdaSwingZ() * l.GetTotalLambdaSwingZ());
        break;
    }
    }
    return {push, turn};
}
bool WorldData::snapped(const Tie& tie) const {
    const auto [push, turn] = effort(tie);
    const auto& s = tie.settings;
    return (s.force > 0 && push > s.force * settings.tick) || (s.torque > 0 && turn > s.torque * settings.tick);
}
} // namespace detail
using namespace detail;

static Joint tie(WorldData& world, Tie::Type type, Body a, Body b, const JointSettings& settings, JPH::Ref<JPH::TwoBodyConstraint> made) {
    if (settings.rounds) {
        made->SetNumVelocityStepsOverride(JPH::uint(settings.rounds));
        made->SetNumPositionStepsOverride(JPH::uint(std::max(1, settings.rounds / 4)));
    }
    Tie out;
    out.type = type, out.a = a, out.b = b, out.settings = settings;
    out.how = static_cast<JPH::TwoBodyConstraintSettings*>(made->GetConstraintSettings().GetPtr());
    out.constraint = out.how->Create(*made->GetBody1(), *made->GetBody2());
    return world.addTie(std::move(out));
}
Joint World::join(Body a, Body b, const Weld&, const JointSettings& settings) {
    const std::unique_lock lock(data->guard);
    const auto [first, second] = ends(*data, a, b, settings);
    JPH::FixedConstraintSettings s;
    s.mAutoDetectPoint = true;
    return tie(*data, Tie::Type::weld, a, b, settings, s.Create(*first, *second));
}
Joint World::join(Body a, Body b, const Pin& joint, const JointSettings& settings) {
    const std::unique_lock lock(data->guard);
    const auto [first, second] = ends(*data, a, b, settings);
    if (!finite(joint.at))
        refuse("The position of the pin is not finite");
    JPH::PointConstraintSettings s;
    s.mPoint1 = s.mPoint2 = JPH::RVec3(to(joint.at));
    return tie(*data, Tie::Type::pin, a, b, settings, s.Create(*first, *second));
}
Joint World::join(Body a, Body b, const Hinge& joint, const JointSettings& settings) {
    const std::unique_lock lock(data->guard);
    const auto [first, second] = ends(*data, a, b, settings);
    if (!finite(joint.at))
        refuse("The position of the hinge is not finite");
    if (!(joint.lowest <= 0 && joint.highest >= 0))
        refuse("The hinge has limits from " + number(joint.lowest) + " to " + number(joint.highest) + ". They have to include 0, the angle at creation");
    check(joint.spring, "the hinge");
    check(joint.friction, "Hinge::friction");
    JPH::HingeConstraintSettings s;
    s.mPoint1 = s.mPoint2 = JPH::RVec3(to(joint.at));
    s.mHingeAxis1 = s.mHingeAxis2 = to(unit(joint.axis, "The hinge"));
    s.mNormalAxis1 = s.mNormalAxis2 = across(s.mHingeAxis1);
    s.mLimitsMin = std::max(-pi, joint.lowest);
    s.mLimitsMax = std::min(pi, joint.highest);
    s.mLimitsSpringSettings = spring(joint.spring);
    s.mMaxFrictionTorque = joint.friction;
    return tie(*data, Tie::Type::hinge, a, b, settings, s.Create(*first, *second));
}
Joint World::join(Body a, Body b, const Slider& joint, const JointSettings& settings) {
    const std::unique_lock lock(data->guard);
    const auto [first, second] = ends(*data, a, b, settings);
    if (!(joint.lowest <= 0 && joint.highest >= 0))
        refuse("The slider has limits from " + number(joint.lowest) + " to " + number(joint.highest) + ". They have to include 0, the position at creation");
    check(joint.spring, "the slider");
    check(joint.friction, "Slider::friction");
    JPH::SliderConstraintSettings s;
    s.mAutoDetectPoint = true;
    s.SetSliderAxis(to(unit(joint.axis, "The slider")));
    s.mLimitsMin = joint.lowest;
    s.mLimitsMax = joint.highest;
    s.mLimitsSpringSettings = spring(joint.spring);
    s.mMaxFrictionForce = joint.friction;
    return tie(*data, Tie::Type::slider, a, b, settings, s.Create(*first, *second));
}
Joint World::join(Body a, Body b, const Rope& joint, const JointSettings& settings) {
    const std::unique_lock lock(data->guard);
    const auto [first, second] = ends(*data, a, b, settings);
    if (!finite(joint.a) || !finite(joint.b) || !finite(joint.shortest) || !finite(joint.longest))
        refuse("An end or a length of the rope is not finite");
    const float now = (to(joint.a) - to(joint.b)).Length();
    const float longest = joint.longest < 0 ? now : joint.longest;
    if (joint.shortest < 0 || joint.shortest > longest)
        refuse("The rope has a length from " + number(joint.shortest) + " to " + number(longest) + " metres. Rope::shortest has to be 0 or more and not above the longest");
    check(joint.spring, "the rope");
    JPH::DistanceConstraintSettings s;
    s.mPoint1 = JPH::RVec3(to(joint.a));
    s.mPoint2 = JPH::RVec3(to(joint.b));
    s.mMinDistance = joint.shortest;
    s.mMaxDistance = longest;
    s.mLimitsSpringSettings = spring(joint.spring);
    return tie(*data, Tie::Type::rope, a, b, settings, s.Create(*first, *second));
}
Joint World::join(Body a, Body b, const Limb& joint, const JointSettings& settings) {
    const std::unique_lock lock(data->guard);
    const auto [first, second] = ends(*data, a, b, settings);
    if (!finite(joint.at))
        refuse("The position of the limb is not finite");
    if (!(joint.swing >= 0 && joint.swing <= pi) || !(joint.twist >= 0 && joint.twist <= pi) || !(joint.aside <= pi))
        refuse("Limb::swing, aside and twist can be from 0 to 3.14159 radians");
    const auto middle = detail::unit(joint.middle);
    if (!middle || !finite(joint.side))
        refuse("Limb::middle or Limb::side is not finite");
    check(joint.friction, "Limb::friction");
    JPH::SwingTwistConstraintSettings s;
    s.mPosition1 = s.mPosition2 = JPH::RVec3(to(joint.at));
    // Jolt measures the limits from the alignment of both reference frames, which is the middle of the range.
    s.mTwistAxis2 = to(unit(joint.axis, "The limb"));
    const auto side = to(joint.side) - to(joint.side).Dot(s.mTwistAxis2) * s.mTwistAxis2;
    s.mPlaneAxis2 = side.LengthSq() > 1e-8f ? side.Normalized() : across(s.mTwistAxis2);
    s.mTwistAxis1 = to(*middle) * s.mTwistAxis2;
    s.mPlaneAxis1 = to(*middle) * s.mPlaneAxis2;
    s.mPlaneHalfConeAngle = joint.swing; // Half angle towards the plane axis, which is a rotation around the normal.
    s.mNormalHalfConeAngle = joint.aside >= 0 ? joint.aside : joint.swing;
    s.mTwistMinAngle = -joint.twist;
    s.mTwistMaxAngle = joint.twist;
    s.mMaxFrictionTorque = joint.friction;
    return tie(*data, Tie::Type::limb, a, b, settings, s.Create(*first, *second));
}
bool World::remove(Joint joint) {
    const std::unique_lock lock(data->guard);
    if (!data->find(joint))
        return false;
    data->removeTie(joint.slot);
    return true;
}
bool World::alive(Joint joint) const {
    const std::shared_lock lock(data->guard);
    return data->find(joint) != nullptr;
}
bool World::ignore(Body a, Body b, bool on) {
    const std::unique_lock lock(data->guard);
    if (!data->find(a) || !data->find(b) || a == b)
        return false;
    data->part(a.slot, b.slot, on);
    return true;
}
std::uint64_t World::tag(Joint joint) const {
    const std::shared_lock lock(data->guard);
    const auto* found = data->find(joint);
    return found ? found->settings.tag : 0;
}
float World::value(Joint joint) const {
    const std::shared_lock lock(data->guard);
    const auto* found = data->find(joint);
    if (!found)
        return 0;
    if (found->type == Tie::Type::hinge)
        return static_cast<const JPH::HingeConstraint&>(*found->constraint).GetCurrentAngle();
    if (found->type == Tie::Type::slider)
        return static_cast<const JPH::SliderConstraint&>(*found->constraint).GetCurrentPosition();
    return 0;
}
bool World::motor(Joint joint, float speed, float most) {
    const std::unique_lock lock(data->guard);
    auto* found = data->find(joint);
    if (!found)
        return false;
    if (!finite(speed) || !(most >= 0) || !finite(most) || (found->type != Tie::Type::hinge && found->type != Tie::Type::slider)) {
        data->report("motor() needs a hinge or a slider, a finite speed and a finite strength of 0 or more");
        return false;
    }
    if (found->type == Tie::Type::hinge) {
        auto& hinge = static_cast<JPH::HingeConstraint&>(*found->constraint);
        hinge.GetMotorSettings().SetTorqueLimit(most);
        hinge.SetTargetAngularVelocity(speed);
        hinge.SetMotorState(most > 0 ? JPH::EMotorState::Velocity : JPH::EMotorState::Off);
    } else {
        auto& slider = static_cast<JPH::SliderConstraint&>(*found->constraint);
        slider.GetMotorSettings().SetForceLimit(most);
        slider.SetTargetVelocity(speed);
        slider.SetMotorState(most > 0 ? JPH::EMotorState::Velocity : JPH::EMotorState::Off);
    }
    data->wakeTie(*found);
    return true;
}
bool World::aim(Joint joint, float value, float most, Spring spring) {
    const std::unique_lock lock(data->guard);
    auto* found = data->find(joint);
    if (!found)
        return false;
    if (!finite(value) || !(most >= 0) || !finite(most) || !(spring.speed > 0 && spring.speed <= 30) || !(spring.damping >= 0 && spring.damping <= 100) ||
        (found->type != Tie::Type::hinge && found->type != Tie::Type::slider)) {
        data->report("aim() with a value needs a hinge or a slider, a strength of 0 or more, and a spring with a speed above 0 and up to 30 Hz");
        return false;
    }
    if (found->type == Tie::Type::hinge) {
        auto& hinge = static_cast<JPH::HingeConstraint&>(*found->constraint);
        hinge.GetMotorSettings().mSpringSettings = detail::spring(spring);
        hinge.GetMotorSettings().SetTorqueLimit(most);
        hinge.SetTargetAngle(value);
        hinge.SetMotorState(most > 0 ? JPH::EMotorState::Position : JPH::EMotorState::Off);
    } else {
        auto& slider = static_cast<JPH::SliderConstraint&>(*found->constraint);
        slider.GetMotorSettings().mSpringSettings = detail::spring(spring);
        slider.GetMotorSettings().SetForceLimit(most);
        slider.SetTargetPosition(value);
        slider.SetMotorState(most > 0 ? JPH::EMotorState::Position : JPH::EMotorState::Off);
    }
    data->wakeTie(*found);
    return true;
}
bool World::aim(Joint joint, glm::quat turn, float most, Spring spring) {
    const std::unique_lock lock(data->guard);
    auto* found = data->find(joint);
    if (!found)
        return false;
    const auto goal = unit(turn);
    if (!goal || !(most >= 0) || !finite(most) || !(spring.speed > 0 && spring.speed <= 30) || !(spring.damping >= 0 && spring.damping <= 100) || found->type != Tie::Type::limb) {
        data->report("aim() with a rotation needs a limb, a strength of 0 or more, and a spring with a speed above 0 and up to 30 Hz");
        return false;
    }
    auto& limb = static_cast<JPH::SwingTwistConstraint&>(*found->constraint);
    for (auto* motor : {&limb.GetSwingMotorSettings(), &limb.GetTwistMotorSettings()}) {
        motor->mSpringSettings = detail::spring(spring);
        motor->SetTorqueLimit(most);
    }
    const auto state = most > 0 ? JPH::EMotorState::Position : JPH::EMotorState::Off;
    limb.SetSwingMotorState(state);
    limb.SetTwistMotorState(state);
    limb.SetTargetOrientationBS(to(*goal));
    data->wakeTie(*found);
    return true;
}
} // namespace raysynapse::physics
