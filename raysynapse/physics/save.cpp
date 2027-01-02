#include "internal.hpp"

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/StateRecorder.h>

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace raysynapse::physics {
namespace detail {
// The set of objects and their motion are stored separately, because most steps change only the motion. Saves of the
// same objects share the first part.
struct Roster {
    std::vector<std::byte> bytes;
    std::vector<Shape> shapes; // In the order of the bodies. Empty for a save from a file.
};
} // namespace detail
using namespace detail;
struct Save::Data {
    std::shared_ptr<const Roster> made;
    std::vector<std::byte> moves;
    std::string wrong; // Reason for a rejected save.
};
namespace detail {
namespace {
constexpr std::uint32_t mark = 0x59485052; // "RPHY"
constexpr std::uint32_t format = 1 << 24 | JPH_VERSION_MAJOR << 16 | JPH_VERSION_MINOR << 8 | JPH_VERSION_PATCH;
constexpr std::size_t head = 24; // Magic number, format version, checksum of the rest, and length of the first part.

class Bytes final : public JPH::StateRecorder {
  public:
    Bytes() = default;
    explicit Bytes(std::span<const std::byte> in) : in(in) {}
    void WriteBytes(const void* data, std::size_t count) override {
        const auto* from = static_cast<const std::byte*>(data);
        out.insert(out.end(), from, from + count);
    }
    void ReadBytes(void* data, std::size_t count) override {
        if (count > in.size() - at) {
            failed = true;
            at = in.size();
            std::memset(data, 0, count);
            return;
        }
        std::memcpy(data, in.data() + at, count);
        at += count;
    }
    bool IsEOF() const override { return at >= in.size(); }
    bool IsFailed() const override { return failed; }
    template <class T> T get() {
        T value{};
        Read(value);
        return value;
    }
    // Reads the length of a list whose entries have at least `size` bytes.
    std::uint32_t count(std::size_t size) {
        const auto value = get<std::uint32_t>();
        if (value <= (in.size() - at) / size)
            return value;
        failed = true;
        return 0;
    }
    // A section with a length prefix, so that a reader can skip it.
    template <class Fill> void part(Fill&& fill) {
        const auto start = out.size();
        Write(std::uint32_t(0));
        fill(*this);
        const auto length = std::uint32_t(out.size() - start - 4);
        std::memcpy(out.data() + start, &length, 4);
    }
    Bytes part() {
        const auto length = count(1);
        Bytes inner(in.subspan(at, length));
        at += length;
        return inner;
    }
    std::vector<std::byte> out;

  private:
    std::span<const std::byte> in;
    std::size_t at = 0;
    bool failed = false;
};
std::uint64_t sum(std::span<const std::byte> bytes, std::uint64_t hash = 14695981039346656037u) {
    for (std::size_t i = 0; i < bytes.size(); i += 8) {
        std::uint64_t word = 0;
        std::memcpy(&word, bytes.data() + i, std::min<std::size_t>(8, bytes.size() - i));
        hash = (hash ^ word) * 1099511628211u;
        hash ^= hash >> 29;
    }
    return hash;
}
// Identifies a shape.
std::uint64_t print(const Shape& shape) {
    const auto& s = *ShapeAccess::get(shape);
    const auto box = s.GetLocalBounds();
    const auto centre = s.GetCenterOfMass();
    const float volume = shape.solid() ? s.GetVolume() : 0;
    const float values[] = {float(s.GetSubType()), float(s.GetStats().mNumTriangles), volume, centre.GetX(), centre.GetY(), centre.GetZ(), box.mMin.GetX(), box.mMin.GetY(),
                            box.mMin.GetZ(), box.mMax.GetX(), box.mMax.GetY(), box.mMax.GetZ()};
    return sum(std::as_bytes(std::span(values)));
}
// The shape without the wrapper added by balanced().
struct Bare {
    Shape shape;
    glm::vec3 centre{0};
    explicit Bare(Shape whole) : shape(std::move(whole)) {
        while (ShapeAccess::get(shape)->GetSubType() == JPH::EShapeSubType::OffsetCenterOfMass) {
            const auto& outer = static_cast<const JPH::OffsetCenterOfMassShape&>(*ShapeAccess::get(shape));
            centre += to(outer.GetOffset());
            shape = ShapeAccess::hold(outer.GetInnerShape());
        }
    }
};
// The properties of a body, except for its shape and its motion state.
struct Kept {
    std::uint32_t slot = 0, version = 0;
    std::uint64_t tag = 0, shape = 0;
    Motion motion = Motion::still;
    std::uint8_t trigger = 0, sweep = 0, held = 0, ways = 63;
    std::uint16_t layer = 0, material = 0;
    std::uint32_t group = 0;
    float inertia = 1, gravity = 1, drag = 0, spinDrag = 0;
    float light = 0; // Inverse mass.
    glm::vec3 nimble{0};
    glm::quat axes{1, 0, 0, 0};
    glm::vec3 belt{0};
    glm::vec3 centre{0}; // Offset of the centre of mass set by balanced(). Vehicles set it on their body.
    Pose at{}; // Pose of a static body. Other bodies store theirs in the motion state.
    template <class Each> void each(Each&& f) {
        f(slot), f(version), f(tag), f(shape), f(motion), f(trigger), f(sweep), f(held), f(ways), f(layer), f(material), f(group);
        f(inertia), f(gravity), f(drag), f(spinDrag), f(light), f(nimble), f(axes), f(belt), f(centre), f(at.at), f(at.turn);
    }
    static constexpr std::size_t size = 112;
};
struct Knot { // A joint.
    std::uint32_t slot = 0, version = 0;
    Tie::Type type = Tie::Type::weld;
    std::uint8_t touch = 0;
    Body a{}, b{};
    float force = 0, torque = 0;
    std::int32_t rounds = 0;
    std::uint64_t tag = 0;
    template <class Each> void each(Each&& f) {
        f(slot), f(version), f(type), f(touch), f(a.slot), f(a.version), f(b.slot), f(b.version), f(force), f(torque), f(rounds), f(tag);
    }
    JPH::Ref<JPH::TwoBodyConstraintSettings> how;
};
// The parameters of a joint relative to its two bodies. Jolt's own serialization needs a factory for all types, which
// would add unused code to every build.
JPH::Ref<JPH::TwoBodyConstraintSettings> settingsOf(Tie::Type type) {
    switch (type) {
    case Tie::Type::weld:
        return new JPH::FixedConstraintSettings;
    case Tie::Type::pin:
        return new JPH::PointConstraintSettings;
    case Tie::Type::hinge:
        return new JPH::HingeConstraintSettings;
    case Tie::Type::slider:
        return new JPH::SliderConstraintSettings;
    case Tie::Type::rope:
        return new JPH::DistanceConstraintSettings;
    case Tie::Type::limb:
        return new JPH::SwingTwistConstraintSettings;
    }
    return nullptr;
}
template <class Each> void fields(Tie::Type type, JPH::TwoBodyConstraintSettings& settings, Each&& f) {
    const auto list = [&](auto&... values) { (f(values), ...); };
    const auto spring = [&](JPH::SpringSettings& s) { list(s.mMode, s.mFrequency, s.mDamping); };
    list(settings.mNumVelocityStepsOverride, settings.mNumPositionStepsOverride);
    switch (type) {
    case Tie::Type::weld: {
        auto& s = static_cast<JPH::FixedConstraintSettings&>(settings);
        return list(s.mSpace, s.mPoint1, s.mAxisX1, s.mAxisY1, s.mPoint2, s.mAxisX2, s.mAxisY2);
    }
    case Tie::Type::pin: {
        auto& s = static_cast<JPH::PointConstraintSettings&>(settings);
        return list(s.mSpace, s.mPoint1, s.mPoint2);
    }
    case Tie::Type::hinge: {
        auto& s = static_cast<JPH::HingeConstraintSettings&>(settings);
        list(s.mSpace, s.mPoint1, s.mHingeAxis1, s.mNormalAxis1, s.mPoint2, s.mHingeAxis2, s.mNormalAxis2, s.mLimitsMin, s.mLimitsMax, s.mMaxFrictionTorque);
        return spring(s.mLimitsSpringSettings);
    }
    case Tie::Type::slider: {
        auto& s = static_cast<JPH::SliderConstraintSettings&>(settings);
        list(s.mSpace, s.mPoint1, s.mSliderAxis1, s.mNormalAxis1, s.mPoint2, s.mSliderAxis2, s.mNormalAxis2, s.mLimitsMin, s.mLimitsMax, s.mMaxFrictionForce);
        return spring(s.mLimitsSpringSettings);
    }
    case Tie::Type::rope: {
        auto& s = static_cast<JPH::DistanceConstraintSettings&>(settings);
        list(s.mSpace, s.mPoint1, s.mPoint2, s.mMinDistance, s.mMaxDistance);
        return spring(s.mLimitsSpringSettings);
    }
    case Tie::Type::limb: {
        auto& s = static_cast<JPH::SwingTwistConstraintSettings&>(settings);
        return list(s.mSpace, s.mPosition1, s.mTwistAxis1, s.mPlaneAxis1, s.mPosition2, s.mTwistAxis2, s.mPlaneAxis2, s.mSwingType, s.mNormalHalfConeAngle, s.mPlaneHalfConeAngle,
                    s.mTwistMinAngle, s.mTwistMaxAngle, s.mMaxFrictionTorque);
    }
    }
}
template <class Each> void motors(const Tie& tie, Each&& each) {
    if (tie.type == Tie::Type::hinge) {
        each(static_cast<JPH::HingeConstraint&>(*tie.constraint).GetMotorSettings());
    } else if (tie.type == Tie::Type::slider) {
        each(static_cast<JPH::SliderConstraint&>(*tie.constraint).GetMotorSettings());
    } else if (tie.type == Tie::Type::limb) {
        each(static_cast<JPH::SwingTwistConstraint&>(*tie.constraint).GetSwingMotorSettings());
        each(static_cast<JPH::SwingTwistConstraint&>(*tie.constraint).GetTwistMotorSettings());
    }
}
template <class T> void write(Bytes& out, const std::vector<T>& list, std::size_t count) {
    out.Write(std::uint32_t(count));
    out.WriteBytes(list.data(), count * sizeof(T));
}
template <class T> std::vector<T> listOf(Bytes& in) {
    std::vector<T> list(in.count(sizeof(T)));
    in.ReadBytes(list.data(), list.size() * sizeof(T));
    return list;
}
Kept keptOf(const WorldData& world, std::uint32_t index) {
    const auto& slot = world.slots[index];
    const auto& body = *slot.body;
    const Bare bare(slot.shape);
    Kept k{.slot = index, .version = slot.version, .tag = slot.tag, .shape = print(bare.shape), .motion = slot.motion, .trigger = slot.trigger, .held = slot.held,
           .layer = slot.layer.value, .material = slot.material.value, .group = slot.group, .inertia = slot.inertia, .belt = slot.belt, .centre = bare.centre};
    if (const auto* motion = body.GetMotionPropertiesUnchecked()) {
        k.sweep = motion->GetMotionQuality() == JPH::EMotionQuality::LinearCast;
        k.ways = std::uint8_t(motion->GetAllowedDOFs());
        k.gravity = motion->GetGravityFactor(), k.drag = motion->GetLinearDamping(), k.spinDrag = motion->GetAngularDamping();
        k.light = motion->GetInverseMassUnchecked();
        if (slot.motion == Motion::moving)
            k.nimble = to(motion->GetInverseInertiaDiagonal()), k.axes = to(motion->GetInertiaRotation());
    }
    if (slot.motion == Motion::still)
        k.at = slot.now;
    return k;
}
} // namespace

std::shared_ptr<const Roster> WorldData::makeUp() {
    if (made)
        return made;
    auto out = std::make_shared<Roster>();
    Bytes bytes;
    write(bytes, sequences, used);
    write(bytes, freeSlots, freeSlots.size());
    bytes.Write(versions);
    bytes.Write(std::uint32_t(system.GetNumBodies()));
    for (std::uint32_t i = 0; i < used; ++i)
        if (slots[i].version) {
            keptOf(*this, i).each([&](const auto& value) { bytes.Write(value); });
            out->shapes.push_back(slots[i].shape);
        }
    write(bytes, freeTies, freeTies.size());
    bytes.Write(std::uint32_t(ties.size() - freeTies.size()));
    for (std::uint32_t i = 0; i < ties.size(); ++i)
        if (const auto& tie = ties[i]; tie.version) {
            Knot k{.slot = i, .version = tie.version, .type = tie.type, .touch = tie.settings.touch, .a = tie.a, .b = tie.b, .force = tie.settings.force, .torque = tie.settings.torque,
                   .rounds = tie.settings.rounds, .tag = tie.settings.tag, .how = nullptr};
            k.each([&](const auto& value) { bytes.Write(value); });
            fields(tie.type, *tie.how, [&](const auto& value) { bytes.Write(value); });
        }
    write(bytes, apart, apart.size());
    out->bytes = std::move(bytes.out);
    return made = std::move(out);
}
std::vector<std::byte> WorldData::moves() const {
    Bytes out;
    out.Write(stepCount);
    out.Write(behind);
    out.Write(blend);
    out.Write(settings.gravity);
    out.Write(origin);
    out.Write(std::uint32_t(actors.size()));
    for (const auto* actor : actors) {
        out.Write(actor->order);
        out.part([&](Bytes& to) { actor->save(to); });
    }
    system.SaveState(out, JPH::EStateRecorderState::Global | JPH::EStateRecorderState::Contacts);
    for (std::uint32_t i = 0; i < used; ++i)
        if (const auto& slot = slots[i]; slot.version && slot.motion != Motion::still)
            out.part([&](Bytes& to) {
                system.SaveBodyState(*slot.body, to);
                to.Write(slot.before), to.Write(slot.now), to.Write(slot.goal), to.Write(slot.driven);
            });
    const auto constraints = system.GetConstraints(); // In the order of the solver.
    std::unordered_map<const JPH::Constraint*, std::uint32_t> known;
    for (std::uint32_t i = 0; i < ties.size(); ++i)
        if (ties[i].version)
            known[ties[i].constraint] = i;
    for (const auto* actor : actors)
        if (const auto* tie = actor->tie())
            known[tie] = actor->order | 1u << 31;
    std::vector<std::uint32_t> names;
    for (const auto& constraint : constraints)
        names.push_back(known.at(constraint));
    out.Write(std::uint32_t(names.size()));
    for (std::size_t i = 0; i < names.size(); ++i) {
        out.Write(names[i]);
        out.part([&](Bytes& to) {
            constraints[i]->SaveState(to);
            if (!(names[i] >> 31))
                motors(ties[names[i]], [&](const JPH::MotorSettings& motor) { motor.SaveBinaryState(to); });
        });
    }
    write(out, touches, touches.size());
    write(out, put, put.size());
    write(out, reshaped, reshaped.size());
    return std::move(out.out);
}
// Reads everything and resolves the shape of every body before any change.
bool WorldData::load(const Save::Data& save, const std::function<Shape(std::uint64_t, Body)>& give) {
    const auto no = [&](const std::string& why) {
        report("load() changed nothing. " + why);
        return false;
    };
    if (updating)
        return no("Call it between two updates");
    if (!save.wrong.empty())
        return no(save.wrong);
    Bytes in(save.made->bytes);
    const auto sequence = listOf<std::uint8_t>(in);
    auto free = listOf<std::uint32_t>(in);
    const auto newest = in.get<std::uint32_t>();
    std::vector<Kept> bodies(in.count(Kept::size));
    for (auto& k : bodies)
        k.each([&](auto& value) { in.Read(value); });
    auto freeKnots = listOf<std::uint32_t>(in);
    std::vector<Knot> knots(in.count(50));
    for (auto& k : knots) {
        k.each([&](auto& value) { in.Read(value); });
        k.how = settingsOf(k.type);
        if (!k.how)
            return no("The save is damaged");
        fields(k.type, *k.how, [&](auto& value) { in.Read(value); });
        for (auto* body : {&k.a, &k.b})
            body->owner = body->version ? owner : 0;
    }
    const auto pairs = listOf<Pair>(in);
    if (in.IsFailed())
        return no("The save is damaged");
    if (sequence.size() > settings.bodies)
        return no("The save has more bodies than this world. Raise Settings::bodies to " + std::to_string(sequence.size()));

    std::vector<Shape> shapes(bodies.size());
    std::vector<std::uint8_t> stays(slots.size()), misses(sequence.size()); // Indexed by slot.
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const auto& k = bodies[i];
        const auto& slot = slots[k.slot];
        const bool same = slot.version == k.version && slot.tag == k.tag && slot.held == bool(k.held);
        stays[k.slot] = same;
        if (k.held) { // The shape belongs to the character. Without the character its body is not restored.
            misses[k.slot] = !same;
            continue;
        }
        if (!save.made->shapes.empty()) {
            shapes[i] = save.made->shapes[i];
            continue;
        }
        if (same)
            shapes[i] = slot.shape;
        const auto fits = [&](const Shape& shape) { return shape && print(Bare(shape).shape) == k.shape; };
        if (!fits(shapes[i]))
            shapes[i] = give ? give(k.tag, {k.slot, k.version, owner}) : Shape{};
        if (!shapes[i])
            return no("The save has a body with the tag " + std::to_string(k.tag) + ", which this world does not have or has with another shape. Create the same bodies in the same order, or give load() the shape for the tag");
        if (!fits(shapes[i]))
            return no("The shape for the tag " + std::to_string(k.tag) + " is not the one that the body had when it was saved");
        if (const Bare bare(shapes[i]); bare.centre != k.centre)
            shapes[i] = k.centre == glm::vec3(0) ? bare.shape : ShapeAccess::make(JPH::OffsetCenterOfMassShapeSettings(to(k.centre), ShapeAccess::get(bare.shape)).Create(), "The balanced shape");
    }
    for (std::uint32_t i = 0; i < used; ++i)
        if (slots[i].held && !stays[i])
            return no("The world has a character that is not in the save. Remove it first");

    // No errors are possible below this point.
    std::vector<std::uint32_t> leaving;
    for (std::uint32_t i = 0; i < used; ++i)
        if (slots[i].version && !stays[i])
            leaving.push_back(i);
    removeBodies(leaving);
    for (auto& tie : ties)
        if (tie.version)
            system.RemoveConstraint(tie.constraint);
    for (auto* actor : actors)
        if (auto* tie = actor->tie())
            system.RemoveConstraint(tie);
    ties.clear();
    apart.clear();
    auto& interface = this->bodies();
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const auto& k = bodies[i];
        if (misses[k.slot])
            continue;
        if (!stays[k.slot]) {
            BodySettings s{.at = k.at.at, .turn = k.at.turn, .motion = k.motion, .layer = Id(k.layer), .material = Id(k.material), .mass = k.light > 0 ? 1 / k.light : 0,
                           .inertia = k.inertia, .gravity = k.gravity, .drag = k.drag, .spinDrag = k.spinDrag, .trigger = bool(k.trigger), .sweep = bool(k.sweep), .group = 0, .tag = k.tag};
            for (int axis = 0; axis < 3; ++axis)
                s.moves[axis] = k.ways >> axis & 1, s.turns[axis] = k.ways >> (axis + 3) & 1;
            const Seat seat{k.slot, k.version, sequence[k.slot]};
            create(shapes[i], s, &seat);
            interface.AddBody(slots[k.slot].body->GetID(), JPH::EActivation::DontActivate);
        }
        auto& slot = slots[k.slot];
        const auto id = slot.body->GetID();
        if (!k.held && ShapeAccess::get(slot.shape) != ShapeAccess::get(shapes[i])) {
            slot.shape = shapes[i];
            slot.body->SetShapeInternal(ShapeAccess::get(slot.shape), false); // The contact cache is part of the save and must not be invalidated.
        }
        if (slot.motion != k.motion)
            interface.SetMotionType(id, type(k.motion), JPH::EActivation::DontActivate);
        slot.motion = k.motion, slot.layer = Id(k.layer), slot.material = Id(k.material), slot.group = k.group, slot.inertia = k.inertia, slot.belt = k.belt;
        slot.partners = 0;
        slot.driven = slot.listed = slot.tracked = false;
        interface.SetObjectLayer(id, layerOf(slot.layer, kind(slot)));
        if (auto* motion = slot.body->GetMotionPropertiesUnchecked()) {
            interface.SetMotionQuality(id, k.sweep ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete);
            motion->SetGravityFactor(k.gravity), motion->SetLinearDamping(k.drag), motion->SetAngularDamping(k.spinDrag);
            if (k.motion == Motion::moving)
                motion->SetInverseMass(k.light), motion->SetInverseInertia(to(k.nimble), to(k.axes));
        }
        if (k.motion == Motion::still) {
            interface.SetPositionAndRotation(id, JPH::RVec3(to(k.at.at)), to(k.at.turn), JPH::EActivation::DontActivate);
            slot.before = slot.now = k.at;
        }
    }
    used = std::uint32_t(sequence.size());
    std::ranges::fill(sequences, std::uint8_t(0));
    std::ranges::copy(sequence, sequences.begin());
    freeSlots = std::move(free);
    for (std::uint32_t i = 0; i < used; ++i)
        if (misses[i])
            freeSlots.push_back(i);
    versions = std::max(versions, newest); // Never decreases, so handles from before the load cannot match new objects.

    ties.resize(knots.size() + freeKnots.size());
    freeTies = std::move(freeKnots);
    for (auto& k : knots) {
        auto* a = find(k.a);
        auto* b = find(k.b);
        if (!a || (k.b && !b)) { // The joint was attached to a character that no longer exists.
            freeTies.push_back(k.slot);
            continue;
        }
        auto& tie = ties[k.slot];
        tie.version = k.version, tie.type = k.type, tie.a = k.a, tie.b = k.b;
        tie.settings = {.force = k.force, .torque = k.torque, .touch = bool(k.touch), .rounds = k.rounds, .tag = k.tag};
        tie.how = k.how;
        tie.constraint = k.how->Create(*a->body, b ? *b->body : JPH::Body::sFixedToWorld);
    }
    for (const auto& pair : pairs)
        if (slots[pair.a].version && slots[pair.b].version)
            apart.push_back(pair), ++slots[pair.a].partners, ++slots[pair.b].partners;
    for (const auto& k : bodies)
        if (slots[k.slot].version)
            sortGroup(k.slot);

    Bytes from(save.moves);
    from.Read(stepCount);
    from.Read(behind);
    from.Read(blend);
    from.Read(settings.gravity);
    from.Read(origin);
    // Before the bodies: a crouching character has a different shape, and Jolt positions are relative to the centre of
    // mass of the shape.
    const auto people = from.count(8);
    for (std::uint32_t i = 0; i < people; ++i) {
        const auto order = from.get<std::uint32_t>();
        auto part = from.part();
        if (const auto found = std::ranges::find(actors, order, &Actor::order); found != actors.end())
            (*found)->load(part);
    }
    struct There final : JPH::StateRecorderFilter {
        const WorldData& world;
        explicit There(const WorldData& world) : world(world) {}
        bool has(const JPH::BodyID& id) const { return world.slots[id.GetIndex()].version && world.slots[id.GetIndex()].body->GetID() == id; }
        bool ShouldRestoreContact(const JPH::BodyID& a, const JPH::BodyID& b) const override { return has(a) && has(b); }
    } const there(*this);
    if (!system.RestoreState(from, &there))
        report("load() dropped some contacts, because Settings::contacts is smaller than in the saved world. Stacked bodies can shift");
    for (const auto& k : bodies) {
        if (k.motion == Motion::still)
            continue;
        auto part = from.part();
        auto& slot = slots[k.slot];
        if (!slot.version)
            continue;
        system.RestoreBodyState(*slot.body, part);
        part.Read(slot.before), part.Read(slot.now), part.Read(slot.goal), part.Read(slot.driven);
    }
    const auto count = from.count(8);
    std::vector<const JPH::Constraint*> back;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto name = from.get<std::uint32_t>();
        auto part = from.part();
        JPH::Constraint* constraint = nullptr;
        if (name >> 31) {
            const auto found = std::ranges::find(actors, name & INT32_MAX, &Actor::order);
            constraint = found == actors.end() ? nullptr : (*found)->tie();
        } else {
            constraint = ties[name].constraint;
        }
        if (!constraint)
            continue;
        system.AddConstraint(constraint);
        back.push_back(constraint);
        constraint->RestoreState(part);
        if (!(name >> 31))
            motors(ties[name], [&](JPH::MotorSettings& motor) { motor.RestoreBinaryState(part); });
    }
    for (auto* actor : actors) // Actors created after the save on bodies that are part of it.
        if (auto* tie = actor->tie(); tie && !std::ranges::contains(back, tie))
            system.AddConstraint(tie);
    touches = listOf<Touch>(from);
    resting = true; // Checked again in the next step.
    put = listOf<std::uint32_t>(from);
    reshaped = listOf<std::uint32_t>(from);
    std::erase_if(touches, [&](const Touch& touch) { return !there.has(JPH::BodyID(touch.pair.a)) || !there.has(JPH::BodyID(touch.pair.b)); });

    raw.clear(), dots.clear(), moved.clear(), contacts.clear(), visits.clear(), broken.clear(), laterContacts.clear(), laterVisits.clear();
    pending.clear(), tracked.clear(), driven.clear();
    planned = 1;
    for (std::uint32_t i = 0; i < used; ++i) {
        auto& slot = slots[i];
        if (!slot.version)
            continue;
        slot.pending = false;
        slot.placed = true;
        track(i);
        if (slot.motion != Motion::still && (slot.body->IsActive() || !(slot.before == slot.now)))
            slot.tracked = true, tracked.push_back(i);
        if (slot.driven || (slot.motion == Motion::driven && !slot.held))
            slot.listed = true, driven.push_back(i);
    }
    list(); // For a caller that draws before the next update. That update reports the bodies again.
    made = save.made->shapes.empty() ? nullptr : save.made;
    if (!freeSlots.empty() && std::ranges::contains(misses, std::uint8_t(1)))
        made = nullptr;
    return true;
}
} // namespace detail

