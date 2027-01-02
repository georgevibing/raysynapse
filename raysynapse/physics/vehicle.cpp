#include "vehicle.hpp"

#include "internal.hpp"

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Vehicle/MotorcycleController.h>
#include <Jolt/Physics/Vehicle/TrackedVehicleController.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#ifdef __clang__
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <numbers>

namespace raysynapse::physics {
using namespace detail;

// Trigonometric functions come from Jolt because those of the standard library differ between platforms.
namespace {
using Type = VehicleSettings::Type;
constexpr float full = 2 * std::numbers::pi_v<float>;
constexpr float rubber = 1.1f; // Friction coefficient of a tyre with a grip of 1 on the default material.

const VehicleSettings& checked(const VehicleSettings& s) {
    const auto inside = [](float value, float low, float high, const char* what) {
        if (!(value >= low && value <= high))
            refuse(std::string(what) + " is " + number(value) + ". It can be from " + number(low) + " to " + number(high));
    };
    if (s.wheels.empty() || s.wheels.size() > 64)
        refuse("A vehicle has 1 to 64 wheels, not " + std::to_string(s.wheels.size()) + ". Add them with VehicleSettings::axle");
    if (s.type == Type::bike && s.wheels.size() < 2)
        refuse("A bike needs at least two wheels, one in front and one behind");
    if (s.type == Type::tracks && (std::ranges::none_of(s.wheels, [](const Wheel& w) { return w.at.x > 0; }) || std::ranges::all_of(s.wheels, [](const Wheel& w) { return w.at.x > 0; })))
        refuse("Tracks need wheels on both sides: some with an x above 0 and some below");
    for (std::size_t i = 0; i < s.wheels.size(); ++i) {
        const auto& w = s.wheels[i];
        const auto name = "Wheel " + std::to_string(i) + ": ";
        if (!finite(w.at))
            refuse(name + "the position is not finite");
        inside(w.radius, .01f, 10, (name + "radius").c_str());
        inside(w.width, .005f, 10, (name + "width").c_str());
        inside(w.steer, -1.5f, 1.5f, (name + "steer").c_str());
        inside(w.drive, 0, 100, (name + "drive").c_str());
        inside(w.brake, 0, 100, (name + "brake").c_str());
        inside(w.hold, 0, 100, (name + "hold").c_str());
        inside(w.grip, 0, 10, (name + "grip").c_str());
        inside(w.travel, .005f, 5, (name + "travel").c_str());
        inside(w.spring, .3f, 20, (name + "spring").c_str());
        inside(w.damping, 0, 5, (name + "damping").c_str());
        inside(w.rake, -1, 1, (name + "rake").c_str());
    }
    inside(s.torque, 0, 1e6f, "VehicleSettings::torque");
    inside(s.idle, 1, 1e5f, "VehicleSettings::idle");
    inside(s.most, s.idle * 1.5f, 1e5f, "VehicleSettings::most");
    if (s.gears.empty())
        refuse("VehicleSettings::gears is empty. A gearbox needs at least one gear");
    for (const float gear : s.gears)
        inside(gear, .01f, 100, "An entry of VehicleSettings::gears");
    inside(s.reverse, .01f, 100, "VehicleSettings::reverse");
    inside(s.axleRatio, .01f, 100, "VehicleSettings::axleRatio");
    inside(s.shift, 0, 10, "VehicleSettings::shift");
    inside(s.drag, 0, 1000, "VehicleSettings::drag");
    inside(s.down, 0, 1000, "VehicleSettings::down");
    inside(s.sway, 0, 100, "VehicleSettings::sway");
    inside(s.steering, .1f, 1000, "VehicleSettings::steering");
    inside(s.lean, .05f, 1.4f, "VehicleSettings::lean");
    inside(s.tilt, .05f, 10, "VehicleSettings::tilt");
    if (s.centre && !finite(*s.centre))
        refuse("VehicleSettings::centre is not finite");
    return s;
}
// Ignores triggers, bodies that the vehicle does not collide with, and layers outside of VehicleSettings::roads.
class Under final : public JPH::BodyFilter {
  public:
    Under(const JPH::Body& own, Layers roads) : own(own), roads(roads.bits) {}
    bool ShouldCollide(const JPH::BodyID& id) const override { return id != own.GetID(); }
    bool ShouldCollideLocked(const JPH::Body& other) const override {
        return !other.IsSensor() && (roads >> gameLayer(other.GetObjectLayer()) & 1) && own.GetCollisionGroup().CanCollide(other.GetCollisionGroup());
    }

