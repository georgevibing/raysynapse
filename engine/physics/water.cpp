#include "water.hpp"
#include "internal.hpp"

#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>

#include <algorithm>

namespace engine::physics {
using namespace detail;
namespace {
constexpr float lightest = 20; // A ball of foam floats as if it had a twentieth of the weight of water. Less would shake.
constexpr float calm = 2;      // How fast bobbing ends, for each second.
} // namespace

struct Water::Pool final : Actor {
    WorldData* world;
    WaterSettings s;
    struct In {
        std::uint32_t slot, version;
        float surface; // Where it was when this body was last looked at.
    };
    std::vector<In> in, next;
    std::vector<Splash> news;
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;

    Pool(WorldData& data, const WaterSettings& settings) : world(&data), s(settings) {
        if (!finite(s.minimum) || !finite(s.maximum) || !(s.minimum.x < s.maximum.x) || !(s.minimum.y < s.maximum.y) || !(s.minimum.z < s.maximum.z))
            refuse("WaterSettings::minimum is not below its maximum on all three axes");
        if (!(s.density > 0) || !finite(s.density))
            refuse("The density of the water is " + number(s.density) + ". Give kilograms in a cubic metre, above 0");
        if (!finite(s.flow) || !(s.drag >= 0) || !finite(s.drag) || !(s.spinDrag >= 0) || !finite(s.spinDrag))
            refuse("WaterSettings::flow needs numbers, and drag and spinDrag start at 0");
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
        const auto& from = world ? world->origin : glm::vec3(0); // Waves stay where they were when everything moves.
        const float high = s.waves ? s.waves({x - from.x, z - from.z}, time) : 0;
        return s.maximum.y + (finite(high) ? high : 0);
    }
    [[nodiscard]] bool beside(glm::vec3 at) const { return at.x < s.minimum.x || at.x > s.maximum.x || at.z < s.minimum.z || at.z > s.maximum.z || at.y < s.minimum.y; }

    void act(float tick) override {
        const double time = double(world->stepCount) * double(tick);
        const float crest = s.waves ? 50.f : 0.f; // No wave of a game is higher. The search only takes a little longer.
        found.Reset();
        struct Moving final : JPH::BroadPhaseLayerFilter {
            bool ShouldCollide(JPH::BroadPhaseLayer layer) const override { return JPH::BroadPhaseLayer::Type(layer) == JPH::BroadPhaseLayer::Type(Kind::moving); }
        } moving;
        struct Carried final : JPH::ObjectLayerFilter {
            std::uint32_t bits;
            explicit Carried(std::uint32_t bits) : bits(bits) {}
            bool ShouldCollide(JPH::ObjectLayer layer) const override { return bits >> gameLayer(layer) & 1; }
        } carried(s.layers.bits);
        world->system.GetBroadPhaseQuery().CollideAABox(JPH::AABox(to(s.minimum), to(s.maximum + glm::vec3(0, crest, 0))), found, moving, carried);
        std::sort(found.mHits.begin(), found.mHits.end(), [](JPH::BodyID a, JPH::BodyID b) { return a.GetIndex() < b.GetIndex(); });
        next.clear();
        auto old = in.begin();
        const auto out = [&](const In& one) {
            if (one.slot < world->slots.size() && world->slots[one.slot].version == one.version) {
                auto& slot = world->slots[one.slot];
                world->wake(slot); // The water went away below it.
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
    // True when some of it is under water.
    bool carry(Slot& slot, const JPH::AABox& bounds, JPH::Vec3 centre, float surface, double time, float tick, bool entered) {
        auto& body = *slot.body;
        auto normal = JPH::Vec3::sAxisY();
        if (s.waves) { // The plane that fits the water below the whole of it.
            const auto half = bounds.GetExtent();
            const float x = std::max(.05f, half.GetX()), z = std::max(.05f, half.GetZ());
            const float right = wave(centre.GetX() + x, centre.GetZ(), time), left = wave(centre.GetX() - x, centre.GetZ(), time);
            const float front = wave(centre.GetX(), centre.GetZ() + z, time), back = wave(centre.GetX(), centre.GetZ() - z, time);
            surface = .2f * (surface + right + left + front + back);
            normal = JPH::Vec3((left - right) / (2 * x), 1, (back - front) / (2 * z)).Normalized();
        }
        if (bounds.mMin.GetY() > surface + bounds.GetExtent().Length() || bounds.mMax.GetY() < s.minimum.y)
            return false;
        const JPH::RVec3 top(centre.GetX(), surface, centre.GetZ());
        float all = 0, under = 0;
        JPH::Vec3 middle;
        body.GetSubmergedVolume(top, normal, all, under, middle);
        if (!(under > 0) || !(all > 0))
            return false;
        const auto velocity = body.GetPointVelocity(JPH::RVec3(centre + middle));
        const float part = std::min(1.f, under / all);
        if (entered)
            news.push_back({world->handle(body.GetID().GetIndex()), slot.tag, {centre.GetX(), surface, centre.GetZ()}, std::max(0.f, -velocity.GetY()), true});
        if (slot.motion != Motion::moving)
            return true;
        const float mass = 1 / body.GetMotionProperties()->GetInverseMass();
        const float buoyancy = std::min(lightest, s.density * all / mass);
        body.ApplyBuoyancyImpulse(all, under, middle, buoyancy, 0, s.spinDrag, JPH::Vec3::sZero(), world->system.GetGravity(), tick);
        // Drag by the area that it shows to the water that passes. It never does more than to stop it in the water.
        const auto passes = to(s.flow) - velocity;
        const float speed = passes.Length();
        const auto size = body.GetShape()->GetLocalBounds().GetSize();
        const auto spin = body.GetRotation().InverseRotate(body.GetAngularVelocity());
        if (spin.LengthSq() > 1e-6f) { // The same for what turns: its ends sweep through the water.
            const auto to4 = size * size * size * size;
            const JPH::Vec3 sweep(size.GetX() * (to4.GetY() + to4.GetZ()), size.GetY() * (to4.GetZ() + to4.GetX()), size.GetZ() * (to4.GetX() + to4.GetY()));
            const auto brake = body.GetRotation() * (spin * spin.Abs() * sweep * (-buoyancy * mass / all * s.drag * part * tick / 64));
            const auto slower = body.GetInverseInertia().Multiply3x3(brake);
            const float most = body.GetAngularVelocity().Length(), change = slower.Length();
            body.AddAngularImpulse(change > most ? brake * (most / change) : brake);
        }
        if (speed > 1e-4f) {
            const auto way = body.GetRotation().InverseRotate(passes / speed).Abs();
            const float area = way.GetX() * size.GetY() * size.GetZ() + way.GetY() * size.GetZ() * size.GetX() + way.GetZ() * size.GetX() * size.GetY();
            const float density = buoyancy * mass / all;
            auto change = passes * std::min(1.f, .5f * density * s.drag * area * part * speed * tick / mass);
            change += JPH::Vec3(0, passes.GetY() * std::min(1.f, calm * part * tick), 0);
            body.AddImpulse(change * mass, JPH::RVec3(centre + middle));
        }
        return true;
    }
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
        pool->world->report("Water::level() needs a height above WaterSettings::minimum. The water keeps its own");
}
void Water::flow(glm::vec3 velocity) {
    if (finite(velocity))
        pool->s.flow = velocity;
    else if (pool->world)
        pool->world->report("Water::flow() needs numbers");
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
} // namespace engine::physics