Save::Save(std::span<const std::byte> bytes) {
    auto out = std::make_shared<Data>();
    data = out;
    std::uint32_t words[2]{};
    std::uint64_t check = 0, first = 0;
    if (bytes.size() >= head)
        std::memcpy(words, bytes.data(), 8), std::memcpy(&check, bytes.data() + 8, 8), std::memcpy(&first, bytes.data() + 16, 8);
    if (words[0] != mark)
        out->wrong = "The data is not a saved world";
    else if (words[1] != format)
        out->wrong = "The save is from another version of the engine";
    else if (first > bytes.size() - head || sum(bytes.subspan(16)) != check)
        out->wrong = "The save is damaged";
    if (!out->wrong.empty())
        return;
    auto made = std::make_shared<Roster>();
    const auto middle = bytes.begin() + std::ptrdiff_t(head + first);
    made->bytes.assign(bytes.begin() + head, middle);
    out->moves.assign(middle, bytes.end());
    out->made = std::move(made);
}
std::vector<std::byte> Save::bytes() const {
    std::vector<std::byte> out;
    if (!data || !data->wrong.empty())
        return out;
    const std::uint32_t words[2] = {mark, format};
    const std::uint64_t first = data->made->bytes.size();
    out.resize(head);
    out.reserve(head + first + data->moves.size());
    std::memcpy(out.data(), words, 8);
    std::memcpy(out.data() + 16, &first, 8);
    out.insert(out.end(), data->made->bytes.begin(), data->made->bytes.end());
    out.insert(out.end(), data->moves.begin(), data->moves.end());
    const auto check = sum(std::span<const std::byte>(out).subspan(16));
    std::memcpy(out.data() + 8, &check, 8);
    return out;
}
Save World::save() const {
    const std::unique_lock lock(data->guard);
    Save out;
    if (data->updating) {
        data->report("save() was called during an update, so the save is empty. Call it between two updates");
        return out;
    }
    auto all = std::make_shared<Save::Data>();
    all->made = data->makeUp();
    all->moves = data->moves();
    out.data = std::move(all);
    return out;
}
bool Access::load(World& world, const Save& save, const std::function<Shape(std::uint64_t, Body)>& shape) {
    const std::unique_lock lock(world.data->guard);
    if (!save) {
        world.data->report("load() changed nothing. The save is empty");
        return false;
    }
    return world.data->load(*save.data, shape);
}
bool World::load(const Save& save, const std::function<Shape(std::uint64_t)>& shape) {
    if (!shape)
        return Access::load(*this, save, {});
    return Access::load(*this, save, [&](std::uint64_t tag, Body) { return shape(tag); });
}
Body World::mine(Body body) const {
    body.owner = body.version ? data->owner : 0;
    return body;
}
Joint World::mine(Joint joint) const {
    joint.owner = joint.version ? data->owner : 0;
    return joint;
}
std::vector<Body> World::bodies() const {
    const std::shared_lock lock(data->guard);
    std::vector<Body> out;
    out.reserve(data->system.GetNumBodies());
    for (std::uint32_t i = 0; i < data->used; ++i)
        if (data->slots[i].version)
            out.push_back(data->handle(i));
    return out;
}
} // namespace raysynapse::physics