  private:
    const JPH::Body& own;
    std::uint32_t roads;
};
// Cylinder cast with rounded edges. On flat ground Jolt's contact point is an arbitrary point along the width of the
// wheel, which causes a sideways pull. This moves it to the point that matches the slope of the ground.
class Tyre final : public JPH::VehicleCollisionTesterCastCylinder {
  public:
    explicit Tyre(JPH::ObjectLayer layer) : VehicleCollisionTesterCastCylinder(layer, 1) {}
    bool Collide(JPH::PhysicsSystem& system, const JPH::VehicleConstraint& vehicle, JPH::uint index, JPH::RVec3Arg from, JPH::Vec3Arg way, const JPH::BodyID& own, JPH::Body*& body,
                 JPH::SubShapeID& part, JPH::RVec3& at, JPH::Vec3& normal, float& length) const override {
        if (!VehicleCollisionTesterCastCylinder::Collide(system, vehicle, index, from, way, own, body, part, at, normal, length))
            return false;
        const auto& wheel = *vehicle.GetWheel(index)->GetSettings();
        const auto axis = JPH::Vec3(vehicle.GetWheelWorldTransform(index, JPH::Vec3::sAxisY(), JPH::Vec3::sAxisX()).GetAxisY());
        // Contact with an edge has a large horizontal normal, so the suspension would act as a brake. Tilting the
        // normal towards the suspension axis approximates the deformation of a tyre.
        const float slope = normal.Dot(-way);
        if (slope < .97f && (slope < .7f || body->GetWorldSpaceSurfaceNormal(part, at).Dot(normal) < .98f))
            normal = (.25f * normal - .75f * way).NormalizedOr(-way);
        const auto out = normal - axis * normal.Dot(axis);
        if (out.LengthSq() > .1f) {
            const float round = std::min(.5f * wheel.mWidth, wheel.mRadius);
            at = from + way * length - out.Normalized() * (wheel.mRadius - round) - normal * round;
        }
        return true;
    }
};
} // namespace

struct Vehicle::Rig final : Actor {
    WorldData* world;
    VehicleSettings s;
    Body body;
    JPH::Ref<JPH::VehicleConstraint> constraint;
    std::unique_ptr<Under> under;
    // Driver input, and the values passed to the controller.
    float throttle = 0, steer = 0, brake = 0, handbrake = 0;
    float turned = 0, gas = 0;
    std::optional<int> chosen;
    bool rolls = false; // No driven wheels.
    float base = 1, mass = 1; // Wheelbase, m, and mass of the body, kg.
    struct Place {
        float droop = 0, steer = 0, spin = 0; // Suspension travel from the top, m, and angles in radians.
    };
    std::vector<Place> before, now;
    std::vector<JPH::Ref<JPH::WheelSettingsWV>> tyres;
    std::vector<float> brakes; // Maximum brake torque of each wheel, N m.
    std::vector<float> holds;  // Torque each tyre could transmit in the last step, N m.
    std::vector<float> grounds; // Friction of the last ground of each wheel, relative to the default material.
    std::vector<glm::vec3> tops, ways; // Attachment points and directions of the suspension.

    Rig(WorldData& data, Body which, const VehicleSettings& settings) : world(&data), s(checked(settings)), body(which) {
        auto* slot = data.find(body);
        if (!slot || slot->motion != Motion::moving || slot->trigger)
            refuse("A vehicle needs a body of this world with Motion::moving");
        make();
        data.enter(this);
    }
    ~Rig() override {
        if (!world)
            return;
        const std::unique_lock lock(world->guard);
        world->leave(this);
        unmake();
    }
    void leave() override {
        unmake();
        world = nullptr;
        body = {};
    }
    void lose() override { // The body was removed.
        if (constraint && world->slots[body.slot].leaving)
            unmake();
    }
    void unmake() {
        if (!constraint)
            return;
        world->system.RemoveStepListener(constraint);
        world->system.RemoveConstraint(constraint);
        constraint = nullptr;
    }

