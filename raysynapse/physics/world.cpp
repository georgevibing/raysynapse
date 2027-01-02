#include "internal.hpp"
#include "threads.hpp"
#include "../render/profile.hpp"

#include <Jolt/Core/JobSystemSingleThreaded.h>
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
#include <Jolt/Core/JobSystemThreadPool.h>
#define RAYSYNAPSE_PHYSICS_THREADS 1
#else
#define RAYSYNAPSE_PHYSICS_THREADS 0
#endif
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/DecoratedShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <ranges>
#include <thread>

namespace raysynapse::physics {
namespace detail {
namespace {
constexpr float farthest = 1e7f;  // Limit of a coordinate, m. A float has a resolution of 1 m there.
constexpr float lightest = 1e-9f; // Kilograms. Keeps the inertia of small shapes in the normal range of a float.

// Assigned only to bodies with a group or a joint: bodies of one group and the two bodies of a joint do not collide.
class Groups final : public JPH::GroupFilter {
  public:
    explicit Groups(const WorldData& world) : world(world) {}
    bool CanCollide(const JPH::CollisionGroup& a, const JPH::CollisionGroup& b) const override {
        if (a.GetGroupFilter() != b.GetGroupFilter())
            return true;
        return (!a.GetGroupID() || a.GetGroupID() != b.GetGroupID()) && !world.joined(a.GetSubGroupID(), b.GetSubGroupID());
    }

  private:
    const WorldData& world;
};
// Stack allocator for one step. The block grows to the largest use so far; a step that needs more falls back to the
// heap.
class Scratch final : public JPH::TempAllocator {
  public:
    void* Allocate(JPH::uint size) override {
        if (!size)
            return nullptr;
        size = (size + 15u) & ~15u;
        const auto at = used;
        used += size;
        most = std::max(most, used);
        return used <= room ? piece.get() + at : JPH::AlignedAllocate(size, 16);
    }
    void Free(void* address, JPH::uint size) override {
        if (!address)
            return;
        size = (size + 15u) & ~15u;
        if (used > room)
            JPH::AlignedFree(address);
        used -= size;
    }
    void fit() { // Called between two steps, when nothing is allocated.
        if (most <= room)
            return;
        room = most + most / 4;
        piece.reset(); // Freed first to limit the peak memory.
        piece.reset(static_cast<std::byte*>(JPH::AlignedAllocate(room, 16)));
    }

