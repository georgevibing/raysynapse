#include "water.hpp"
#include "internal.hpp"

#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>

#include <algorithm>

namespace raysynapse::physics {
using namespace detail;
namespace {
constexpr float radiation = .2f; // Damping ratio of heave, roll and pitch. Stands for the waves that a moving body radiates.

bool convex(const JPH::Shape& shape) {
    const auto* inner = &shape;
    while (inner->GetType() == JPH::EShapeType::Decorated)
        inner = static_cast<const JPH::DecoratedShape*>(inner)->GetInnerShape();
    return inner->GetType() == JPH::EShapeType::Convex;
}
// Axis of a capsule or a cylinder, a direction across it and a point on it, relative to the centre of mass. The axis is zero
// for other shapes.
struct Axis {
    JPH::Vec3 along = JPH::Vec3::sZero(), across = JPH::Vec3::sZero(), at = JPH::Vec3::sZero();
};
Axis axis(const JPH::Shape& shape) {
    if (shape.GetSubType() == JPH::EShapeSubType::Capsule || shape.GetSubType() == JPH::EShapeSubType::Cylinder)
        return {JPH::Vec3::sAxisY(), JPH::Vec3::sAxisX()};
    if (shape.GetType() != JPH::EShapeType::Decorated)
        return {};
    auto out = axis(*static_cast<const JPH::DecoratedShape&>(shape).GetInnerShape());
    if (shape.GetSubType() == JPH::EShapeSubType::RotatedTranslated) {
        const auto turn = static_cast<const JPH::RotatedTranslatedShape&>(shape).GetRotation();
        out = {turn * out.along, turn * out.across, turn * out.at};
    } else if (shape.GetSubType() == JPH::EShapeSubType::OffsetCenterOfMass) {
        out.at -= static_cast<const JPH::OffsetCenterOfMassShape&>(shape).GetOffset();
    } else {
        out.at *= static_cast<const JPH::ScaledShape&>(shape).GetScale();
    }
    return out;
}
} // namespace

struct Water::Pool final : Actor {
    WorldData* world;
    WaterSettings s;
    struct In {
        std::uint32_t slot, version;
        float surface; // Height of the surface at the body when it was last evaluated, m.
    };
    std::vector<In> in, next;
    std::vector<Splash> news;
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;

    Pool(WorldData& data, const WaterSettings& settings) : world(&data), s(settings) {
        if (!finite(s.minimum) || !finite(s.maximum) || !(s.minimum.x < s.maximum.x) || !(s.minimum.y < s.maximum.y) || !(s.minimum.z < s.maximum.z))
            refuse("WaterSettings::minimum is not below its maximum on all three axes");
        if (!(s.density > 0) || !finite(s.density))
            refuse("WaterSettings::density is " + number(s.density) + ". It has to be above 0, in kilograms per cubic metre");
        if (!finite(s.flow) || !(s.drag >= 0) || !finite(s.drag) || !(s.spinDrag >= 0) || !finite(s.spinDrag))
            refuse("WaterSettings::flow is not finite, or drag or spinDrag is below 0");
        data.enter(this);
    }
    ~Pool() override {
        if (!world)
            return;
        const std::unique_lock lock(world->guard);
        world->leave(this);
    }
    void leave() override { world = nullptr; }
    void open() override { news.clear(); }
    void shift(glm::vec3 by) override {
        s.minimum += by, s.maximum += by;
        for (auto& one : in)
            one.surface += by.y;
    }

    [[nodiscard]] float wave(float x, float z, double time) const {
        const auto& from = world ? world->origin : glm::vec3(0); // Waves are evaluated in unshifted coordinates.
        const float high = s.waves ? s.waves({x - from.x, z - from.z}, time) : 0;
        return s.maximum.y + (finite(high) ? high : 0);
    }
    [[nodiscard]] bool beside(glm::vec3 at) const { return at.x < s.minimum.x || at.x > s.maximum.x || at.z < s.minimum.z || at.z > s.maximum.z || at.y < s.minimum.y; }