    void make() {
        auto& slot = *world->find(body);
        mass = 1 / slot.body->GetMotionProperties()->GetInverseMass();
        const float weight = mass * std::max(.1f, world->system.GetGravity().Length());
        float front = -1e9f, back = 1e9f, low = 0, side = 0;
        for (const auto& w : s.wheels)
            front = std::max(front, w.at.z), back = std::min(back, w.at.z), low += w.at.y / float(s.wheels.size()), side += w.at.x / float(s.wheels.size());
        base = std::max(.1f, front - back);
        const float radius = s.wheels[0].radius;
        const auto centre = s.centre.value_or(glm::vec3(side, low + (s.type == Type::bike ? .6f : .4f) * radius, .5f * (front + back)));
        world->reshape(slot, slot.shape.balanced(centre));

        slot.body->GetMotionProperties()->SetLinearDamping(0); // Air drag is applied in act().

        JPH::VehicleConstraintSettings v;
        v.mMaxPitchRollAngle = std::min(s.tilt, JPH::JPH_PI);
        const float share = weight / float(s.wheels.size());
        float driven = 0;
        for (const auto& w : s.wheels)
            driven += w.drive;
        const float gravity = weight / mass;
        grounds.resize(s.wheels.size(), 1);
        tops.clear(), ways.clear(), tyres.clear(), brakes.clear(), holds.clear();
        // Weight transfer under braking: the front wheels get a larger share of the brake torque.
        float middle = 0, spread = 1e-3f;
        for (const auto& w : s.wheels)
            middle += w.at.z / float(s.wheels.size());
        for (const auto& w : s.wheels)
            spread += (w.at.z - middle) * (w.at.z - middle) / float(s.wheels.size());
        const float nose = (.95f * (centre.y - low + radius) + centre.z - middle) / spread;
        for (const auto& w : s.wheels) {
            JPH::Ref<JPH::WheelSettings> made;
            if (s.type == Type::tracks) {
                auto* wheel = new JPH::WheelSettingsTV;
                wheel->mLongitudinalFriction = 1.5f * w.grip;
                wheel->mLateralFriction = .8f * w.grip; // Tracks steer by lateral slip.
                made = wheel;
            } else {
                auto* wheel = new JPH::WheelSettingsWV;
                const float size = w.radius * w.radius / .09f;
                wheel->mInertia = std::max(.01f, .9f * size * size * w.width / .2f);
                wheel->mMaxSteerAngle = w.steer;
                // Jolt equalizes the speeds of wheel and ground within one step. A curve that starts at 0 would give
                // friction in every second step only.
                wheel->mLongitudinalFriction.mPoints = {{0, rubber}, {.1f, rubber}, {.4f, .9f}};
                wheel->mMaxBrakeTorque = 1.4f * share * std::max(.3f, 1 + nose * (w.at.z - middle)) * w.radius * w.brake;
                brakes.push_back(wheel->mMaxBrakeTorque);
                holds.push_back(0);
                tyres.push_back(wheel);
                wheel->mMaxHandBrakeTorque = 2 * share * w.radius * w.hold;
                made = wheel;
            }
            // `at` is the position of the wheel at rest, so the compression under the static load is added to the
            // travel.
            const float turn = full * w.spring;
            const float sag = std::min(gravity / (turn * turn), .6f * w.travel);
            const auto down = JPH::Vec3(0, -JPH::Cos(w.rake), JPH::Sin(w.rake));
            made->mPosition = to(w.at) - down * w.travel;
            made->mSuspensionDirection = down;
            made->mSteeringAxis = made->mWheelUp = -down;
            made->mWheelForward = JPH::Vec3(0, JPH::Sin(w.rake), JPH::Cos(w.rake));
            made->mSuspensionMaxLength = w.travel + sag;
            made->mSuspensionMinLength = sag;
            made->mSuspensionSpring = {JPH::ESpringMode::StiffnessAndDamping, share / gravity * turn * turn, 2 * w.damping * turn * share / gravity};
            made->mRadius = w.radius;
            made->mWidth = w.width;
            v.mWheels.push_back(made);
            tops.push_back(to(made->mPosition));
            ways.push_back(to(down));
        }
        // Default: the force in first gear is this fraction of the weight.
        const float torque = s.torque > 0 ? s.torque : (s.type == Type::tracks ? .7f : .6f) * weight * radius / (s.gears[0] * (s.type == Type::tracks ? 6 : s.axleRatio));
        const auto fit = [&](JPH::VehicleEngineSettings& engine, JPH::VehicleTransmissionSettings& box) {
            engine.mMaxTorque = torque;
            engine.mMinRPM = s.idle;
            engine.mMaxRPM = s.most;
            engine.mInertia = .5f * std::max(.05f, torque / 500);
            box.mGearRatios.assign(s.gears.begin(), s.gears.end());
            box.mReverseGearRatios = {-s.reverse};
            box.mSwitchTime = s.shift;
            box.mClutchReleaseTime = .6f * s.shift;
            box.mSwitchLatency = std::max(.1f, s.shift);
            box.mShiftUpRPM = s.idle + .75f * (s.most - s.idle);
            box.mShiftDownRPM = s.idle + .25f * (s.most - s.idle);
            box.mClutchStrength = 10 * std::max(.05f, torque / 500);
        };
        if (s.type == Type::tracks) {
            auto* c = new JPH::TrackedVehicleControllerSettings;
            fit(c->mEngine, c->mTransmission);
            for (int side_ = 0; side_ < 2; ++side_) {
                auto& track = c->mTracks[side_];
                float last = 1e9f;
                for (std::size_t i = 0; i < s.wheels.size(); ++i)
                    if ((s.wheels[i].at.x > 0) == (side_ == 0)) {
                        track.mWheels.push_back(JPH::uint(i));
                        if (s.wheels[i].at.z < last)
                            last = s.wheels[i].at.z, track.mDrivenWheel = JPH::uint(i);
                    }
                track.mInertia = std::max(.1f, 10 * mass / 4000 * radius * radius / .09f);
                track.mMaxBrakeTorque = weight * radius;
            }
            v.mController = c;
        } else {
            JPH::Ref<JPH::WheeledVehicleControllerSettings> c;
            if (s.type == Type::bike) {
                auto* bike = new JPH::MotorcycleControllerSettings;
                bike->mMaxLeanAngle = s.lean;
                bike->mLeanSpringConstant = 5000 * mass / 240;
                bike->mLeanSpringDamping = 1000 * mass / 240;
                c = bike;
            } else {
                c = new JPH::WheeledVehicleControllerSettings;
            }
            fit(c->mEngine, c->mTransmission);
            // Two wheels at the same position along z and on opposite sides form an axle.
            std::vector<bool> used(s.wheels.size());
            for (std::size_t i = 0; i < s.wheels.size(); ++i) {
                if (used[i])
                    continue;
                std::size_t twin = i;
                for (std::size_t k = i + 1; k < s.wheels.size() && twin == i; ++k)
                    if (!used[k] && std::abs(s.wheels[k].at.z - s.wheels[i].at.z) < .02f && (s.wheels[k].at.x - centre.x) * (s.wheels[i].at.x - centre.x) < 0)
                        twin = k;
                used[i] = used[twin] = true;
                const bool left = s.wheels[i].at.x >= s.wheels[twin].at.x;
                const int l = int(left ? i : twin), r = int(left ? twin : i);
                if (twin != i && s.sway > 0)
                    v.mAntiRollBars.push_back({}), v.mAntiRollBars.back().mLeftWheel = l, v.mAntiRollBars.back().mRightWheel = r,
                        v.mAntiRollBars.back().mStiffness = s.sway * share * 4;
                const float power = s.wheels[i].drive + (twin != i ? s.wheels[twin].drive : 0);
                if (!(power > 0))
                    continue;
                JPH::VehicleDifferentialSettings d;
                d.mLeftWheel = twin == i ? -1 : l, d.mRightWheel = twin == i ? int(i) : r;
                d.mLeftRightSplit = twin == i ? 1 : s.wheels[std::size_t(r)].drive / power;
                d.mDifferentialRatio = s.axleRatio;
                d.mEngineTorqueRatio = power / driven;
                c->mDifferentials.push_back(d);
            }
            rolls = driven <= 0;
            if (rolls) // Trailer. Jolt requires a differential; the engine idles.
                c->mDifferentials.push_back({}), c->mDifferentials[0].mLeftWheel = 0;
            v.mController = c;
        }
        unmake();
        constraint = new JPH::VehicleConstraint(*slot.body, v);
        under = std::make_unique<Under>(*slot.body, s.roads);
        const auto layer = slot.body->GetObjectLayer();
        JPH::Ref<JPH::VehicleCollisionTester> tester = new Tyre(layer);
        tester->SetBodyFilter(under.get());
        constraint->SetVehicleCollisionTester(tester);
        constraint->SetCombineFriction([this](JPH::uint wheel, float& along, float& across, const JPH::Body& ground, const JPH::SubShapeID& part) {
            const float friction = material(ground, part).second.friction / WorldData::Surface{}.friction;
            along *= friction, across *= friction;
            grounds[wheel] = friction;
        });
        if (s.type != Type::tracks) {
            std::vector<float> grips;
            for (const auto& w : s.wheels)
                grips.push_back(w.grip);
            static_cast<JPH::WheeledVehicleController*>(constraint->GetController())->SetTireMaxImpulseCallback(
                [grips](JPH::uint wheel, float& along, float& across, float load, float frictionAlong, float frictionAcross, float slip, float slide, float) {
                    // Friction acts against the direction of slip, so a spinning or locked wheel has little lateral
                    // force left.
                    const float sideways = JPH::Tan(std::min(slide, 1.5f)), share = sideways / std::sqrt(sideways * sideways + slip * slip + 1e-6f);
                    const float loose = std::clamp((slip - .2f) / .5f, 0.f, 1.f);
                    along = grips[wheel] * frictionAlong * load;
                    across = grips[wheel] * frictionAcross * load * (1 + (std::max(share, .15f) - 1) * loose);
                });
        }
        world->system.AddConstraint(constraint);
        world->system.AddStepListener(constraint);
        if (now.size() != s.wheels.size()) {
            now.assign(s.wheels.size(), {});
            for (std::size_t i = 0; i < now.size(); ++i)
                now[i].droop = s.wheels[i].travel;
            before = now;
        }
        gears();
    }
    void gears() {
        if (!constraint)
            return;
        auto& box = s.type == Type::tracks ? static_cast<JPH::TrackedVehicleController*>(constraint->GetController())->GetTransmission()
                                           : static_cast<JPH::WheeledVehicleController*>(constraint->GetController())->GetTransmission();
        box.mMode = chosen || rolls ? JPH::ETransmissionMode::Manual : JPH::ETransmissionMode::Auto;
        if (rolls)
            box.Set(0, 0);
        else if (chosen)
            box.Set(std::clamp(*chosen, -1, int(s.gears.size())), 1);
    }
    [[nodiscard]] std::pair<Id, WorldData::Surface> material(const JPH::Body& ground, const JPH::SubShapeID& part) const {
        const auto& slot = world->slots[ground.GetID().GetIndex()];
        const auto made = static_cast<const Stuff*>(ground.GetShape()->GetMaterial(part))->id;
        return {made == Stuff::none ? slot.material : Id(std::uint16_t(made)), world->surface(made, slot)};
    }

