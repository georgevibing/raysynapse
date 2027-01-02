#include "internal.hpp"

#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>

#include <algorithm>

namespace raysynapse::physics {
namespace detail {
Asked::Asked(const WorldData& world, const Filter& filter) : world(world), layers(filter.layers.bits), ignore(UINT32_MAX), group(0), triggers(filter.triggers) {
    if (const auto* slot = world.find(filter.ignore)) {
        ignore = filter.ignore.slot;
        group = slot->group; // Excludes the limbs of the character that asks.
    }
}
bool Asked::ShouldCollide(const JPH::BodyID& body) const {
    const auto index = body.GetIndex();
    return index != ignore && (!group || world.slots[index].group != group);
}
static Hit hit(const WorldData& world, const JPH::BodyID& id, const JPH::SubShapeID& part, glm::vec3 at, glm::vec3 normal, float distance) {
    const auto& slot = world.slots[id.GetIndex()];
    Hit out{.body = world.handle(id.GetIndex()), .tag = slot.tag, .distance = distance, .at = at, .normal = normal};
    const auto* shape = slot.body->GetShape();
    const auto made = static_cast<const Stuff*>(shape->GetMaterial(part))->id;
    out.material = made == Stuff::none ? slot.material : Id(std::uint16_t(made));
    if (shape->GetSubType() == JPH::EShapeSubType::StaticCompound) {
        JPH::SubShapeID rest;
        const auto& compound = static_cast<const JPH::StaticCompoundShape&>(*shape);
        out.part = compound.GetCompoundUserData(compound.GetSubShapeIndexFromID(part, rest));
    }
    return out;
}
static bool asked(glm::vec3 from, glm::vec3 way) {
    return finite(from) && finite(way) && way != glm::vec3(0);
}
void WorldData::note(Question question) const {
    const std::scoped_lock lock(questionGuard);
    if (questions.size() >= mostQuestions)
        questions.erase(questions.begin(), questions.begin() + mostQuestions / 8);
    questions.push_back(std::move(question));
}
} // namespace detail
using namespace detail;

// Implementations of the queries. The public functions below also record them for draw().
static std::optional<Hit> askRay(const WorldData* data, glm::vec3 from, glm::vec3 way, const Filter& filter) {
    const std::shared_lock lock(data->guard);
    if (!asked(from, way))
        return std::nullopt;
    const Asked only(*data, filter);
    const JPH::RRayCast ray(JPH::RVec3(to(from)), to(way));
    JPH::RayCastResult found;
    if (!data->system.GetNarrowPhaseQueryNoLock().CastRay(ray, found, only, only, only))
        return std::nullopt;
    const auto at = ray.GetPointOnRay(found.mFraction);
    const auto& body = *data->slots[found.mBodyID.GetIndex()].body;
    auto normal = to(body.GetWorldSpaceSurfaceNormal(found.mSubShapeID2, at));
    if (glm::dot(normal, way) > 0) // Back face of a triangle, or a start inside the shape.
        normal = -normal;
    return hit(*data, found.mBodyID, found.mSubShapeID2, to(JPH::Vec3(at)), normal, found.mFraction * to(way).Length());
}
static std::vector<Hit> askThrough(const WorldData* data, glm::vec3 from, glm::vec3 way, const Filter& filter) {
    const std::shared_lock lock(data->guard);
    std::vector<Hit> out;
    if (!asked(from, way))
        return out;
    const Asked only(*data, filter);
    const JPH::RRayCast ray(JPH::RVec3(to(from)), to(way));
    JPH::AllHitCollisionCollector<JPH::CastRayCollector> found;
    data->system.GetNarrowPhaseQueryNoLock().CastRay(ray, {}, found, only, only, only);
    std::ranges::sort(found.mHits, [](const auto& a, const auto& b) {
        return std::tuple(a.mFraction, a.mBodyID.GetIndex(), a.mSubShapeID2.GetValue()) < std::tuple(b.mFraction, b.mBodyID.GetIndex(), b.mSubShapeID2.GetValue());
    });
    for (const auto& one : found.mHits) {
        const auto body = data->handle(one.mBodyID.GetIndex());
        if (std::ranges::contains(out, body, &Hit::body)) // Keeps the nearest hit of each body.
            continue;
        const auto at = ray.GetPointOnRay(one.mFraction);
        auto normal = to(data->slots[body.slot].body->GetWorldSpaceSurfaceNormal(one.mSubShapeID2, at));
        if (glm::dot(normal, way) > 0)
            normal = -normal;
        out.push_back(hit(*data, one.mBodyID, one.mSubShapeID2, to(JPH::Vec3(at)), normal, one.mFraction * to(way).Length()));
    }
    return out;
}
static std::optional<Hit> askSweep(const WorldData* data, const Shape& shape, const Pose& from, glm::vec3 way, const Filter& filter) {
    const std::shared_lock lock(data->guard);
    const auto turn = unit(from.turn);
    if (!shape.solid() || !turn || !asked(from.at, way))
        return std::nullopt;
    const Asked only(*data, filter);
    const auto* cast = ShapeAccess::get(shape);
    const auto start = JPH::RMat44::sRotationTranslation(to(*turn), JPH::RVec3(to(from.at)));
    JPH::ShapeCastSettings settings;
    settings.mReturnDeepestPoint = true;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> found;
    data->system.GetNarrowPhaseQueryNoLock().CastShape(JPH::RShapeCast::sFromWorldTransform(cast, JPH::Vec3::sOne(), start, to(way)), settings, JPH::RVec3::sZero(), found, only, only, only);
    if (!found.HadHit())
        return std::nullopt;
    const auto normal = -found.mHit.mPenetrationAxis.NormalizedOr(to(way).Normalized());
    return hit(*data, found.mHit.mBodyID2, found.mHit.mSubShapeID2, to(found.mHit.mContactPointOn2), to(normal), found.mHit.mFraction * to(way).Length());
}
static std::vector<Body> askOverlap(const WorldData* data, const Shape& shape, const Pose& pose, const Filter& filter) {
    const std::shared_lock lock(data->guard);
    std::vector<Body> out;
    const auto turn = unit(pose.turn);
    if (!shape.solid() || !turn || !finite(pose.at))
        return out;
    const Asked only(*data, filter);
    const auto* own = ShapeAccess::get(shape);
    const auto centre = JPH::RMat44::sRotationTranslation(to(*turn), JPH::RVec3(to(pose.at))).PreTranslated(own->GetCenterOfMass());
    struct Bodies final : JPH::CollideShapeCollector {
        std::vector<std::uint32_t> list;
        void AddHit(const JPH::CollideShapeResult& result) override {
            if (list.empty() || list.back() != result.mBodyID2.GetIndex())
                list.push_back(result.mBodyID2.GetIndex());
        }
    } found;
    data->system.GetNarrowPhaseQueryNoLock().CollideShape(own, JPH::Vec3::sOne(), centre, {}, JPH::RVec3::sZero(), found, only, only, only);
    std::ranges::sort(found.list);
    const auto same = std::ranges::unique(found.list);
    found.list.erase(same.begin(), same.end());
    for (const auto index : found.list)
        out.push_back(data->handle(index));
    return out;
}

std::optional<Hit> World::ray(glm::vec3 from, glm::vec3 way, const Filter& filter) const {
    const auto found = askRay(data.get(), from, way, filter);
    if (data->asking) {
        WorldData::Question question{.from = from, .way = way};
        if (found)
            question.found.push_back({found->at, found->normal});
        data->note(std::move(question));
    }
    return found;
}
std::vector<Hit> World::through(glm::vec3 from, glm::vec3 way, const Filter& filter) const {
    auto found = askThrough(data.get(), from, way, filter);
    if (data->asking) {
        WorldData::Question question{.from = from, .way = way};
        for (const auto& one : found)
            question.found.push_back({one.at, one.normal});
        data->note(std::move(question));
    }
    return found;
}
std::optional<Hit> World::sweep(const Shape& shape, const Pose& from, glm::vec3 way, const Filter& filter) const {
    const auto found = askSweep(data.get(), shape, from, way, filter);
    if (data->asking && shape.solid()) {
        WorldData::Question question{.from = from.at, .way = way, .turn = from.turn, .shape = shape};
        if (found) {
            question.found.push_back({found->at, found->normal});
            question.way *= found->distance / glm::length(way); // Shortened to the hit.
        }
        data->note(std::move(question));
    }
    return found;
}
std::vector<Body> World::overlap(const Shape& shape, const Pose& pose, const Filter& filter) const {
    auto found = askOverlap(data.get(), shape, pose, filter);
    if (data->asking && shape.solid()) {
        WorldData::Question question{.from = pose.at, .turn = pose.turn, .shape = shape, .overlap = true};
        for (const auto body : found)
            question.found.push_back({where(body).at, glm::vec3(0)});
        data->note(std::move(question));
    }
    return found;
}
} // namespace raysynapse::physics