  private:
    struct Give {
        void operator()(std::byte* bytes) const { JPH::AlignedFree(bytes); }
    };
    std::unique_ptr<std::byte, Give> piece;
    std::size_t room = 0, used = 0, most = 0;
};
std::uint32_t nextOwner() {
    static std::atomic<std::uint32_t> count{0};
    return ++count;
}
int threads(int wanted) {
    if (!RAYSYNAPSE_PHYSICS_THREADS)
        return 0;
    if (wanted >= 0)
        return std::min(wanted, 63);
    return std::clamp(int(std::thread::hardware_concurrency()) / 2 - 1, 0, 7); // Half the cores, to leave room for rendering and game threads.
}
Settings checked(Settings s) {
    if (!finite(s.gravity))
        refuse("Settings::gravity is not finite");
    if (!(s.tick >= 1 / 480.f && s.tick <= 1 / 20.f))
        refuse("Settings::tick is " + number(s.tick) + " seconds. It can be from 1/480 to 1/20");
    if (s.mostSteps < 1 || s.mostSteps > 100)
        refuse("Settings::mostSteps can be from 1 to 100");
    if (s.bodies < 1 || s.bodies > 1u << 20)
        refuse("Settings::bodies can be from 1 to 1048576");
    if (s.contacts > 1u << 20)
        refuse("Settings::contacts can be up to 1048576");
    if (s.solver < 2 || s.solver > 255 || s.correct < 1 || s.correct > 255)
        refuse("Settings::solver can be from 2 to 255 and Settings::correct from 1 to 255");
    if (!(s.hitSpeed >= 0) || !finite(s.hitSpeed))
        refuse("Settings::hitSpeed is " + number(s.hitSpeed) + ". It has to be 0 or more, in metres per second");
    if (!(s.scale >= .01f && s.scale <= 100))
        refuse("Settings::scale is " + number(s.scale) + " metres. It can be from 0.01 to 100");
    if (!s.contacts)
        s.contacts = std::min(32768u, 4 * s.bodies + 256);
    return s;
}
std::string named(const std::string& name, Id id) {
    return name.empty() ? std::to_string(id.value) : "\"" + name + "\"";
}
// Mass of a shape from the densities of the materials of its parts.
double weigh(const WorldData& world, const JPH::Shape& shape, std::uint32_t fallback) {
    const auto density = [&](std::uint32_t id) {
        return double(id < world.surfaces.size() ? world.surfaces[id].density : WorldData::Surface{}.density);
    };
    if (shape.GetType() == JPH::EShapeType::Convex) {
        const auto id = static_cast<const Stuff*>(shape.GetMaterial(JPH::SubShapeID()))->id;
        return double(shape.GetVolume()) * density(id == Stuff::none ? fallback : id);
    }
    if (shape.GetSubType() == JPH::EShapeSubType::StaticCompound) {
        double sum = 0;
        for (const auto& part : static_cast<const JPH::StaticCompoundShape&>(shape).GetSubShapes())
            sum += weigh(world, *part.mShape, fallback);
        return sum;
    }
    if (shape.GetType() == JPH::EShapeType::Decorated) {
        const auto& inner = *static_cast<const JPH::DecoratedShape&>(shape).GetInnerShape();
        const double was = double(inner.GetVolume());
        return was > 0 ? weigh(world, inner, fallback) * double(shape.GetVolume()) / was : 0;
    }
    return double(shape.GetVolume()) * density(fallback);
}
Pose poseOf(const JPH::Body& body) {
    return {to(JPH::Vec3(body.GetPosition())), to(body.GetRotation())};
}
bool finite(const Pose& pose) {
    return detail::finite(pose.at) && detail::finite(pose.turn) && std::max({std::abs(pose.at.x), std::abs(pose.at.y), std::abs(pose.at.z)}) < farthest;
}
// Jolt replaces an inertia below 1e-6 kg m^2 by that of a ball with a radius of 1 m. This sets the inertia of such a body
// from a multiple that is large enough.
void balance(JPH::MotionProperties& motion, JPH::MassProperties properties) {
    float sum = 0;
    for (JPH::uint i = 0; i < 3; ++i)
        sum += properties.mInertia.GetColumn3(i).LengthSq();
    if (!(sum > 0 && sum < 4e-12f) || !(std::uint32_t(motion.GetAllowedDOFs()) >> 3))
        return;
    const float scale = 1 / std::sqrt(sum);
    properties.mInertia *= scale;
    JPH::Mat44 turn;
    JPH::Vec3 principal;
    if (properties.DecomposePrincipalMomentsOfInertia(turn, principal))
        motion.SetInverseInertia(principal.Reciprocal() * scale, turn.GetQuaternion());
}
Pose between(const Pose& a, const Pose& b, float part) {
    if (part >= 1)
        return b;
    const float way = glm::dot(a.turn, b.turn) < 0 ? -part : part; // Shortest arc.
    glm::quat turn(a.turn.w * (1 - part) + b.turn.w * way, a.turn.x * (1 - part) + b.turn.x * way,
                   a.turn.y * (1 - part) + b.turn.y * way, a.turn.z * (1 - part) + b.turn.z * way);
    return {a.at + (b.at - a.at) * part, unit(turn).value_or(b.turn)};
}
} // namespace

WorldData::WorldData(const Settings& wanted) : settings(checked(wanted)), owner(nextOwner()) {
    prepare();
    for (const auto& m : settings.materials) {
        if (m.id.value > 4095)
            refuse("Material " + named(m.name, m.id) + " has a number above 4095");
        if (!(m.friction >= 0 && m.friction <= 10) || !(m.bounce >= 0 && m.bounce <= 1) || !(m.density > 0 && m.density < 1e6f))
            refuse("Material " + named(m.name, m.id) + " needs a friction from 0 to 10, a bounce from 0 to 1 and a density above 0");
        if (std::ranges::count(settings.materials, m.id, &Material::id) > 1)
            refuse("Two materials have the number " + std::to_string(m.id.value));
        if (surfaces.size() <= m.id.value)
            surfaces.resize(m.id.value + std::size_t(1));
        surfaces[m.id.value] = {m.friction, m.bounce, m.density};
    }
    for (const auto& l : settings.layers) {
        if (l.id.value > 31)
            refuse("Layer " + named(l.name, l.id) + " has a number above 31");
        if (std::ranges::count(settings.layers, l.id, &Layer::id) > 1)
            refuse("Two layers have the number " + std::to_string(l.id.value));
        for (const auto other : l.ignores) {
            if (!std::ranges::contains(settings.layers, other, &Layer::id))
                refuse("Layer " + named(l.name, l.id) + " ignores layer " + std::to_string(other.value) + ", which is not in the list");
            ignores[l.id.value] |= 1u << other.value;
            ignores[other.value] |= 1u << l.id.value;
        }
    }
    slots.resize(settings.bodies);
    sequences.resize(settings.bodies);
    groups = new Groups(*this);
    system.Init(settings.bodies, 0, 4 * settings.contacts, settings.contacts, *this, *this, *this);
    system.SetGravity(to(settings.gravity));
    system.SetContactListener(this);
    auto rules = system.GetPhysicsSettings();
    // Jolt's tolerances are for bodies of about 1 m. Speeds scale with the square root of the length, as in a fall.
    const float scale = settings.scale, pace = std::sqrt(scale);
    rules.mPenetrationSlop = .005f * scale; // Allowed penetration depth, m.
    rules.mSpeculativeContactDistance *= scale;
    rules.mManifoldTolerance *= scale;
    rules.mMaxPenetrationDistance *= scale;
    rules.mBodyPairCacheMaxDeltaPositionSq *= scale * scale;
    rules.mContactPointPreserveLambdaMaxDistSq *= scale * scale;
    rules.mMinVelocityForRestitution *= pace;
    rules.mPointVelocitySleepThreshold *= pace;
    rules.mNumVelocitySteps = JPH::uint(settings.solver);
    rules.mNumPositionSteps = JPH::uint(settings.correct);
    system.SetPhysicsSettings(rules);
    scratch = std::make_unique<Scratch>();
#if RAYSYNAPSE_PHYSICS_THREADS
    if (const int count = threads(settings.threads)) {
        auto pool = std::make_unique<JPH::JobSystemThreadPool>();
        if (settings.urgent)
            pool->SetThreadInitFunction([this](int) { urgent += goFirst(); });
        // The ring buffer needs room for finished jobs that a late thread has not released yet, in addition to the
        // active ones.
        pool->Init(2 * JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, count);
        jobs = std::move(pool);
    }
#endif
    if (!jobs)
        jobs = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
    settings.threads = threads(settings.threads);
}
WorldData::~WorldData() {
    while (!actors.empty()) {
        auto* actor = actors.back();
        actors.pop_back();
        actor->leave();
    }
    for (std::uint32_t i = 0; i < ties.size(); ++i)
        if (ties[i].version)
            system.RemoveConstraint(ties[i].constraint);
    ties.clear();
    auto& interface = bodies();
    for (auto& slot : slots)
        if (slot.version) {
            const auto id = slot.body->GetID();
            interface.RemoveBody(id);
            interface.DestroyBody(id);
        }
}
void WorldData::report(std::string problem) {
    if (problemList.size() >= 64 || std::ranges::contains(problemList, problem))
        return;
    std::fprintf(stderr, "Physics: %s\n", problem.c_str());
    problemList.push_back(std::move(problem));
}
Slot* WorldData::find(Body body) {
    if (!body || body.owner != owner || body.slot >= slots.size() || slots[body.slot].version != body.version)
        return nullptr;
    return &slots[body.slot];
}
Tie* WorldData::find(Joint joint) {
    if (!joint || joint.owner != owner || joint.slot >= ties.size() || ties[joint.slot].version != joint.version)
        return nullptr;
    return &ties[joint.slot];
}
Pose WorldData::smooth(const Slot& slot) const {
    return between(slot.before, slot.now, blend);
}
WorldData::Surface WorldData::surface(std::uint32_t id, const Slot& slot) const {
    if (id == Stuff::none)
        id = slot.material.value;
    return id < surfaces.size() ? surfaces[id] : Surface{};
}
void WorldData::track(std::uint32_t index) {
    auto& slot = slots[index];
    if (!slot.pending)
        slot.pending = true, pending.push_back(index);
}
void WorldData::wake(Slot& slot) {
    if (slot.motion != Motion::still)
        bodies().ActivateBody(slot.body->GetID());
}
// The contact cache of the old shape is invalid. Jolt is told at the start of the next step instead of here, because a
// save does not record that the invalidation is pending.
void WorldData::dress(Slot& slot, const Shape& shape) {
    auto& body = *slot.body;
    const auto at = body.GetPosition();
    const auto index = body.GetID().GetIndex();
    slot.shape = shape;
    body.SetShapeInternal(ShapeAccess::get(shape), false);
    bodies().SetPositionAndRotation(body.GetID(), at, body.GetRotation(), slot.motion == Motion::still ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    if (!std::ranges::contains(reshaped, index))
        reshaped.push_back(index);
}
void WorldData::reshape(Slot& slot, const Shape& shape, float mass) {
    made = nullptr;
    const bool weighs = slot.motion == Motion::moving;
    if (weighs && !(mass > 0))
        mass = 1 / slot.body->GetMotionProperties()->GetInverseMassUnchecked();
    const auto centre = slot.body->GetShape()->GetCenterOfMass();
    dress(slot, shape);
    if (weighs) { // The same mass, distributed over the new shape.
        auto properties = ShapeAccess::get(shape)->GetMassProperties();
        properties.ScaleToMass(mass);
        properties.mInertia *= slot.inertia;
        properties.mInertia(3, 3) = 1;
        auto* motion = slot.body->GetMotionProperties();
        motion->SetMassProperties(motion->GetAllowedDOFs(), properties);
        balance(*motion, properties);
    }
    const auto index = slot.body->GetID().GetIndex();
    const auto by = slot.body->GetShape()->GetCenterOfMass() - centre;
    for (auto& tie : ties) // Anchor points are relative to the centre of mass.
        if (tie.version && ((tie.a && tie.a.slot == index) || (tie.b && tie.b.slot == index)))
            moveTie(tie, slot.body->GetID(), by);
}
void WorldData::enter(Actor* actor) {
    actor->order = actorsMade++;
    actors.push_back(actor);
}
void WorldData::leave(Actor* actor) {
    std::erase(actors, actor);
}

bool WorldData::ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer other) const {
    const auto own = kindOf(layer), their = Kind(JPH::BroadPhaseLayer::Type(other));
    return own == Kind::moving || their == Kind::moving;
}
bool WorldData::ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const {
    if (kindOf(a) != Kind::moving && kindOf(b) != Kind::moving)
        return false;
    return !(ignores[gameLayer(a)] >> gameLayer(b) & 1);
}

// ---- Bodies ----

std::uint32_t WorldData::create(const Shape& shape, const BodySettings& s, const Seat* seat) {
    if (!shape)
        refuse("The body has no shape. Create one first, for example with box() or hull()");
    const auto turn = unit(s.turn);
    if (!detail::finite(s.at) || !turn)
        refuse("The position or rotation of the body is not finite");
    if (!detail::finite(s.velocity) || !detail::finite(s.spin) || !detail::finite(s.belt) || !detail::finite(s.gravity))
        refuse("BodySettings::velocity, spin, belt or gravity is not finite");
    if (!(s.mass >= 0) || !detail::finite(s.mass))
        refuse("BodySettings::mass is " + number(s.mass) + ". It has to be above 0, in kilograms, or 0 for the density of the material");
    if (!(s.inertia > 0 && s.inertia <= 1000))
        refuse("BodySettings::inertia is " + number(s.inertia) + ". The factor has to be above 0 and up to 1000");
    if (!(s.drag >= 0 && s.drag <= 100) || !(s.spinDrag >= 0 && s.spinDrag <= 100))
        refuse("BodySettings::drag and spinDrag can be from 0 to 100");
    if (s.layer.value > 31)
        refuse("BodySettings::layer is " + std::to_string(s.layer.value) + ". Layers go from 0 to 31");
    if (s.motion == Motion::moving && !shape.solid())
        refuse("A mesh or a ground has no volume, so it cannot be Motion::moving. Use Motion::still or Motion::driven, or a hull or a compound");
    const bool stuck = !s.moves.x && !s.moves.y && !s.moves.z && !s.turns.x && !s.turns.y && !s.turns.z;
    if (s.motion == Motion::moving && stuck)
        refuse("BodySettings::moves and turns lock every axis. Use Motion::still for a body that does not move");

    JPH::BodyCreationSettings b(ShapeAccess::get(shape), JPH::RVec3(to(s.at)), to(*turn), type(s.motion),
                                layerOf(s.layer, s.trigger ? Kind::trigger : s.motion == Motion::still ? Kind::still : Kind::moving));
    b.mAllowDynamicOrKinematic = shape.solid();
    b.mIsSensor = s.trigger;
    b.mCollideKinematicVsNonDynamic = s.trigger; // Kinematic bodies and characters are detected by triggers too.
    b.mMotionQuality = s.sweep && s.motion == Motion::moving && !s.trigger ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
    // Avoids collisions with internal edges between triangles or parts. It costs time for each pair, so it is set only
    // on shapes that have such edges.
    b.mEnhancedInternalEdgeRemoval = s.motion != Motion::moving && ShapeAccess::get(shape)->GetType() != JPH::EShapeType::Convex;
    b.mAllowSleeping = s.canSleep;
    b.mLinearVelocity = to(s.velocity);
    b.mAngularVelocity = to(s.spin);
    b.mLinearDamping = s.drag;
    b.mAngularDamping = s.spinDrag;
    b.mGravityFactor = s.gravity;
    b.mMaxLinearVelocity = farthest / settings.tick;   // Leaves the range of the coordinates within one step.
    b.mMaxAngularVelocity = 1.570796f / settings.tick; // A quarter turn per step. Collision detection assumes less.
    if (s.motion != Motion::still && !stuck)
        b.mAllowedDOFs = JPH::EAllowedDOFs((s.moves.x ? 1 : 0) | (s.moves.y ? 2 : 0) | (s.moves.z ? 4 : 0) | (s.turns.x ? 8 : 0) | (s.turns.y ? 16 : 0) | (s.turns.z ? 32 : 0));
    if (shape.solid()) {
        const double mass = s.mass > 0 ? double(s.mass) : weigh(*this, *ShapeAccess::get(shape), s.material.value);
        b.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        b.mMassPropertiesOverride.mMass = std::max(lightest, float(mass));
        b.mInertiaMultiplier = s.inertia;
    } else { // The mass of a kinematic or static body is not used.
        b.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
        b.mMassPropertiesOverride.mMass = 1;
        b.mMassPropertiesOverride.mInertia = JPH::Mat44::sIdentity();
    }

    auto& interface = bodies();
    const auto index = seat ? seat->slot : freeSlots.empty() ? used : freeSlots.back();
    if (index >= settings.bodies)
        throw Full("Physics: The world has its " + std::to_string(settings.bodies) + " bodies. Raise Settings::bodies, or remove some");
    const auto sequence = seat ? seat->sequence : std::uint8_t(sequences[index] + 1);
    auto* body = interface.CreateBodyWithID(JPH::BodyID(index, sequence), b);
    if (!body)
        throw Full("Physics: The memory for another body could not be allocated");
    if (shape.solid())
        balance(*body->GetMotionPropertiesUnchecked(), b.GetMassProperties());
    if (index == used)
        ++used;
    else if (!seat)
        freeSlots.pop_back();
    sequences[index] = sequence;
    made = nullptr;
    auto& slot = slots[index];
    slot = {};
    slot.version = seat ? seat->version : ++versions;
    slot.motion = s.motion;
    slot.trigger = s.trigger;
    slot.layer = s.layer;
    slot.material = s.material;
    slot.group = s.group;
    slot.tag = s.tag;
    slot.inertia = s.inertia;
    slot.shape = shape;
    slot.belt = s.belt;
    slot.body = body;
    slot.before = slot.now = poseOf(*body);
    body->SetUserData(index);
    if (s.group)
        sortGroup(index);
    return index;
}
std::vector<Body> WorldData::add(std::span<const New> list) {
    std::vector<Body> out;
    out.reserve(list.size());
    auto& interface = bodies();
    try {
        for (const auto& one : list)
            out.push_back(handle(create(one.shape, one.body)));
    } catch (...) { // No body of the list is in the simulation yet.
        while (!out.empty()) {
            const auto index = out.back().slot;
            interface.DestroyBody(slots[index].body->GetID());
            slots[index] = {};
            freeSlots.push_back(index);
            out.pop_back();
        }
        throw;
    }
    if (out.size() == 1) {
        const auto& body = list[0].body;
        interface.AddBody(slots[out[0].slot].body->GetID(), body.motion == Motion::still || body.asleep ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    } else if (!out.empty()) {
        JPH::BodyIDVector ids;
        ids.reserve(JPH::uint(out.size()));
        for (const auto body : out)
            ids.push_back(slots[body.slot].body->GetID());
        const auto ready = interface.AddBodiesPrepare(ids.data(), int(ids.size())); // Reorders `ids`.
        interface.AddBodiesFinalize(ids.data(), int(ids.size()), ready, JPH::EActivation::DontActivate);
        for (std::size_t i = 0; i < out.size(); ++i)
            if (list[i].body.motion != Motion::still && !list[i].body.asleep)
                interface.ActivateBody(slots[out[i].slot].body->GetID());
    }
    for (const auto body : out)
        track(body.slot);
    return out;
}
void WorldData::sortGroup(std::uint32_t index) {
    auto& slot = slots[index];
    made = nullptr;
    const bool needed = slot.group || slot.partners;
    slot.body->SetCollisionGroup(needed ? JPH::CollisionGroup(groups, slot.group, index) : JPH::CollisionGroup());
}
void WorldData::removeBodies(std::span<const std::uint32_t> list) {
    if (list.empty())
        return;
    for (const auto index : list)
        slots[index].leaving = true;
    for (auto* actor : actors)
        actor->lose();
    const auto leaves = [&](const Body& body) { return body && slots[body.slot].leaving; };
    for (std::uint32_t i = 0; i < ties.size(); ++i)
        if (ties[i].version && (leaves(ties[i].a) || leaves(ties[i].b)))
            removeTie(i);
    // Reported by the next update, because the caller may be iterating over the events of this one.
    std::erase_if(touches, [&](const Touch& touch) {
        const auto a = JPH::BodyID(touch.pair.a).GetIndex(), b = JPH::BodyID(touch.pair.b).GetIndex();
        if (!slots[a].leaving && !slots[b].leaving)
            return false;
        if (slots[a].trigger || slots[b].trigger) {
            const auto trigger = slots[a].trigger ? a : b, other = slots[a].trigger ? b : a;
            laterVisits.push_back({handle(trigger), handle(other), slots[trigger].tag, slots[other].tag, false});
        } else {
            laterContacts.push_back({.type = Contact::Type::ended, .a = handle(a), .b = handle(b), .tagA = slots[a].tag, .tagB = slots[b].tag});
        }
        return true;
    });
    std::erase_if(apart, [&](const Pair& pair) {
        const bool goes = slots[pair.a].leaving || slots[pair.b].leaving;
        for (const auto one : {pair.a, pair.b})
            if (goes && --slots[one].partners == 0 && !slots[one].leaving)
                sortGroup(one);
        return goes;
    });
    std::erase_if(pending, [&](std::uint32_t index) { return slots[index].leaving; });
    std::erase_if(tracked, [&](std::uint32_t index) { return slots[index].leaving; });
    auto& interface = bodies();
    JPH::BodyIDVector ids;
    ids.reserve(JPH::uint(list.size()));
    for (const auto index : list) {
        auto& slot = slots[index];
        ids.push_back(slot.body->GetID());
        if (slot.trigger)
            continue;
        auto box = slot.body->GetWorldSpaceBounds(); // Jolt does not wake the bodies in contact with a removed one.
        box.ExpandBy(JPH::Vec3::sReplicate(.05f));
        interface.ActivateBodiesInAABox(box, system.GetDefaultBroadPhaseLayerFilter(slot.body->GetObjectLayer()), system.GetDefaultLayerFilter(slot.body->GetObjectLayer()));
    }
    for (const auto index : list)
        slots[index] = {};
    interface.RemoveBodies(ids.data(), int(ids.size())); // Reorders `ids`.
    interface.DestroyBodies(ids.data(), int(ids.size()));
    for (const auto id : ids)
        freeSlots.push_back(id.GetIndex());
    made = nullptr;
}

// ---- A step ----

// Sets friction, restitution and surface velocity. Fills the contact event when `out` is given.
void WorldData::meet(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& contact, Raw* out) {
    const auto& slotA = slots[a.GetID().GetIndex()];
    const auto& slotB = slots[b.GetID().GetIndex()];
    const auto madeA = static_cast<const Stuff*>(a.GetShape()->GetMaterial(manifold.mSubShapeID1))->id;
    const auto madeB = static_cast<const Stuff*>(b.GetShape()->GetMaterial(manifold.mSubShapeID2))->id;
    const auto surfaceA = surface(madeA, slotA), surfaceB = surface(madeB, slotB);
    contact.mCombinedFriction = std::sqrt(surfaceA.friction * surfaceB.friction);
    contact.mCombinedRestitution = std::max(surfaceA.bounce, surfaceB.bounce);
    if (slotA.belt != glm::vec3(0) || slotB.belt != glm::vec3(0))
        contact.mRelativeLinearSurfaceVelocity = b.GetRotation() * to(slotB.belt) - a.GetRotation() * to(slotA.belt);
    if (!out)
        return;
    JPH::Vec3 sum = JPH::Vec3::sZero();
    for (const auto& point : manifold.mRelativeContactPointsOn1)
        sum += point;
    const auto at = JPH::Vec3(manifold.mBaseOffset) + sum / float(std::max(1u, JPH::uint(manifold.mRelativeContactPointsOn1.size())));
    const auto away = manifold.mWorldSpaceNormal;
    const auto speed = a.GetPointVelocity(JPH::RVec3(at)) - b.GetPointVelocity(JPH::RVec3(at));
    const float closing = speed.Dot(away);
    out->at = to(at);
    out->normal = to(away);
    out->speed = std::max(0.f, closing);
    out->slide = (speed - closing * away).Length();
    out->materialA = madeA == Stuff::none ? slotA.material.value : madeA;
    out->materialB = madeB == Stuff::none ? slotB.material.value : madeB;
    out->impulse = 0;
}
void WorldData::OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& contact) {
    Raw news{};
    meet(a, b, manifold, contact, &news);
    news.a = a.GetID().GetIndexAndSequenceNumber();
    news.b = b.GetID().GetIndexAndSequenceNumber();
    news.subA = manifold.mSubShapeID1.GetValue();
    news.subB = manifold.mSubShapeID2.GetValue();
    news.type = Raw::Type::added;
    if (!contact.mIsSensor && news.speed > .05f) {
        JPH::CollisionEstimationResult result;
        JPH::EstimateCollisionResponse(a, b, manifold, result, contact);
        for (const float impulse : result.mContactImpulse)
            news.impulse += impulse;
    }
    const std::lock_guard lock(rawGuard);
    raw.push_back(news);
    if (watching && !contact.mIsSensor)
        for (JPH::uint i = 0; i < manifold.mRelativeContactPointsOn1.size(); ++i)
            dots.push_back({to(JPH::Vec3(manifold.GetWorldSpaceContactPointOn1(i))), news.normal});
}
void WorldData::OnContactPersisted(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& contact) {
    Raw news{};
    meet(a, b, manifold, contact, &news);
    const bool hit = news.speed > settings.hitSpeed && !contact.mIsSensor;
    if (!hit && !watching)
        return;
    if (hit) {
        news.a = a.GetID().GetIndexAndSequenceNumber();
        news.b = b.GetID().GetIndexAndSequenceNumber();
        news.subA = manifold.mSubShapeID1.GetValue();
        news.subB = manifold.mSubShapeID2.GetValue();
        news.type = Raw::Type::hit;
        JPH::CollisionEstimationResult result;
        JPH::EstimateCollisionResponse(a, b, manifold, result, contact);
        for (const float impulse : result.mContactImpulse)
            news.impulse += impulse;
    }
    const std::lock_guard lock(rawGuard);
    if (hit)
        raw.push_back(news);
    if (watching && !contact.mIsSensor)
        for (JPH::uint i = 0; i < manifold.mRelativeContactPointsOn1.size(); ++i)
            dots.push_back({to(JPH::Vec3(manifold.GetWorldSpaceContactPointOn1(i))), news.normal});
}
void WorldData::OnContactRemoved(const JPH::SubShapeIDPair& pair) {
    Raw news{};
    news.a = pair.GetBody1ID().GetIndexAndSequenceNumber();
    news.b = pair.GetBody2ID().GetIndexAndSequenceNumber();
    news.subA = pair.GetSubShapeID1().GetValue();
    news.subB = pair.GetSubShapeID2().GetValue();
    news.type = Raw::Type::removed;
    const std::lock_guard lock(rawGuard);
    raw.push_back(news);
}
// Merges the sub-shape contacts recorded by the threads into events for pairs of bodies, in a deterministic order.
void WorldData::sortTouches() {
    if (raw.empty() && !resting)
        return;
    const auto still = [&](std::uint32_t id) { // Asleep and not moved by place().
        const auto& slot = slots[JPH::BodyID(id).GetIndex()];
        return !slot.body->IsActive() && !std::ranges::contains(put, JPH::BodyID(id).GetIndex());
    };
    const auto end = [&](const Pair& pair) {
        const auto a = JPH::BodyID(pair.a).GetIndex(), b = JPH::BodyID(pair.b).GetIndex();
        if (slots[a].trigger || slots[b].trigger) {
            const auto trigger = slots[a].trigger ? a : b, other = slots[a].trigger ? b : a;
            visits.push_back({handle(trigger), handle(other), slots[trigger].tag, slots[other].tag, false});
        } else {
            contacts.push_back({.type = Contact::Type::ended, .a = handle(a), .b = handle(b), .tagA = slots[a].tag, .tagB = slots[b].tag});
        }
    };
    std::ranges::sort(raw, [](const Raw& x, const Raw& y) {
        return std::tie(x.a, x.b, x.subA, x.subB, x.type) < std::tie(y.a, y.b, y.subA, y.subB, y.type);
    });
    const auto known = [&](std::uint32_t id) {
        const auto& slot = slots[JPH::BodyID(id).GetIndex()];
        return slot.version && slot.body->GetID().GetIndexAndSequenceNumber() == id;
    };
    std::vector<Touch> merged;
    merged.reserve(touches.size() + raw.size());
    auto old = touches.begin();
    for (auto first = raw.begin(); first != raw.end();) {
        const Pair pair{first->a, first->b};
        auto last = first;
        std::uint32_t added = 0, removed = 0;
        const Raw* strongest = nullptr;
        for (; last != raw.end() && Pair{last->a, last->b} == pair; ++last) {
            added += last->type == Raw::Type::added;
            removed += last->type == Raw::Type::removed;
            if (last->type != Raw::Type::removed && (!strongest || last->impulse > strongest->impulse))
                strongest = &*last;
        }
        first = last;
        while (old != touches.end() && old->pair < pair)
            merged.push_back(*old++);
        std::uint32_t before = 0;
        const bool was = old != touches.end() && old->pair == pair;
        if (was)
            before = (old++)->count;
        if (!known(pair.a) || !known(pair.b))
            continue; // A body was removed. Its event was added by removeBodies().
        const auto after = before + added - std::min(before + added, removed);
        const bool is = after || (was && still(pair.a) && still(pair.b));
        if (is)
            merged.push_back({pair, after});
        const auto a = JPH::BodyID(pair.a).GetIndex(), b = JPH::BodyID(pair.b).GetIndex();
        if (slots[a].trigger || slots[b].trigger) {
            const auto trigger = slots[a].trigger ? a : b, other = slots[a].trigger ? b : a;
            if (is && !was)
                visits.push_back({handle(trigger), handle(other), slots[trigger].tag, slots[other].tag, true});
            else if (was && !is)
                end(pair);
            continue;
        }
        Contact news{.a = handle(a), .b = handle(b), .tagA = slots[a].tag, .tagB = slots[b].tag};
        if (strongest && (!was || strongest->speed > settings.hitSpeed)) {
            news.type = was ? Contact::Type::hit : Contact::Type::began;
            news.materialA = Id(std::uint16_t(strongest->materialA));
            news.materialB = Id(std::uint16_t(strongest->materialB));
            news.at = strongest->at;
            news.normal = strongest->normal;
            news.speed = strongest->speed;
            news.slide = strongest->slide;
            news.impulse = strongest->impulse;
            contacts.push_back(news);
        }
        if (was && !is)
            end(pair);
    }
    merged.insert(merged.end(), old, touches.end());
    touches = std::move(merged);
    raw.clear();
    // A body that woke up either touched again in this step or has separated.
    resting = false;
    std::erase_if(touches, [&](const Touch& touch) {
        if (touch.count)
            return false;
        const bool goes = !still(touch.pair.a) || !still(touch.pair.b);
        if (goes)
            end(touch.pair);
        resting |= !goes;
        return goes;
    });
}
// Linear casts do not cover rotation, so a long body that rotates quickly can pass a wall thinner than itself. This
// keeps the centre of mass on its side of static geometry.
void WorldData::keep(Slot& slot) {
    auto& body = *slot.body;
    if (slot.motion != Motion::moving || body.GetMotionProperties()->GetMotionQuality() != JPH::EMotionQuality::LinearCast)
        return;
    const auto& shape = *body.GetShape();
    const auto from = to(slot.now * to(shape.GetCenterOfMass()));
    const auto way = JPH::Vec3(body.GetCenterOfMassPosition()) - from;
    const float radius = shape.GetInnerRadius();
    if (!(way.LengthSq() > 1e-6f)) // Also true for NaN.
        return;
    struct Walls final : JPH::BroadPhaseLayerFilter, JPH::ObjectLayerFilter, JPH::BodyFilter {
        const WorldData& world;
        const JPH::Body& own;
        Walls(const WorldData& world, const JPH::Body& own) : world(world), own(own) {}
        bool ShouldCollide(JPH::BroadPhaseLayer layer) const override { return JPH::BroadPhaseLayer::Type(layer) == JPH::BroadPhaseLayer::Type(Kind::still); }
        bool ShouldCollide(JPH::ObjectLayer layer) const override { return world.ShouldCollide(own.GetObjectLayer(), layer); }
        bool ShouldCollide(const JPH::BodyID&) const override { return true; }
        bool ShouldCollideLocked(const JPH::Body& other) const override { return own.GetCollisionGroup().CanCollide(other.GetCollisionGroup()); }
    } const walls(*this, body);
    JPH::RayCastSettings how;
    how.mTreatConvexAsSolid = false;
    JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> found;
    const JPH::RRayCast ray(JPH::RVec3(from), way);
    system.GetNarrowPhaseQueryNoLock().CastRay(ray, how, found, walls, walls, walls);
    if (!found.HadHit())
        return;
    const auto at = ray.GetPointOnRay(found.mHit.mFraction);
    const auto normal = slots[found.mHit.mBodyID.GetIndex()].body->GetWorldSpaceSurfaceNormal(found.mHit.mSubShapeID2, at);
    const float into = body.GetLinearVelocity().Dot(normal);
    const auto centre = JPH::Vec3(at) + std::min(radius, std::max(.002f, -way.Dot(normal) * found.mHit.mFraction)) * normal; // Offset from the surface.
    bodies().SetPosition(body.GetID(), JPH::RVec3(centre - body.GetRotation() * shape.GetCenterOfMass()), JPH::EActivation::DontActivate);
    if (into < 0)
        body.SetLinearVelocity(body.GetLinearVelocity() - into * normal);
}
void WorldData::step() {
    const auto start = std::chrono::steady_clock::now();
    const float tick = settings.tick;
    auto& interface = bodies();
    dots.clear();
    for (std::size_t i = 0; i < driven.size();) {
        auto& slot = slots[driven[i]];
        if (!slot.version || !slot.driven) { // The goal was reached in the last step, or the body was removed.
            if (slot.version && slot.motion == Motion::driven)
                interface.SetLinearAndAngularVelocity(slot.body->GetID(), JPH::Vec3::sZero(), JPH::Vec3::sZero());
            slot.listed = false;
            driven.erase(driven.begin() + std::ptrdiff_t(i));
            continue;
        }
        const auto next = between(slot.now, slot.goal, 1.f / float(std::max(1u, planned)));
        interface.MoveKinematic(slot.body->GetID(), JPH::RVec3(to(next.at)), to(next.turn), tick);
        slot.driven = planned > 1;
        ++i;
    }
    for (auto* actor : actors)
        actor->act(tick);
    for (auto* actor : actors)
        actor->resist(tick);
    for (const auto index : reshaped)
        if (slots[index].version)
            interface.InvalidateContactCache(slots[index].body->GetID());
    reshaped.clear();
    static_cast<Scratch&>(*scratch).fit();
    const auto error = [&] {
        const First first(settings.urgent);
        return system.Update(tick, 1, scratch.get(), jobs.get());
    }();
    if (error != JPH::EPhysicsUpdateError::None)
        report("More pairs of bodies touch than Settings::contacts allows, which is " + std::to_string(settings.contacts) + ". The others are ignored, so bodies can fall through each other. Raise it");
    for (const auto& load : std::views::reverse(loads)) { // A body in two waters is listed twice.
        auto& motion = *slots[load.slot].body->GetMotionProperties();
        motion.SetInverseMass(load.mass);
        motion.SetInverseInertia(load.inertia, motion.GetInertiaRotation());
    }
    loads.clear();
    for (auto* actor : actors)
        actor->after(tick);

    // Bodies that fell asleep in this step are no longer active, so `tracked` is processed in addition to the active
    // list.
    system.GetActiveBodies(JPH::EBodyType::RigidBody, active);
    for (const auto id : active)
        if (auto& slot = slots[id.GetIndex()]; !slot.tracked)
            slot.tracked = true, tracked.push_back(id.GetIndex());
    for (const auto index : tracked)
        keep(slots[index]);
    std::erase_if(tracked, [&](std::uint32_t index) {
        auto& slot = slots[index];
        slot.before = slot.now;
        slot.now = poseOf(*slot.body);
        if (!finite(slot.now)) {
            slot.now = slot.before;
            interface.SetPositionAndRotation(slot.body->GetID(), JPH::RVec3(to(slot.now.at)), to(slot.now.turn), JPH::EActivation::DontActivate);
            interface.SetLinearAndAngularVelocity(slot.body->GetID(), JPH::Vec3::sZero(), JPH::Vec3::sZero());
            report("A body left the range of the simulation and was reset to its last pose. Look for a very large impulse, or for bodies that overlap at the start");
        }
        track(index);
        slot.tracked = slot.body->IsActive();
        return !slot.tracked && slot.before == slot.now;
    });
    // A body that fell asleep is kept for one more step so that the interpolation ends at its final pose.
    for (const auto index : tracked)
        slots[index].tracked = true;
    sortTouches();
    put.clear();
    for (std::uint32_t i = 0; i < ties.size(); ++i)
        if (ties[i].version && (ties[i].settings.force > 0 || ties[i].settings.torque > 0) && snapped(ties[i])) {
            broken.push_back({i, ties[i].version, owner});
            removeTie(i);
        }
    ++stepCount;
    ++stepsNow;
    planned = planned > 1 ? planned - 1 : 1;
    milliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
}
void WorldData::open() {
    moved.clear();
    contacts.clear();
    visits.clear();
    broken.clear();
    std::swap(contacts, laterContacts);
    std::swap(visits, laterVisits);
    for (auto* actor : actors)
        actor->open();
    stepsNow = 0;
}
void WorldData::list() {
    std::ranges::sort(pending);
    moved.clear();
    for (const auto index : pending)
        moved.push_back({handle(index), slots[index].tag, smooth(slots[index]), slots[index].placed});
}
void WorldData::close() {
    list();
    for (const auto index : pending)
        slots[index].pending = slots[index].placed = false;
    pending.clear();
    if (blend < 1)
        for (const auto index : tracked)
            track(index); // The interpolated pose changes in the next frame even without a step.
    stepsLast = stepsNow;
}
} // namespace detail
using namespace detail;

World::World(const Settings& settings) : data(std::make_unique<WorldData>(settings)) {}
World::~World() = default;
World::World(World&&) noexcept = default;
World& World::operator=(World&&) noexcept = default;

Body World::add(const Shape& shape, const BodySettings& settings) {
    const std::unique_lock lock(data->guard);
    return data->add(shape, settings);
}
bool World::remove(Body body) {
    const std::unique_lock lock(data->guard);
    if (!data->find(body))
        return false;
    data->removeBody(body.slot);
    return true;
}
std::vector<Body> World::add(std::span<const New> bodies) {
    const std::unique_lock lock(data->guard);
    return data->add(bodies);
}
unsigned World::remove(std::span<const Body> bodies) {
    const std::unique_lock lock(data->guard);
    std::vector<std::uint32_t> list;
    list.reserve(bodies.size());
    for (const auto body : bodies)
        if (auto* slot = data->find(body); slot && !std::exchange(slot->leaving, true))
            list.push_back(body.slot);
    data->removeBodies(list);
    return unsigned(list.size());
}
bool World::alive(Body body) const {
    const std::shared_lock lock(data->guard);
    return data->find(body) != nullptr;
}

unsigned World::begin(float seconds) {
    const std::unique_lock lock(data->guard);
    data->open();
    data->updating = true;
    if (!std::isfinite(seconds) || seconds < 0) {
        data->report("update() got " + number(seconds) + " seconds. It needs the time since the last frame, 0 or more");
        seconds = 0;
    }
    const double tick = data->settings.tick;
    data->behind += double(seconds);
    // The tolerance absorbs rounding when the length of a frame equals that of a step.
    auto count = std::uint64_t(data->behind / tick + 1e-3);
    if (count > data->settings.mostSteps) {
        count = data->settings.mostSteps;
        data->behind = tick * double(count); // Time beyond the limit is dropped.
    }
    data->behind = std::max(0., data->behind - tick * double(count));
    data->planned = unsigned(count);
    return unsigned(count);
}
void World::step() {
    const render::Zone zone("Physics step");
    const std::unique_lock lock(data->guard);
    const bool alone = !data->updating;
    if (alone) {
        data->open();
        data->planned = 1;
    }
    data->step();
    if (alone) {
        data->blend = 1;
        data->close();
    }
}
void World::finish() {
    const std::unique_lock lock(data->guard);
    data->blend = std::clamp(float(data->behind / double(data->settings.tick)), 0.f, 1.f);
    data->updating = false;
    data->close();
}
float World::tick() const {
    return data->settings.tick;
}
std::uint64_t World::steps() const {
    return data->stepCount;
}

// ---- What a body is and does ----

std::uint64_t World::tag(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot ? slot->tag : 0;
}
Shape World::shape(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot ? slot->shape : Shape{};
}
Motion World::motion(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot ? slot->motion : Motion::still;
}
float World::mass(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot && slot->motion == Motion::moving ? 1 / slot->body->GetMotionProperties()->GetInverseMassUnchecked() : 0;
}
Pose World::where(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot ? data->smooth(*slot) : Pose{};
}
Pose World::exact(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot ? slot->now : Pose{};
}
glm::vec3 World::velocity(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot && slot->motion != Motion::still ? to(slot->body->GetLinearVelocity()) : glm::vec3(0);
}
glm::vec3 World::velocityAt(Body body, glm::vec3 at) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot && slot->motion != Motion::still ? to(slot->body->GetPointVelocity(JPH::RVec3(to(at)))) : glm::vec3(0);
}
glm::vec3 World::spin(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot && slot->motion != Motion::still ? to(slot->body->GetAngularVelocity()) : glm::vec3(0);
}
glm::vec3 World::centre(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot ? to(JPH::Vec3(slot->body->GetCenterOfMassPosition())) : glm::vec3(0);
}
bool World::awake(Body body) const {
    const std::shared_lock lock(data->guard);
    const auto* slot = data->find(body);
    return slot && slot->body->IsActive();
}