    [[nodiscard]] glm::vec3 forward() const { return to(constraint->GetVehicleBody()->GetRotation().RotateAxisZ()); }
    [[nodiscard]] float speed() const {
        return constraint ? glm::dot(forward(), to(constraint->GetVehicleBody()->GetLinearVelocity())) : 0;
    }

    void act(float tick) override {
        if (!constraint)
            return;
        auto& car = *constraint->GetVehicleBody();
        const bool wanted = throttle != 0 || steer != 0 || handbrake != 0;
        if (wanted && !car.IsActive())
            world->bodies().ActivateBody(car.GetID());
        if (!car.IsActive())
            return;
        const float along = speed();
        const float step = s.steering * tick;
        turned = std::clamp(steer, turned - step, turned + step);
        // Throttle against the direction of motion brakes first.
        float go = throttle, stop = brake;
        if (!chosen && go * along < 0 && std::abs(along) > .5f)
            stop = std::max(stop, std::abs(go)), go = 0;
        if (chosen)
            go = std::max(0.f, go);
        if (handbrake > .5f && s.type != Type::tracks)
            go = 0; // Cuts the throttle.

        if (s.type == Type::tracks) {
            auto& c = *static_cast<JPH::TrackedVehicleController*>(constraint->GetController());
            const float bend = std::abs(turned);
            float left = 1, right = 1;
            if (bend > .01f && std::abs(along) < 1.5f && std::abs(go) < .1f) { // Turning in place.
                left = turned > 0 ? 1.f : -1.f, right = -left;
                go = .7f * bend;
            } else if (bend > .01f) {
                (turned > 0 ? right : left) = 1 - .5f * bend;
            }
            c.SetDriverInput(go, left, right, std::max(stop, handbrake));
        } else {
            auto& c = *static_cast<JPH::WheeledVehicleController*>(constraint->GetController());
            float bend = turned;
            if (s.help) {
                // Limits the steering angle to the lateral acceleration that the tyres can hold on their ground, plus a
                // small slip angle.
                const float fast = along * along;
                float widest = 0, hold = 0;
                for (std::size_t i = 0; i < s.wheels.size(); ++i)
                    widest = std::max(widest, std::abs(s.wheels[i].steer)), hold += rubber * s.wheels[i].grip * grounds[i] / float(s.wheels.size());
                const float press = world->system.GetGravity().Length() + s.down * fast / mass; // Weight and downforce for each kilogram, m/s^2.
                if (s.type == Type::car && widest > 0 && fast > 1)
                    bend *= std::min(1.f, (JPH::ATan(base * hold * press / fast) + .06f) / widest);
                // Traction control and ABS: limits both torques to the grip of each tyre in the last step.
                float all = 0;
                for (std::size_t i = 0; i < tyres.size(); ++i) {
                    tyres[i]->mMaxBrakeTorque = std::min(brakes[i], std::max(holds[i], .05f * brakes[i]));
                    if (s.wheels[i].drive > 0)
                        all += holds[i];
                }
                const float push = c.GetEngine().mMaxTorque * std::abs(c.GetTransmission().GetCurrentRatio()) * s.axleRatio;
                if (push > 0)
                    go = std::clamp(go, -std::max(.1f, all / push), std::max(.1f, all / push));
                if (s.type == Type::bike) { // Reduces braking in a lean, which would otherwise make the bike fall.
                    const float upright = std::abs((car.GetRotation() * JPH::Vec3::sAxisX()).GetY());
                    stop *= (1 - .8f * upright) * (1 - .8f * upright);
                }
            }
            c.SetDriverInput(go, bend, stop, handbrake);
        }
        gas = go;
        if (s.drag > 0 || s.down > 0) {
            const auto v = car.GetLinearVelocity();
            car.AddForce(-s.drag * v.Length() * v);
            car.AddForce(car.GetRotation() * JPH::Vec3(0, -s.down * v.LengthSq(), 0));
        }
    }
    void after(float tick) override {
        before = now;
        if (!constraint)
            return;
        const auto& wheels = constraint->GetWheels();
        for (std::size_t i = 0; i < now.size(); ++i) {
            const auto& wheel = *wheels[JPH::uint(i)];
            now[i].droop = wheel.GetSuspensionLength();
            now[i].steer = wheel.GetSteerAngle();
            now[i].spin += wheel.GetAngularVelocity() * tick;
            if (std::abs(now[i].spin) > 100) { // Wraps the angle to keep its precision.
                const float away = full * std::floor(now[i].spin / full);
                now[i].spin -= away, before[i].spin -= away;
            }
        }
        for (std::size_t i = 0; i < tyres.size(); ++i) {
            const auto& wheel = *static_cast<const JPH::WheelWV*>(wheels[JPH::uint(i)]);
            holds[i] = wheel.HasContact() ? .9f * s.wheels[i].grip * wheel.mCombinedLongitudinalFriction * wheel.GetSuspensionLambda() / tick * s.wheels[i].radius : 0;
        }
        auto& slot = world->slots[body.slot];
        if (slot.body->IsActive())
            world->track(body.slot);
    }
    [[nodiscard]] WheelState wheel(std::size_t i) const {
        WheelState out;
        const auto* slot = world ? world->find(body) : nullptr;
        if (!slot || i >= now.size())
            return out;
        const float t = world->blend;
        const auto mix = [t](float a, float b) { return a + (b - a) * t; };
        const Pose hung{tops[i] + ways[i] * mix(before[i].droop, now[i].droop),
                        glm::angleAxis(mix(before[i].steer, now[i].steer), -ways[i]) * glm::angleAxis(s.wheels[i].rake, glm::vec3(-1, 0, 0)) *
                            glm::angleAxis(mix(before[i].spin, now[i].spin), glm::vec3(1, 0, 0))};
        out.pose = world->smooth(*slot) * hung;
        if (!constraint)
            return out;
        const auto& wheel = *constraint->GetWheel(JPH::uint(i));
        out.spin = wheel.GetAngularVelocity();
        const auto ground = wheel.GetContactBodyID();
        if (!wheel.HasContact() || !world->slots[ground.GetIndex()].version)
            return out;
        out.touches = true;
        out.at = to(JPH::Vec3(wheel.GetContactPosition()));
        out.normal = to(wheel.GetContactNormal());
        out.ground = world->handle(ground.GetIndex());
        out.material = material(*world->slots[ground.GetIndex()].body, wheel.GetContactSubShapeID()).first;
        out.load = wheel.GetSuspensionLambda() / world->settings.tick;
        if (s.type != Type::tracks) {
            const auto& tyre = static_cast<const JPH::WheelWV&>(wheel);
            const float rim = out.spin * s.wheels[i].radius, along = speed();
            out.slip = std::clamp(std::abs(rim - along) / std::max(2.f, std::max(std::abs(rim), std::abs(along))), 0.f, 1.f);
            out.slide = std::abs(along) + std::abs(rim) > .5f ? tyre.mLateralSlip : 0;
        }
        return out;
    }
    [[nodiscard]] JPH::Constraint* tie() const override { return constraint; }
    void save(JPH::StateRecorder& out) const override {
        for (const float value : {throttle, steer, brake, handbrake, turned, gas})
            out.Write(value);
        out.Write(chosen.value_or(99));
        for (const auto& list : {before, now})
            for (const auto& place : list)
                out.Write(place.droop), out.Write(place.steer), out.Write(place.spin);
        for (const float value : holds)
            out.Write(value);
        for (const float value : grounds)
            out.Write(value);
    }
    void load(JPH::StateRecorder& in) override {
        for (float* value : {&throttle, &steer, &brake, &handbrake, &turned, &gas})
            in.Read(*value);
        int gear = 0;
        in.Read(gear);
        chosen = gear == 99 ? std::nullopt : std::optional(gear);
        for (auto* list : {&before, &now})
            for (auto& place : *list)
                in.Read(place.droop), in.Read(place.steer), in.Read(place.spin);
        for (float& value : holds)
            in.Read(value);
        for (float& value : grounds) {
            in.Read(value);
            if (static_cast<const JPH::StreamIn&>(in).IsFailed()) // The save is from a version without this list.
                value = 1;
        }
    }
};

Vehicle::Vehicle(World& world, Body body, const VehicleSettings& settings) {
    auto& data = Access::data(world);
    const std::unique_lock lock(data.guard);
    rig = std::make_unique<Rig>(data, body, settings);
}
Vehicle::~Vehicle() = default;
Vehicle::Vehicle(Vehicle&&) noexcept = default;
Vehicle& Vehicle::operator=(Vehicle&&) noexcept = default;

void Vehicle::drive(float throttle, float steer, float brake, float handbrake) {
    if (!finite(throttle) || !finite(steer) || !finite(brake) || !finite(handbrake)) {
        if (rig->world)
            rig->world->report("Vehicle::drive() got a value that is not finite. The input is unchanged");
        return;
    }
    rig->throttle = std::clamp(throttle, -1.f, 1.f), rig->steer = std::clamp(steer, -1.f, 1.f);
    rig->brake = std::clamp(brake, 0.f, 1.f), rig->handbrake = std::clamp(handbrake, 0.f, 1.f);
}
void Vehicle::gear(std::optional<int> gear) {
    rig->chosen = gear;
    rig->gears();
}
unsigned Vehicle::wheels() const {
    return unsigned(rig->now.size());
}
Vehicle::WheelState Vehicle::wheel(unsigned index) const {
    return rig->wheel(index);
}
float Vehicle::speed() const {
    return rig->speed();
}
float Vehicle::turns() const {
    if (!rig->constraint)
        return 0;
    const auto* c = rig->constraint->GetController();
    return rig->s.type == Type::tracks ? static_cast<const JPH::TrackedVehicleController*>(c)->GetEngine().GetCurrentRPM()
                                       : static_cast<const JPH::WheeledVehicleController*>(c)->GetEngine().GetCurrentRPM();
}
int Vehicle::gear() const {
    if (!rig->constraint)
        return 0;
    const auto* c = rig->constraint->GetController();
    return rig->s.type == Type::tracks ? static_cast<const JPH::TrackedVehicleController*>(c)->GetTransmission().GetCurrentGear()
                                       : static_cast<const JPH::WheeledVehicleController*>(c)->GetTransmission().GetCurrentGear();
}
float Vehicle::throttle() const {
    return rig->gas;
}
bool Vehicle::grounded() const {
    return rig->constraint && std::ranges::any_of(rig->constraint->GetWheels(), [](const JPH::Wheel* wheel) { return wheel->HasContact(); });
}
bool Vehicle::toppled() const {
    if (!rig->constraint)
        return false;
    const auto& car = *rig->constraint->GetVehicleBody();
    return (car.GetRotation() * JPH::Vec3::sAxisY()).GetY() < .5f && car.GetLinearVelocity().Length() < 1;
}
void Vehicle::right() {
    if (!rig->world)
        return;
    const std::unique_lock lock(rig->world->guard);
    if (!rig->constraint)
        return;
    auto& slot = rig->world->slots[rig->body.slot];
    auto ahead = rig->forward();
    ahead.y = 0;
    if (glm::dot(ahead, ahead) < 1e-4f)
        ahead = {0, 0, 1};
    ahead = glm::normalize(ahead);
    // Keeps the centre of mass, raised as far as the wheels need to clear the ground.
    const auto id = slot.body->GetID();
    const auto middle = to(JPH::Vec3(slot.body->GetCenterOfMassPosition()));
    const auto half = JPH::ATan2(ahead.x, ahead.z) * .5f;
    const glm::quat turn(JPH::Cos(half), 0, JPH::Sin(half), 0);
    float low = 0;
    for (const auto& wheel : rig->s.wheels)
        low = std::min(low, wheel.at.y - wheel.radius);
    const auto centre = to(slot.body->GetShape()->GetCenterOfMass());
    const auto at = middle - turn * centre + glm::vec3(0, centre.y - low, 0);
    auto& bodies = rig->world->bodies();
    bodies.SetPositionAndRotation(id, JPH::RVec3(to(at)), to(turn), JPH::EActivation::Activate);
    bodies.SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    slot.before = slot.now = {at, turn};
    slot.placed = true;
    rig->world->track(rig->body.slot);
}
Body Vehicle::body() const {
    return rig->body;
}
const VehicleSettings& Vehicle::settings() const {
    return rig->s;
}
void Vehicle::settings(const VehicleSettings& settings) {
    if (!rig->world)
        return;
    const std::unique_lock lock(rig->world->guard);
    if (checked(settings).wheels.size() != rig->s.wheels.size())
        refuse("The new settings have " + std::to_string(settings.wheels.size()) + " wheels and the vehicle has " + std::to_string(rig->s.wheels.size()) + ". The number cannot change. Create a new Vehicle");
    rig->s = settings;
    if (rig->constraint)
        rig->make();
}
} // namespace raysynapse::physics
