#include "character.hpp"
#include "internal.hpp"

#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>

#include <algorithm>

namespace raysynapse::physics {
using namespace detail;
namespace {
CharacterSettings checked(const CharacterSettings& s) {
    const auto range = [](float value, float least, float most, const char* what) {
        if (!(value >= least && value <= most))
            refuse(std::string("CharacterSettings::") + what + " is " + number(value) + ". It can be from " + number(least) + " to " + number(most));
    };
    if (!finite(s.at))
        refuse("CharacterSettings::at is not finite");
    range(s.radius, .05f, 10, "radius");
    range(s.height, 2 * s.radius, 40, "height");
    range(s.crouched, 2 * s.radius, s.height, "crouched");
    range(s.stair, 0, s.height, "stair");
    range(s.slope, 0, 1.55f, "slope");
    range(s.mass, .1f, 1e5f, "mass");
    range(s.strength, 0, 1e7f, "strength");
    range(s.speedUp, 0, 1e4f, "speedUp");
    range(s.slowDown, 0, 1e4f, "slowDown");
    range(s.inAir, 0, 1e4f, "inAir");
    range(s.inAirStop, 0, 1e4f, "inAirStop");
    range(s.gravity, 0, 100, "gravity");
    range(s.fall, 0, 100, "fall");
    range(s.late, 0, 2, "late");
    range(s.early, 0, 2, "early");
    range(s.smooth, 0, 1, "smooth");
    if (s.layer.value > 31)
        refuse("CharacterSettings::layer is " + std::to_string(s.layer.value) + ". Layers go from 0 to 31");
    return s;
}
glm::vec3 flat(glm::vec3 v) {
    return {v.x, 0, v.z};
}
float size(glm::vec3 v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}
glm::vec3 toward(glm::vec3 from, glm::vec3 to, float most) {
    const auto way = to - from;
    const float length = size(way);
    return length <= most ? to : from + way * (most / length);
}
Shape upright(float height, float radius) { // The origin is at the feet.
    return capsule(height, radius).moved({.at = {0, .5f * height, 0}});
}
} // namespace

struct Character::Walker final : Actor, JPH::CharacterContactListener {
    WorldData* world;
    CharacterSettings s;
    Shape standing, ducked, inside, insideDucked;
    JPH::Ref<JPH::CharacterVirtual> virtual_;
    Body body;
    // Input.
    glm::vec3 wish{0}, kick{0};
    float jump = 0, jumpAge = 1e9f;
    bool ducking = false, flying = false, cutting = false;
    // State.
    glm::vec3 before{0}, now{0};      // Position of the feet.
    glm::vec3 walk{0}, real{0}, base{0}; // Velocities: relative to the ground, in the world, of the ground.
    glm::vec3 frame{0};               // Velocity of the reference frame while walking on a moving body.
    Body carrier;                     // The body that carries the character.
    float glideBefore = 0, glide = 0; // Vertical offset of where() from the feet while it smooths a stair.
    float air = 0, sinceJump = 1e9f, hit = 0, turn = 0;
    bool small = false, leapt = false, rising = false, brink = false;
    Ground ground;
    std::vector<std::uint32_t> touched, touching; // Slots of dynamic bodies.