namespace detail {
// Returns the body to change, or null. Reports a value that is not finite.
Slot* WorldData::change(Body body, bool good, const char* what) {
    auto* slot = find(body);
    if (slot && !good)
        report(std::string(what) + " got a value that is not finite. The body is unchanged");
    return good ? slot : nullptr;
}
} // namespace detail

bool World::place(Body body, const Pose& pose) {
    const std::unique_lock lock(data->guard);
    const auto turn = unit(pose.turn);
    auto* slot = data->change(body, turn && finite(pose.at), "place()");
    if (!slot)
        return false;
    data->bodies().SetPositionAndRotation(slot->body->GetID(), JPH::RVec3(to(pose.at)), to(*turn), slot->motion == Motion::still ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    slot->before = slot->now = {pose.at, *turn};
    if (slot->motion == Motion::still)
        data->made = nullptr;
    slot->driven = false;
    slot->placed = true;
    if (!std::ranges::contains(data->put, body.slot))
        data->put.push_back(body.slot);
    data->track(body.slot);
    return true;
}
bool World::drive(Body body, const Pose& pose) {
    const std::unique_lock lock(data->guard);
    const auto turn = unit(pose.turn);
    auto* slot = data->change(body, turn && finite(pose.at), "drive()");
    if (slot && slot->motion != Motion::driven) {
        data->report("drive() needs a body with Motion::driven. Use velocity(), push() or place() for the others");
        return false;
    }
    if (!slot)
        return false;
    slot->goal = {pose.at, *turn};
    slot->driven = true;
    if (!slot->listed)
        slot->listed = true, data->driven.push_back(body.slot);
    return true;
}
bool World::velocity(Body body, glm::vec3 value) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(value), "velocity()");
    if (!slot || slot->motion == Motion::still)
        return false;
    data->bodies().SetLinearVelocity(slot->body->GetID(), to(value));
    return true;
}
bool World::spin(Body body, glm::vec3 value) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(value), "spin()");
    if (!slot || slot->motion == Motion::still)
        return false;
    data->bodies().SetAngularVelocity(slot->body->GetID(), to(value));
    return true;
}
bool World::push(Body body, glm::vec3 impulse) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(impulse), "push()");
    if (!slot || slot->motion != Motion::moving)
        return false;
    data->bodies().AddImpulse(slot->body->GetID(), to(impulse));
    return true;
}
bool World::push(Body body, glm::vec3 impulse, glm::vec3 at) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(impulse) && finite(at), "push()");
    if (!slot || slot->motion != Motion::moving)
        return false;
    data->bodies().AddImpulse(slot->body->GetID(), to(impulse), JPH::RVec3(to(at)));
    return true;
}
bool World::force(Body body, glm::vec3 newtons) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(newtons), "force()");
    if (!slot || slot->motion != Motion::moving)
        return false;
    data->bodies().AddForce(slot->body->GetID(), to(newtons));
    return true;
}
bool World::force(Body body, glm::vec3 newtons, glm::vec3 at) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(newtons) && finite(at), "force()");
    if (!slot || slot->motion != Motion::moving)
        return false;
    data->bodies().AddForce(slot->body->GetID(), to(newtons), JPH::RVec3(to(at)));
    return true;
}
bool World::torque(Body body, glm::vec3 newtonMetres) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(newtonMetres), "torque()");
    if (!slot || slot->motion != Motion::moving)
        return false;
    data->bodies().AddTorque(slot->body->GetID(), to(newtonMetres));
    return true;
}
bool World::gravity(Body body, float factor) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(factor), "gravity()");
    if (!slot || slot->motion != Motion::moving)
        return false;
    data->made = nullptr;
    data->bodies().SetGravityFactor(slot->body->GetID(), factor);
    data->wake(*slot);
    return true;
}
bool World::layer(Body body, Id layer) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->find(body);
    if (!slot || layer.value > 31)
        return false;
    data->made = nullptr;
    slot->layer = layer;
    data->bodies().SetObjectLayer(slot->body->GetID(), layerOf(layer, data->kind(*slot)));
    data->wake(*slot);
    return true;
}
bool World::material(Body body, Id material) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->find(body);
    if (!slot)
        return false;
    data->made = nullptr;
    slot->material = material;
    data->wake(*slot);
    return true;
}
bool World::motion(Body body, Motion motion) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->find(body);
    if (!slot)
        return false;
    if (slot->motion == motion)
        return true;
    if (!slot->shape.solid()) {
        data->report("motion() cannot change a body with a mesh or a ground. Remove it and add it with the other Motion");
        return false;
    }
    data->made = nullptr;
    slot->motion = motion;
    slot->driven = false;
    const auto id = slot->body->GetID();
    data->bodies().SetObjectLayer(id, layerOf(slot->layer, data->kind(*slot)));
    data->bodies().SetMotionType(id, type(motion), motion == Motion::still ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    data->bodies().SetMotionQuality(id, motion == Motion::moving && !slot->trigger ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete);
    data->track(body.slot);
    return true;
}
bool World::shape(Body body, const Shape& shape) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->find(body);
    if (!slot || !shape || (slot->motion == Motion::moving && !shape.solid())) {
        if (slot)
            data->report("shape() needs a shape, and one with a volume for a body with Motion::moving. The body keeps its shape");
        return false;
    }
    data->reshape(*slot, shape);
    data->track(body.slot);
    return true;
}
bool World::belt(Body body, glm::vec3 velocity) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->change(body, finite(velocity), "belt()");
    if (!slot)
        return false;
    if (slot->belt == velocity)
        return true;
    data->made = nullptr;
    slot->belt = velocity;
    auto box = slot->body->GetWorldSpaceBounds(); // Wakes the bodies in contact.
    box.ExpandBy(JPH::Vec3::sReplicate(.05f));
    data->bodies().ActivateBodiesInAABox(box, {}, {});
    return true;
}
bool World::wake(Body body) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->find(body);
    if (!slot || slot->motion == Motion::still)
        return false;
    data->wake(*slot);
    return true;
}
bool World::sleep(Body body) {
    const std::unique_lock lock(data->guard);
    auto* slot = data->find(body);
    if (!slot || slot->motion == Motion::still)
        return false;
    data->bodies().DeactivateBody(slot->body->GetID());
    return true;
}
void World::wake(glm::vec3 minimum, glm::vec3 maximum) {
    const std::unique_lock lock(data->guard);
    if (finite(minimum) && finite(maximum))
        data->bodies().ActivateBodiesInAABox(JPH::AABox(to(glm::min(minimum, maximum)), to(glm::max(minimum, maximum))), {}, {});
}
unsigned World::blast(glm::vec3 at, float radius, float impulse, const Filter& filter) {
    const std::unique_lock lock(data->guard);
    if (!finite(at) || !(radius > 0) || !finite(radius) || !finite(impulse)) {
        data->report("blast() needs a finite position, a finite radius above 0 and a finite impulse");
        return 0;
    }
    const Asked asked(*data, filter);
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;
    data->system.GetBroadPhaseQuery().CollideSphere(to(at), radius, found, asked, asked);
    std::sort(found.mHits.begin(), found.mHits.end(), [](JPH::BodyID one, JPH::BodyID two) { return one.GetIndex() < two.GetIndex(); }); // A lambda instead of a projection: GCC 15 emits a false warning for the projection.
    unsigned count = 0;
    for (const auto& id : found.mHits) {
        auto& slot = data->slots[id.GetIndex()];
        if (slot.motion != Motion::moving || !asked.ShouldCollide(id))
            continue;
        const auto near = slot.body->GetWorldSpaceBounds().GetClosestPoint(to(at));
        const float distance = (near - to(at)).Length();
        auto way = JPH::Vec3(slot.body->GetCenterOfMassPosition()) - to(at);
        if (distance >= radius)
            continue;
        way = way.NormalizedOr(JPH::Vec3::sAxisY());
        const auto centre = JPH::Vec3(slot.body->GetCenterOfMassPosition());
        const auto size = slot.body->GetWorldSpaceBounds().GetSize(), side = way.Abs();
        const float area = side.GetX() * size.GetY() * size.GetZ() + side.GetY() * size.GetZ() * size.GetX() + side.GetZ() * size.GetX() * size.GetY();
        data->bodies().AddImpulse(id, impulse * area * (1 - distance / radius) * way, JPH::RVec3(centre + .3f * (near - centre))); // Applied off centre to add rotation.
        ++count;
    }
    return count;
}
void World::gravity(glm::vec3 value) {
    const std::unique_lock lock(data->guard);
    if (!finite(value)) {
        data->report("gravity() got a value that is not finite. The gravity is unchanged");
        return;
    }
    data->settings.gravity = value;
    data->system.SetGravity(to(value));
    for (auto& slot : data->slots)
        if (slot.version && slot.motion == Motion::moving)
            data->wake(slot);
}
void World::shift(glm::vec3 by) {
    const std::unique_lock lock(data->guard);
    auto& d = *data;
    if (!finite(by) || d.updating) {
        d.report("shift() needs a finite offset and has to be called between two updates. Nothing moved");
        return;
    }
    d.made = nullptr;
    d.origin += by;
    for (std::uint32_t i = 0; i < d.used; ++i) {
        auto& slot = d.slots[i];
        if (!slot.version)
            continue;
        d.bodies().SetPosition(slot.body->GetID(), slot.body->GetPosition() + JPH::RVec3(to(by)), JPH::EActivation::DontActivate);
        slot.before.at += by, slot.now.at += by, slot.goal.at += by;
        slot.placed = true;
        d.track(i);
    }
    for (auto& tie : d.ties) // Joints to the world are anchored in world space.
        if (tie.version && !tie.b)
            WorldData::moveTie(tie, JPH::Body::sFixedToWorld.GetID(), -to(by));
    for (auto* actor : d.actors)
        actor->shift(by);
}
glm::vec3 World::origin() const {
    const std::shared_lock lock(data->guard);
    return data->origin;
}
glm::vec3 World::gravity() const {
    return data->settings.gravity;
}