    void resist(float tick) override {
        const double time = double(world->stepCount) * double(tick);
        const float top = s.waves ? JPH::cLargeFloat : s.maximum.y; // The height of a wave is known only where it is evaluated.
        found.Reset();
        struct Moving final : JPH::BroadPhaseLayerFilter {
            bool ShouldCollide(JPH::BroadPhaseLayer layer) const override { return JPH::BroadPhaseLayer::Type(layer) == JPH::BroadPhaseLayer::Type(Kind::moving); }
        } moving;
        struct Carried final : JPH::ObjectLayerFilter {
            std::uint32_t bits;
            explicit Carried(std::uint32_t bits) : bits(bits) {}
            bool ShouldCollide(JPH::ObjectLayer layer) const override { return bits >> gameLayer(layer) & 1; }
        } carried(s.layers.bits);
        world->system.GetBroadPhaseQuery().CollideAABox(JPH::AABox(to(s.minimum), JPH::Vec3(s.maximum.x, top, s.maximum.z)), found, moving, carried);
        std::sort(found.mHits.begin(), found.mHits.end(), [](JPH::BodyID a, JPH::BodyID b) { return a.GetIndex() < b.GetIndex(); });
        next.clear();
        auto old = in.begin();
        const auto out = [&](const In& one) {
            if (one.slot < world->slots.size() && world->slots[one.slot].version == one.version) {
                auto& slot = world->slots[one.slot];
                world->wake(slot); // The body is no longer supported.
                news.push_back({world->handle(one.slot), slot.tag, to(JPH::Vec3(slot.body->GetCenterOfMassPosition())), 0, false});
            }
        };
        for (const auto& id : found.mHits) {
            const auto index = id.GetIndex();
            auto& slot = world->slots[index];
            while (old != in.end() && old->slot < index)
                out(*old++);
            const bool was = old != in.end() && old->slot == index && old->version == slot.version;
            if (old != in.end() && old->slot == index && !was)
                ++old;
            const In* before = was ? &*old++ : nullptr;
            const auto& bounds = slot.body->GetWorldSpaceBounds();
            const auto centre = JPH::Vec3(slot.body->GetCenterOfMassPosition());
            const float surface = wave(centre.GetX(), centre.GetZ(), time);
            if (!slot.body->IsActive()) {
                if (before ? std::abs(surface - before->surface) > .01f : bounds.mMin.GetY() < surface) {
                    world->wake(slot);
                } else {
                    if (before)
                        next.push_back(*before);
                    continue;
                }
            }
            if (const In now{index, slot.version, surface}; carry(slot, bounds, centre, surface, time, tick, !was))
                next.push_back(now);
            else if (before)
                out(*before);
        }
        while (old != in.end())
            out(*old++);
        std::swap(in, next);
    }
    // Returns true when the body is at least partly submerged.
    bool carry(Slot& slot, const JPH::AABox& bounds, JPH::Vec3 centre, float surface, double time, float tick, bool entered) {
        auto& body = *slot.body;
        auto normal = JPH::Vec3::sAxisY();
        if (s.waves) { // Plane through samples below the centre and the four sides of the bounds.
            const auto half = bounds.GetExtent();
            const float x = std::max(.05f, half.GetX()), z = std::max(.05f, half.GetZ());
            const float right = wave(centre.GetX() + x, centre.GetZ(), time), left = wave(centre.GetX() - x, centre.GetZ(), time);
            const float front = wave(centre.GetX(), centre.GetZ() + z, time), back = wave(centre.GetX(), centre.GetZ() - z, time);
            surface = .2f * (surface + right + left + front + back);
            normal = JPH::Vec3((left - right) / (2 * x), 1, (back - front) / (2 * z)).Normalized();
        }
        if (bounds.mMin.GetY() > surface + bounds.GetExtent().Length() || bounds.mMax.GetY() < s.minimum.y)
            return false;
        // Jolt uses the box around a capsule or a cylinder. The box is kept level around the axis, because the shape is the
        // same at every roll angle and the corners of a box that rolls would hold it.
        auto round = axis(*body.GetShape());
        round = {body.GetRotation() * round.along, body.GetRotation() * round.across, body.GetRotation() * round.at};
        auto turn = body.GetRotation();
        auto pose = JPH::Mat44::sRotation(turn); // Relative to the centre of mass.
        float lowest = bounds.mMin.GetY();
        if (const auto level = round.along.Cross(normal); level.LengthSq() > 1e-6f) {
            const auto roll = JPH::Quat::sFromTo(round.across, level.Dot(round.across) < 0 ? -level : level);
            turn = (roll * turn).Normalized();
            pose = JPH::Mat44::sRotationTranslation(turn, round.at - roll * round.at);
            // The world bounds of a cylinder are those of its box and reach too deep when it has rolled.
            lowest = std::max(lowest, centre.GetY() + body.GetShape()->GetWorldSpaceBounds(pose, JPH::Vec3::sOne()).mMin.GetY());
        }
        float all = 0, under = 0;
        JPH::Vec3 middle;
        body.GetShape()->GetSubmergedVolume(pose, JPH::Vec3::sOne(), JPH::Plane::sFromPointAndNormal(JPH::Vec3(0, surface - centre.GetY(), 0), normal), all, under, middle);
        if (!(under > 0) || !(all > 0))
            return false;
        const auto velocity = body.GetPointVelocity(JPH::RVec3(centre + middle));
        const float part = std::min(1.f, under / all);
        if (entered)
            news.push_back({world->handle(body.GetID().GetIndex()), slot.tag, {centre.GetX(), surface, centre.GetZ()}, std::max(0.f, -velocity.GetY()), true});
        if (slot.motion != Motion::moving)
            return true;
        lift(body, turn, round, middle, velocity, part, surface - lowest, tick);
        return true;
    }
    // Buoyancy F and drag as one linearly implicit step of the length h, for the speed v relative to the flow:
    //
    //     (m + h^2 k + h c + d) dv = h (F - m g) - (h^2 k + h c + d) v
    //
    // k is the stiffness of the surface, c its damping and d the drag impulse for each m/s. The same holds for the rotation.
    // The factor on the left is the mass of the body during this step, so contacts with a load are implicit too. At rest
    // F = m g, which is Archimedes' principle. The mass of the water that moves with a body is not modelled.
    //
    // Jolt has one mass for all directions. Sideways, k and c are taken back for the drag and for World::force(), but
    // contacts and joints act on the larger mass.
    //
    // `middle` is the centre of buoyancy relative to the centre of mass, `velocity` the velocity there, `part` the
    // submerged fraction and `low` the depth of the lowest point. `turn` is the rotation of the local bounds and `round` the
    // axis of a capsule or a cylinder in world space, relative to the centre of mass.
    void lift(JPH::Body& body, JPH::Quat turn, const Axis& round, JPH::Vec3 middle, JPH::Vec3 velocity, float part, float low, float tick) {
        auto& motion = *body.GetMotionProperties();
        const auto& shape = *body.GetShape();
        const auto weight = world->system.GetGravity();
        const float pull = weight.Length(), g = pull * motion.GetGravityFactor();
        const auto up = pull > 0 ? weight / -pull : JPH::Vec3::sAxisY();
        const bool moves = motion.GetInverseMass() > 0; // False for a wheel that only turns in place.
        const float mass = moves ? 1 / motion.GetInverseMass() : s.density * shape.GetVolume(), volume = part * shape.GetVolume();
        const float force = s.density * g * volume;
        const auto flow = to(s.flow), own = body.GetLinearVelocity() - flow;
        const float rise = own.Dot(up);
        const auto size = shape.GetLocalBounds().GetSize();
        const auto facing = [&](JPH::Vec3 way) { // Area of the local bounds projected along a direction.
            way = turn.InverseRotate(way).Abs();
            return way.GetX() * size.GetY() * size.GetZ() + way.GetY() * size.GetZ() * size.GetX() + way.GetZ() * size.GetX() * size.GetY();
        };
        // Upper bound of the area in which the body cuts the surface. For a convex body it is also at most three times the
        // submerged volume over the depth, as for a cone.
        const float plan = facing(up), depth = std::max(low, volume / plan);
        const bool whole = part > .9999f;
        const float cut = whole ? 0 : convex(shape) ? std::min(plan, 3 * volume / depth) : plan;
        const float stiff = std::max(0.f, s.density * g * cut); // N/m.
        // The lift of a body that is wholly under water ends at the surface. Spread over the way up as a stiffness, it
        // brings a light body close to the surface in one step and not out of the water.
        const float reach = whole && force > mass * g ? std::max(0.f, force / depth) : stiff;
        const float springs = tick * (tick * reach + 2 * radiation * std::sqrt(stiff * mass)); // h^2 k + h c, kg.
        // Quadratic drag, linearized at the speed that the body has after this step.
        const auto pushed = motion.GetAccumulatedForce(); // World::force() and the forces of other actors, N.
        const float raised = pushed.Dot(up);
        const auto aside = pushed - raised * up;
        float drag = 0; // kg.
        const auto passes = velocity - flow + motion.LockTranslation(aside * (tick / mass) + up * ((tick * (force + raised - mass * g) - springs * rise) / (mass + springs)));
        if (const float speed = passes.Length(); speed > 1e-4f) {
            const float factor = .5f * s.density * s.drag * facing(passes / speed) * part * tick * speed;
            const float bears = mass + springs * square(passes.Dot(up) / speed); // The surface holds only against vertical motion.
            drag = 2 * factor / (1 + std::sqrt(1 + 4 * factor / bears));
        }
        const float heavy = mass + springs + drag;

        // The same for the rotation, in the principal axes of the inertia. Locked axes are those of the world, so a body
        // that has any uses the axes of the world.
        const auto principal = motion.GetInertiaRotation();
        const auto inverse = motion.GetInverseInertiaDiagonal();
        const bool free = (std::uint32_t(motion.GetAllowedDOFs()) >> 3) == 7;
        const auto inner = free ? principal : body.GetRotation().Conjugated();
        const auto frame = body.GetRotation() * inner;
        auto loose = inverse;
        if (!free) {
            const auto masked = body.GetInverseInertia();
            loose = JPH::Vec3(masked(0, 0), masked(1, 1), masked(2, 2)); // 0 for a locked axis.
        }
        const auto spin = frame.InverseRotate(body.GetAngularVelocity()), above = frame.InverseRotate(up), arm = frame.InverseRotate(middle);
        const auto turning = body.GetRotation().InverseRotate(body.GetAngularVelocity()).Abs();
        // Righting stiffness, N m/rad. A round shape has none around its own axis, unless its centre of mass is beside it.
        const auto rolls = frame.InverseRotate(round.along), one = JPH::Vec3::sReplicate(1);
        auto tip = (one - above * above) * force * ((one - rolls * rolls) * middle.Dot(up) + rolls * rolls * round.at.Dot(up));
        auto hold = JPH::Vec3::sReplicate(s.spinDrag * part * tick * mass * square((size.GetX() + size.GetY() + size.GetZ()) / 3));
        for (JPH::uint i = 0; i < 3; ++i) {
            auto side = JPH::Vec3::sZero();
            side.SetComponent(i, 1);
            side = inner.InverseRotate(side);
            auto lever = (side * (.5f * size[i])).Cross(above);
            lever -= rolls * rolls.Dot(lever);
            tip += lever * lever * (stiff / 3);
            const float a = size[(i + 1) % 3], b = size[(i + 2) % 3]; // Quadratic drag, integrated over the sides of the local bounds.
            hold += side * side * (size[i] * (square(a * a) + square(b * b)) * turning[i] * s.density * s.drag * part * tick / 64);
        }
        const auto slows = moves ? (own * mass + aside * tick) * (-drag / (mass + drag)) : own * -drag; // Impulse of the drag, N s.
        auto moment = frame.InverseRotate(middle.Cross(up * (tick * force) + slows));
        auto firm = loose;
        float slowed = 0;
        for (JPH::uint i = 0; i < 3; ++i)
            if (loose[i] > 0) {
                const float spring = std::max(0.f, tip[i]);
                const float resists = tick * (tick * spring + 2 * radiation * std::sqrt(spring / loose[i])) + hold[i] + drag * (arm.LengthSq() - square(arm[i]));
                firm.SetComponent(i, loose[i] / (1 + resists * loose[i]));
                moment.SetComponent(i, moment[i] - resists * spin[i]);
                slowed += resists * loose[i];
            }
        if (!free)
            firm = inverse / (1 + slowed); // One factor keeps the coupling of the free axes. The sum is stable for each of them.

        world->loads.push_back({body.GetID().GetIndex(), motion.GetInverseMass(), inverse});
        if (moves)
            motion.SetInverseMass(1 / heavy);
        motion.SetInverseInertia(firm, principal);
        // Gravity and World::force() act on the raised mass later in the step. The third term takes the excess of gravity
        // back, and `push` what the force lacks sideways.
        const auto push = aside * (tick * springs / (mass + drag));
        body.AddImpulse(up * (tick * force - (springs + drag) * rise + tick * (heavy - mass) * g) - (own - rise * up) * (drag * heavy / (mass + drag)) + push);
        body.AddAngularImpulse(frame * moment);
    }
    static float square(float value) { return value * value; }
    void save(JPH::StateRecorder& to_) const override {
        for (int i = 0; i < 3; ++i)
            to_.Write(s.minimum[i]), to_.Write(s.maximum[i]);
        to_.Write(s.flow.x), to_.Write(s.flow.y), to_.Write(s.flow.z), to_.Write(std::uint32_t(in.size()));
        for (const auto& one : in)
            to_.Write(one.slot), to_.Write(one.version), to_.Write(one.surface);
    }
    void load(JPH::StateRecorder& from) override {
        std::uint32_t count = 0;
        for (int i = 0; i < 3; ++i)
            from.Read(s.minimum[i]), from.Read(s.maximum[i]);
        from.Read(s.flow.x), from.Read(s.flow.y), from.Read(s.flow.z), from.Read(count);
        in.clear(), news.clear();
        for (std::uint32_t i = 0; i < count && !static_cast<const JPH::StreamIn&>(from).IsFailed(); ++i) {
            In one{};
            from.Read(one.slot), from.Read(one.version), from.Read(one.surface);
            in.push_back(one);
        }
    }
};

Water::Water(World& world, const WaterSettings& settings) {
    auto& data = Access::data(world);
    const std::unique_lock lock(data.guard);
    pool = std::make_unique<Pool>(data, settings);
}
Water::~Water() = default;
Water::Water(Water&&) noexcept = default;
Water& Water::operator=(Water&&) noexcept = default;

void Water::level(float height) {
    if (finite(height) && height > pool->s.minimum.y)
        pool->s.maximum.y = height;
    else if (pool->world)
        pool->world->report("Water::level() got " + number(height) + ". The height has to be above WaterSettings::minimum. The level is unchanged");
}
void Water::flow(glm::vec3 velocity) {
    if (finite(velocity))
        pool->s.flow = velocity;
    else if (pool->world)
        pool->world->report("Water::flow() got a velocity that is not finite. The flow is unchanged");
}
float Water::surface(glm::vec3 at) const { return pool->wave(at.x, at.z, seconds()); }
float Water::depth(glm::vec3 at) const { return pool->beside(at) ? 0 : surface(at) - at.y; }
double Water::seconds() const {
    if (!pool->world)
        return 0;
    const auto& world = *pool->world;
    return std::max(0., (double(world.stepCount) - 1 + double(world.blend)) * double(world.settings.tick));
}
std::span<const Splash> Water::splashes() const { return pool->news; }
std::vector<Body> Water::inside() const {
    std::vector<Body> out;
    if (pool->world)
        for (const auto& one : pool->in)
            if (pool->world->slots[one.slot].version == one.version)
                out.push_back(pool->world->handle(one.slot));
    return out;
}
const WaterSettings& Water::settings() const { return pool->s; }
} // namespace raysynapse::physics