    Walker(WorldData& data, const CharacterSettings& settings) : world(&data), s(checked(settings)) {
        standing = upright(s.height, s.radius);
        ducked = upright(s.crouched, s.radius);
        // Smaller than the character: other bodies collide with CharacterVirtual, which has a limited strength, instead
        // of with this kinematic body, which cannot be stopped.
        const float r = .9f * s.radius;
        inside = capsule(s.height - .2f * s.radius, r).moved({.at = {0, .5f * s.height, 0}});
        insideDucked = capsule(std::max(2 * r, s.crouched - .2f * s.radius), r).moved({.at = {0, .5f * s.crouched, 0}});
        body = data.add(inside, {.at = s.at, .motion = Motion::driven, .layer = s.layer, .material = s.material, .mass = s.mass, .tag = s.tag});
        data.find(body)->held = true;
        data.enter(this);
        JPH::CharacterVirtualSettings v;
        v.mID = JPH::CharacterID(order + 1);
        v.mShape = ShapeAccess::get(standing);
        v.mUp = JPH::Vec3::sAxisY();
        v.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -s.radius); // Only contacts on the lower hemisphere support it.
        v.mMaxSlopeAngle = s.slope;
        v.mEnhancedInternalEdgeRemoval = true;
        v.mMass = s.mass;
        v.mMaxStrength = s.strength;
        virtual_ = new JPH::CharacterVirtual(&v, JPH::RVec3(to(s.at)), JPH::Quat::sIdentity(), &data.system);
        virtual_->SetListener(this);
        before = now = s.at;
        look();
    }
    // Movement is relative to the carrying body. after() adds the motion of that body.
    void OnAdjustBodyVelocity(const JPH::CharacterVirtual*, const JPH::Body&, JPH::Vec3& linear, JPH::Vec3&) override {
        linear -= to(frame);
    }
    ~Walker() override {
        if (!world)
            return;
        const std::unique_lock lock(world->guard);
        world->leave(this);
        if (world->find(body))
            world->removeBody(body.slot);
        virtual_ = nullptr;
    }
    void leave() override {
        virtual_ = nullptr;
        world = nullptr;
        body = {};
        ground = {};
    }

    // Accepts all bodies except the own one and those it ignores.
    struct Others final : JPH::BodyFilter {
        const WorldData& world;
        std::uint32_t own;
        Others(const WorldData& world, std::uint32_t own) : world(world), own(own) {}
        bool ShouldCollide(const JPH::BodyID& id) const override { return id.GetIndex() != own && !world.joined(id.GetIndex(), own); }
    };
    [[nodiscard]] JPH::ObjectLayer layer() const { return layerOf(s.layer, Kind::moving); }

    void shift(glm::vec3 by) override {
        if (!virtual_)
            return;
        virtual_->SetPosition(virtual_->GetPosition() + JPH::RVec3(to(by)));
        before += by, now += by, ground.at += by;
        const Others others(*world, body.slot); // The contacts have to be found again after the shift.
        virtual_->RefreshContacts(world->system.GetDefaultBroadPhaseLayerFilter(layer()), world->system.GetDefaultLayerFilter(layer()), others, {}, *world->scratch);
    }
    void look() { // Updates the ground contact without moving.
        const Others others(*world, body.slot);
        virtual_->RefreshContacts(world->system.GetDefaultBroadPhaseLayerFilter(layer()), world->system.GetDefaultLayerFilter(layer()), others, {}, *world->scratch);
        stand();
    }
    void stand(bool walked = false) {
        ground = {};
        brink = false;
        using State = JPH::CharacterBase::EGroundState;
        const auto state = virtual_->GetGroundState();
        const auto id = virtual_->GetGroundBodyID();
        if ((state != State::OnGround && state != State::OnSteepGround) || id.IsInvalid())
            return;
        const auto& slot = world->slots[id.GetIndex()];
        if (!slot.version)
            return;
        ground.body = world->handle(id.GetIndex());
        ground.at = to(JPH::Vec3(virtual_->GetGroundPosition()));
        ground.normal = to(virtual_->GetGroundNormal());
        ground.steep = state == State::OnSteepGround;
        const auto* made = static_cast<const Stuff*>(virtual_->GetGroundMaterial());
        ground.material = made && made->id != Stuff::none ? Id(std::uint16_t(made->id)) : slot.material;
        if (ground.steep && walked) { // The lower hemisphere touches the edge of a walkable face.
            const auto in = ground.at - .02f * flat(ground.normal) / std::max(1e-3f, size(flat(ground.normal)));
            const auto from = JPH::RVec3(to(in + glm::vec3(0, .05f, 0)));
            JPH::RayCastResult found;
            if (slot.body->GetTransformedShape().CastRay({from, {0, -.1f, 0}}, found) && found.mFraction > 0) {
                const auto top = slot.body->GetWorldSpaceSurfaceNormal(found.mSubShapeID2, from + JPH::Vec3(0, -.1f * found.mFraction, 0));
                brink = top.GetY() >= virtual_->GetCosMaxSlopeAngle();
                if (brink)
                    ground.normal = to(top), ground.steep = false;
            }
        }
    }
    // Slope in the direction `way`, as height per distance: of the supporting faces, and including edges under the
    // lower hemisphere.
    struct Rise {
        float face = 0, edge = 0;
    };
    [[nodiscard]] Rise incline(glm::vec3 way) const {
        float face = -100, edge = -100;
        for (const auto& contact : virtual_->GetActiveContacts()) {
            if (!contact.mHadCollision || contact.mWasDiscarded || contact.mIsSensorB || contact.mBodyB.IsInvalid())
                continue;
            const auto normal = contact.mContactNormal;
            const auto& slot = world->slots[contact.mBodyB.GetIndex()];
            if (!slot.version || normal.GetY() < virtual_->GetCosMaxSlopeAngle())
                continue;
            const auto flat = slot.body->GetWorldSpaceSurfaceNormal(contact.mSubShapeIDB, contact.mPosition);
            const float climb = -(normal.GetX() * way.x + normal.GetZ() * way.z) / normal.GetY();
            auto& most = flat.Dot(normal) > .9995f ? face : edge;
            most = std::max(most, climb);
        }
        Rise out;
        out.face = face > -100 ? face : 0;
        out.edge = std::max(edge, out.face);
        return out;
    }
    [[nodiscard]] bool on() const { return ground && !ground.steep; }