// ---- Events ----

std::span<const Moved> World::moved() const {
    return data->moved;
}
std::span<const Contact> World::contacts() const {
    return data->contacts;
}
std::span<const Visit> World::visits() const {
    return data->visits;
}
std::span<const Joint> World::broken() const {
    return data->broken;
}
std::vector<Body> World::touching(Body body) const {
    const std::shared_lock lock(data->guard);
    std::vector<Body> out;
    const auto* slot = data->find(body);
    if (!slot)
        return out;
    const auto id = slot->body->GetID().GetIndexAndSequenceNumber();
    for (const auto& touch : data->touches)
        if (touch.pair.a == id || touch.pair.b == id)
            out.push_back(data->handle(JPH::BodyID(touch.pair.a == id ? touch.pair.b : touch.pair.a).GetIndex()));
    return out;
}
std::vector<Body> World::inside(Body trigger) const {
    return touching(trigger);
}
Stats World::stats() const {
    const std::shared_lock lock(data->guard);
    Stats out;
    out.bodies = data->system.GetNumBodies();
    out.awake = data->system.GetNumActiveBodies(JPH::EBodyType::RigidBody);
    out.joints = std::uint32_t(data->ties.size() - data->freeTies.size());
    out.touching = std::uint32_t(data->touches.size());
    out.steps = data->stepsLast;
    out.milliseconds = data->milliseconds;
    out.threads = std::uint32_t(data->settings.threads), out.urgent = data->urgent;
    return out;
}
std::span<const std::string> World::problems() const {
    return data->problemList;
}
const Settings& World::settings() const {
    return data->settings;
}
std::optional<Id> World::material(std::string_view name) const {
    const auto found = std::ranges::find(data->settings.materials, name, &Material::name);
    return found == data->settings.materials.end() ? std::nullopt : std::optional(found->id);
}
std::optional<Id> World::layer(std::string_view name) const {
    const auto found = std::ranges::find(data->settings.layers, name, &Layer::name);
    return found == data->settings.layers.end() ? std::nullopt : std::optional(found->id);
}
void World::watch(bool contacts, bool questions) {
    data->watching = contacts;
    data->asking = questions;
    if (!questions) {
        const std::scoped_lock lock(data->questionGuard);
        data->questions.clear();
    }
}
} // namespace raysynapse::physics