    void open() override {
        leapt = false;
        hit = 0;
        turn = 0;
    }
    void duck() {
        if (ducking == small)
            return;
        const Others others(*world, body.slot);
        // Maximum penetration that is accepted after the change: 1.5 times the penetration slop.
        if (!virtual_->SetShape(ShapeAccess::get(ducking ? ducked : standing), 1.5f * world->system.GetPhysicsSettings().mPenetrationSlop,
                                world->system.GetDefaultBroadPhaseLayerFilter(layer()), world->system.GetDefaultLayerFilter(layer()), others, {}, *world->scratch))
            return;
        small = ducking;
        if (auto* slot = world->find(body))
            world->dress(*slot, small ? insideDucked : inside);
    }
    void act(float tick) override {
        duck();
        jumpAge += tick;
        sinceJump += tick;
        const auto gravity = to(world->system.GetGravity());
        const float g = std::max(.01f, -gravity.y);

        const bool was = on() && !rising;
        const auto lift = drift(ground.body); // Read again because the velocity of the ground can change between steps.
        if (const auto* slot = world->find(ground.body); slot && slot->motion != Motion::still && on())
            turn += slot->body->GetAngularVelocity().GetY() * tick;
        glm::vec3 speed;
        float rise = 0;
        bool walks = false;
        if (flying) {
            walk = toward(walk, wish, (size(wish) > 0 ? s.speedUp : s.slowDown) * tick);
            speed = walk;
            base = glm::vec3(0);
            rising = false;
        } else if (was) {
            base = lift;
            const auto goal = flat(wish);
            // Deceleration applies when slowing down and when reversing.
            const bool faster = glm::dot(goal, walk) >= 0 && size(goal) >= size(walk) - 1e-3f;
            walk = toward(walk, goal, (faster ? s.speedUp : s.slowDown) * tick);
            // The speed along a slope equals that on level ground. Without input the character does not slide.
            if (const float fast = size(walk); fast > 1e-3f) {
                const auto [face, edge] = incline(walk / fast);
                rise = face;
                speed = base + (walk + glm::vec3(0, rise * fast, 0)) / std::sqrt(1 + rise * rise) + glm::vec3(0, (edge - rise) * fast, 0);
            } else {
                speed = base;
            }
            walks = true;
        } else {
            // The horizontal velocity starts as that of the ground and is steered by the input.
            const auto home = flat(base);
            const auto goal = home + flat(wish);
            const auto level = toward(flat(real), goal, (size(flat(wish)) > 0 ? s.inAir : s.inAirStop) * tick);
            speed = {level.x, real.y + gravity.y * (real.y > 0 ? s.gravity : s.fall) * tick, level.z};
            walk = level - home;
            if (cutting && rising && speed.y > 0)
                speed.y *= .5f;
        }
        cutting = false;
        if (kick != glm::vec3(0)) {
            speed += kick / s.mass;
            walk += flat(kick) / s.mass;
            if (kick.y > 0 && kick.y / s.mass > 2 * g * tick)
                rising = true, walks = false;
            kick = glm::vec3(0);
        }
        const bool can = was || (air <= s.late && sinceJump > air + 2 * tick && !flying);
        if (jump > 0 && jumpAge <= s.early + tick && can && !flying) {
            // Subtracts half a step of gravity so that the height does not depend on the step length.
            speed = {base.x + walk.x, std::max(0.f, base.y) + std::sqrt(2 * g * s.gravity * jump) - .5f * g * s.gravity * tick, base.z + walk.z};
            jump = 0;
            sinceJump = 0;
            leapt = rising = true;
            walks = false;
        }
        if (jumpAge > s.early + tick)
            jump = 0;

        before = now;
        glideBefore = glide;
        const float fallen = speed.y - lift.y;
        frame = walks ? base : glm::vec3(0);
        const auto& wide = world->system.GetDefaultBroadPhaseLayerFilter(layer());
        const auto& fine = world->system.GetDefaultLayerFilter(layer());
        const Others others(*world, body.slot);
        const JPH::Vec3 down(0, -s.stair - .1f, 0);
        JPH::CharacterVirtual::ExtendedUpdateSettings extended;
        extended.mWalkStairsStepUp = JPH::Vec3(0, walks ? s.stair : 0, 0);
        extended.mStickToFloorStepDown = walks ? down : JPH::Vec3::sZero();
        virtual_->SetLinearVelocity(to(speed - frame));
        virtual_->ExtendedUpdate(tick, world->system.GetGravity(), extended, wide, fine, others, {}, *world->scratch);
        if (walks && !virtual_->IsSupported()) // Keeps contact beyond the crest of a slope.
            virtual_->StickToFloor(down, wide, fine, others, {}, *world->scratch);
        now = to(JPH::Vec3(virtual_->GetPosition()));
        if (!finite(now)) {
            now = before;
            virtual_->SetPosition(JPH::RVec3(to(now)));
            world->report("A character left the range of the simulation and was reset to its last position. Look for a very large impulse or speed");
        }
        stand(was);
        const auto went = now - before;
        real = went / tick;
        if (walks) { // The height of a stair does not count as vertical velocity.
            real.y = rise * size(flat(real));
            real += frame;
        } else if (const float fast = size(real), most = size(speed); fast > most) {
            real *= fast > 0 ? most / fast : 0; // Contacts can only reduce the speed.
        }
        if (rising && real.y <= .05f)
            rising = false;
        const bool is = on() && !rising;
        if (is && !was && !flying) {
            hit = std::max(hit, -fallen);
            base = drift(ground.body);
            walk = flat(real) - flat(base);
        }
        carrier = is && walks ? ground.body : Body{};
        air = is ? 0 : air + tick;
        if (flying)
            walk = real;

        // The feet change height at once on a stair. where() smooths the difference.
        float step = walks && is ? went.y - rise * size(flat(went)) : 0;
        if (std::abs(step) < .01f)
            step = 0;
        glide = (glide + step) / (s.smooth > 0 ? 1 + tick / s.smooth : INFINITY);
        glide = std::clamp(glide, -s.stair - .1f, s.stair + .1f);

        if (auto* slot = world->find(body); slot)
            world->bodies().MoveKinematic(slot->body->GetID(), JPH::RVec3(to(now + frame * tick)), JPH::Quat::sIdentity(), tick);
        meet(speed);
        frame = glm::vec3(0);
    }
    // Called after the bodies moved. Applies the motion of the carrying body.
    void after(float) override {
        const auto* slot = world->find(carrier);
        if (!slot || slot->motion == Motion::still)
            return;
        const Pose next{to(JPH::Vec3(slot->body->GetPosition())), to(slot->body->GetRotation())};
        const auto way = next * (slot->now.inverse() * now) - now;
        if (!finite(way) || way == glm::vec3(0))
            return;
        // Static geometry stops this motion.
        const auto middle = now + glm::vec3(0, .5f * (small ? s.crouched : s.height), 0);
        const JPH::RRayCast ray(JPH::RVec3(to(middle)), to(way));
        JPH::RayCastResult found;
        const Others others(*world, body.slot);
        const JPH::SpecifiedBroadPhaseLayerFilter walls{JPH::BroadPhaseLayer(JPH::BroadPhaseLayer::Type(Kind::still))};
        float part = 1;
        if (world->system.GetNarrowPhaseQueryNoLock().CastRay(ray, found, walls, world->system.GetDefaultLayerFilter(layer()), others))
            part = std::max(0.f, found.mFraction - s.radius / size(way));
        now += part * way;
        virtual_->SetPosition(JPH::RVec3(to(now)));
    }
    // Velocity of a body at the position of the character.
    [[nodiscard]] glm::vec3 drift(Body on) const {
        const auto* slot = world->find(on);
        return slot && slot->motion != Motion::still ? to(slot->body->GetPointVelocity(JPH::RVec3(to(now)))) : glm::vec3(0);
    }
    template <class Each> void all(Each&& each) {
        each(wish), each(kick), each(jump), each(jumpAge), each(ducking), each(flying), each(cutting), each(before), each(now), each(walk), each(real), each(base), each(frame);
        each(carrier.slot), each(carrier.version), each(glideBefore), each(glide), each(air), each(sinceJump), each(hit), each(turn), each(small), each(leapt), each(rising), each(brink);
        each(ground.body.slot), each(ground.body.version), each(ground.at), each(ground.normal), each(ground.material.value), each(ground.steep);
    }
    void save(JPH::StateRecorder& out) const override {
        const_cast<Walker*>(this)->all([&](const auto& value) { out.Write(value); });
        out.Write(std::uint32_t(touched.size()));
        for (const auto index : touched)
            out.Write(index);
        virtual_->SaveState(out);
    }
    void load(JPH::StateRecorder& in) override {
        const bool was = small;
        all([&](auto& value) { in.Read(value); });
        for (auto* one : {&carrier, &ground.body})
            one->owner = one->version ? world->owner : 0;
        JPH::Array<std::uint32_t> list;
        in.Read(list);
        touched.assign(list.begin(), list.end());
        std::erase_if(touched, [&](std::uint32_t index) { return index >= world->used || !world->slots[index].version; });
        if (small != was) {
            const Others others(*world, body.slot);
            virtual_->SetShape(ShapeAccess::get(small ? ducked : standing), FLT_MAX, world->system.GetDefaultBroadPhaseLayerFilter(layer()), world->system.GetDefaultLayerFilter(layer()), others, {},
                               *world->scratch);
            if (auto* slot = world->find(body)) {
                slot->shape = small ? insideDucked : inside;
                slot->body->SetShapeInternal(ShapeAccess::get(slot->shape), false);
            }
        }
        virtual_->RestoreState(in);
    }
    // Reports contacts with dynamic bodies, like those of a body.
    void meet(glm::vec3 speed) {
        touching.clear();
        for (const auto& contact : virtual_->GetActiveContacts()) {
            if (!contact.mHadCollision || contact.mIsSensorB || contact.mBodyB.IsInvalid())
                continue;
            const auto index = contact.mBodyB.GetIndex();
            const auto& slot = world->slots[index];
            if (!slot.version || slot.motion == Motion::still || std::ranges::contains(touching, index))
                continue;
            touching.push_back(index);
            if (std::ranges::contains(touched, index))
                continue;
            const auto normal = -to(contact.mContactNormal);
            const auto way = speed - to(contact.mLinearVelocity);
            const float closing = std::max(0.f, glm::dot(way, normal));
            const auto* made = static_cast<const Stuff*>(contact.mMaterial);
            const float other = slot.motion == Motion::moving ? slot.body->GetMotionProperties()->GetInverseMassUnchecked() : 0;
            world->contacts.push_back({.type = Contact::Type::began, .a = body, .b = world->handle(index), .tagA = s.tag, .tagB = slot.tag, .materialA = s.material,
                                       .materialB = made && made->id != Stuff::none ? Id(std::uint16_t(made->id)) : slot.material, .at = to(JPH::Vec3(contact.mPosition)),
                                       .normal = normal, .speed = closing, .slide = size(way - normal * glm::dot(way, normal)), .impulse = closing / (1 / s.mass + other)});
        }
        for (const auto index : touched)
            if (!std::ranges::contains(touching, index) && world->slots[index].version)
                world->contacts.push_back({.type = Contact::Type::ended, .a = body, .b = world->handle(index), .tagA = s.tag, .tagB = world->slots[index].tag});
        std::swap(touched, touching);
    }
};

Character::Character(World& world, const CharacterSettings& settings) {
    auto& data = Access::data(world);
    const std::unique_lock lock(data.guard);
    walker = std::make_unique<Walker>(data, settings);
}
Character::~Character() = default;
Character::Character(Character&&) noexcept = default;
Character& Character::operator=(Character&&) noexcept = default;

void Character::move(glm::vec3 velocity) {
    if (finite(velocity))
        walker->wish = velocity;
}
void Character::jump(float height) {
    if (finite(height) && height > 0)
        walker->jump = height, walker->jumpAge = 0;
}
void Character::cut() {
    walker->cutting = true;
}
void Character::crouch(bool on) {
    walker->ducking = on;
}
void Character::fly(bool on) {
    walker->flying = on;
}
void Character::push(glm::vec3 impulse) {
    if (finite(impulse))
        walker->kick += impulse;
}
void Character::place(glm::vec3 feet) {
    auto& w = *walker;
    if (!w.world || !finite(feet))
        return;
    const std::unique_lock lock(w.world->guard);
    w.virtual_->SetPosition(JPH::RVec3(to(feet)));
    w.virtual_->SetLinearVelocity(JPH::Vec3::sZero());
    w.before = w.now = feet;
    w.walk = w.real = w.base = w.kick = glm::vec3(0);
    w.glide = w.glideBefore = 0;
    w.rising = false;
    if (auto* slot = w.world->find(w.body)) {
        w.world->bodies().SetPositionAndRotation(slot->body->GetID(), JPH::RVec3(to(feet)), JPH::Quat::sIdentity(), JPH::EActivation::Activate);
        slot->before = slot->now = {feet};
        w.world->track(w.body.slot);
    }
    w.look();
}
void Character::settings(const CharacterSettings& settings) {
    auto next = checked(settings);
    auto& w = *walker;
    next.height = w.s.height, next.radius = w.s.radius, next.crouched = w.s.crouched;
    next.layer = w.s.layer, next.tag = w.s.tag;
    w.s = next;
    if (w.virtual_) {
        w.virtual_->SetMass(next.mass);
        w.virtual_->SetMaxStrength(next.strength);
        w.virtual_->SetMaxSlopeAngle(next.slope);
    }
}
glm::vec3 Character::where() const {
    const auto& w = *walker;
    const float part = w.world ? w.world->blend : 1;
    auto at = w.before + (w.now - w.before) * part;
    at.y -= w.glideBefore + (w.glide - w.glideBefore) * part;
    return at;
}
glm::vec3 Character::exact() const {
    return walker->now;
}
glm::vec3 Character::velocity() const {
    return walker->real;
}
glm::vec3 Character::walking() const {
    return walker->on() ? walker->real - walker->base : walker->real;
}
bool Character::grounded() const {
    return walker->on() && !walker->rising;
}
const Ground& Character::ground() const {
    return walker->ground;
}
float Character::airborne() const {
    return walker->air;
}
bool Character::jumped() const {
    return walker->leapt;
}
float Character::landed() const {
    return walker->hit;
}
float Character::turned() const {
    return walker->turn;
}
bool Character::crouched() const {
    return walker->small;
}
float Character::height() const {
    return walker->small ? walker->s.crouched : walker->s.height;
}
Body Character::body() const {
    return walker->body;
}
const CharacterSettings& Character::settings() const {
    return walker->s;
}
} // namespace raysynapse::physics
