#include "breakable.hpp"
#include "internal.hpp"

#include "../render/debug-draw.hpp"
#include "notes.hpp"

#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/ManifoldBetweenTwoFaces.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>

#include <algorithm>
#include <numeric>

namespace raysynapse::physics {
using namespace detail;
namespace {
constexpr std::uint32_t none = UINT32_MAX;
constexpr float fading = .4f; // Time a removed piece takes to shrink to nothing, s.

struct Bounds {
    glm::vec3 low, high;
};
Bounds boundsOf(const Shape& shape, const Pose& pose) {
    const auto box = ShapeAccess::get(shape)->GetWorldSpaceBounds(JPH::Mat44::sRotationTranslation(to(pose.turn), to(pose * to(ShapeAccess::get(shape)->GetCenterOfMass()))), JPH::Vec3::sOne());
    return {to(box.mMin), to(box.mMax)};
}
bool apart(const Bounds& a, const Bounds& b, float gap) {
    return glm::any(glm::greaterThan(a.low, b.high + gap)) || glm::any(glm::greaterThan(b.low, a.high + gap));
}
glm::vec3 centreOf(const Piece& piece) { return piece.pose * to(ShapeAccess::get(piece.shape)->GetCenterOfMass()); }
void wrong(std::span<const Piece> pieces) {
    if (pieces.empty())
        refuse("Cracks need at least one piece");
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        if (!pieces[i].shape.solid())
            refuse("Piece " + std::to_string(i) + " has no shape with a volume. Use a hull, a box or a compound");
        if (!finite(pieces[i].pose.at) || !unit(pieces[i].pose.turn))
            refuse("Piece " + std::to_string(i) + " has a position or rotation that is not finite");
    }
}
// Union-find over `count` elements. The root of a group is its smallest index.
struct Groups {
    std::vector<std::uint32_t> parent;
    explicit Groups(std::size_t count) : parent(count) { std::iota(parent.begin(), parent.end(), 0u); }
    std::uint32_t top(std::uint32_t one) {
        while (parent[one] != one)
            one = parent[one] = parent[parent[one]];
        return one;
    }
    void join(std::uint32_t a, std::uint32_t b) {
        a = top(a), b = top(b);
        parent[std::max(a, b)] = std::min(a, b);
    }
};
} // namespace

std::vector<Bond> bondsOf(std::span<const Piece> pieces, float gap) {
    prepare();
    wrong(pieces);
    if (!(gap >= 0) || !finite(gap))
        refuse("The gap between pieces is " + number(gap) + " metres. It has to be 0 or more");
    std::vector<Bounds> bounds;
    for (const auto& piece : pieces)
        bounds.push_back(boundsOf(piece.shape, piece.pose));
    std::vector<Bond> bonds;
    JPH::CollideShapeSettings settings;
    settings.mMaxSeparationDistance = gap;
    settings.mCollectFacesMode = JPH::ECollectFacesMode::CollectFaces;
    const auto frame = [&](std::uint32_t i) { return JPH::Mat44::sRotationTranslation(to(*unit(pieces[i].pose.turn)), to(centreOf(pieces[i]))); };
    double all = 0;
    for (std::uint32_t a = 0; a < pieces.size(); ++a)
        for (std::uint32_t b = a + 1; b < pieces.size(); ++b) {
            if (apart(bounds[a], bounds[b], gap))
                continue;
            JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> found;
            JPH::CollisionDispatch::sCollideShapeVsShape(ShapeAccess::get(pieces[a].shape), ShapeAccess::get(pieces[b].shape), JPH::Vec3::sOne(), JPH::Vec3::sOne(), frame(a), frame(b),
                                                        JPH::SubShapeIDCreator(), JPH::SubShapeIDCreator(), settings, found);
            if (found.HadHit())
                std::ranges::sort(found.mHits, [](const auto& one, const auto& two) { return one.mPenetrationDepth > two.mPenetrationDepth; });
            Bond bond{a, b, glm::vec3(0), 0};
            for (const auto& hit : found.mHits) { // A compound has one hit for each pair of parts.
                JPH::ContactPoints on, off;
                JPH::ManifoldBetweenTwoFaces(hit.mContactPointOn1, hit.mContactPointOn2, hit.mPenetrationAxis, gap + .02f, hit.mShape1Face, hit.mShape2Face, on, off
#ifdef JPH_DEBUG_RENDERER
                                             , JPH::RVec3::sZero()
#endif
                );
                JPH::Vec3 middle = JPH::Vec3::sZero(), across = JPH::Vec3::sZero();
                for (const auto& point : on)
                    middle += point;
                middle /= float(on.size());
                for (JPH::uint i = 0; i < on.size(); ++i)
                    across += (on[i] - middle).Cross(on[(i + 1) % on.size()] - middle);
                const float area = std::max(1e-8f, .5f * across.Length());
                bond.at = (bond.at * bond.strength + to(middle) * area) / (bond.strength + area);
                bond.strength += area;
            }
            if (found.HadHit()) {
                bonds.push_back(bond);
                all += bond.strength;
            }
        }
    const float average = bonds.empty() ? 1 : float(all / double(bonds.size()));
    for (auto& bond : bonds)
        bond.strength = std::clamp(bond.strength / average, .1f, 10.f);
    // Drops contacts along an edge or at a corner when both pieces have a stronger joint.
    std::vector<float> best(pieces.size(), 0);
    for (const auto& bond : bonds)
        best[bond.a] = std::max(best[bond.a], bond.strength), best[bond.b] = std::max(best[bond.b], bond.strength);
    std::erase_if(bonds, [&](const Bond& bond) { return bond.strength <= .1f && best[bond.a] > .1f && best[bond.b] > .1f; });
    return bonds;
}

struct Cracks::Data {
    std::vector<Piece> pieces;
    std::vector<Bond> bonds;
    std::vector<glm::vec3> centres; // Centres of mass, in the space of the thing.
    std::vector<float> share;       // Fraction of the total mass.
    Shape whole;
    float volume = 0;
    float reach = 0;  // Radius within which a blow acts at full strength. It falls off with the square of the distance beyond.
    float facing = 0; // Average largest face of the bounds of a piece, m^2.
    std::uint64_t print = 0;
};
Cracks::Cracks(std::span<const Piece> pieces, std::span<const Bond> bonds) {
    prepare();
    wrong(pieces);
    auto made = std::make_shared<Data>();
    made->pieces.assign(pieces.begin(), pieces.end());
    for (auto& piece : made->pieces)
        piece.pose.turn = *unit(piece.pose.turn);
    made->bonds.assign(bonds.begin(), bonds.end());
    Groups groups(pieces.size());
    for (const auto& bond : bonds) {
        if (bond.a >= pieces.size() || bond.b >= pieces.size() || bond.a == bond.b || !finite(bond.at) || !(bond.strength > 0) || !finite(bond.strength))
            refuse("A joint needs two different pieces of the list, a finite position and a strength above 0");
        groups.join(bond.a, bond.b);
    }
    double volume = 0;
    for (const auto& piece : made->pieces) {
        made->centres.push_back(centreOf(piece));
        made->share.push_back(piece.shape.volume());
        volume += piece.shape.volume();
        const auto box = boundsOf(piece.shape, piece.pose);
        const auto size = box.high - box.low;
        made->facing += std::max({size.x * size.y, size.y * size.z, size.z * size.x}) / float(pieces.size());
    }
    made->volume = float(volume);
    for (auto& share : made->share)
        share = float(share / volume);
    for (;;) { // Connects every separate group to the nearest piece of the first group.
        std::uint32_t a = none, b = none;
        float nearest = INFINITY;
        for (std::uint32_t i = 0; i < pieces.size(); ++i)
            if (groups.top(i) != 0)
                for (std::uint32_t k = 0; k < pieces.size(); ++k)
                    if (groups.top(k) == 0)
                        if (const auto way = made->centres[i] - made->centres[k]; glm::dot(way, way) < nearest)
                            nearest = glm::dot(way, way), a = k, b = i;
        if (a == none)
            break;
        made->bonds.push_back({a, b, .5f * (made->centres[a] + made->centres[b]), .5f});
        groups.join(a, b);
    }
    for (const auto& bond : made->bonds)
        made->reach += (glm::distance(bond.at, made->centres[bond.a]) + glm::distance(bond.at, made->centres[bond.b])) * .75f / float(made->bonds.size());
    if (pieces.size() == 1) {
        made->whole = pieces[0].shape.moved(made->pieces[0].pose);
    } else {
        std::vector<physics::Part> parts;
        for (const auto& piece : made->pieces)
            parts.push_back({piece.shape, piece.pose});
        made->whole = compound(parts);
    }
    std::uint64_t hash = made->pieces.size() * 1099511628211u + made->bonds.size();
    const auto mix = [&](float value) {
        std::uint32_t word = 0;
        std::memcpy(&word, &value, 4);
        hash = (hash ^ word) * 1099511628211u;
        hash ^= hash >> 29;
    };
    for (std::size_t i = 0; i < pieces.size(); ++i)
        for (const float value : {made->centres[i].x, made->centres[i].y, made->centres[i].z, pieces[i].shape.volume()})
            mix(value);
    made->print = hash;
    data = std::move(made);
}
std::span<const Piece> Cracks::pieces() const { return data ? std::span<const Piece>(data->pieces) : std::span<const Piece>(); }
std::span<const Bond> Cracks::bonds() const { return data ? std::span<const Bond>(data->bonds) : std::span<const Bond>(); }
Shape Cracks::whole() const { return data ? data->whole : Shape{}; }

struct Breakables::Data {
    struct Lump { // Pieces that move as one body.
        Body body{};
        Pose origin{}; // Pose of the body in the space of the thing.
        std::vector<std::uint32_t> pieces;
        float age = 0;
        std::uint32_t number = 0; // Order of breaking off. 0 for the remaining original.
        float size = 1;           // Scale. Below 1 while it shrinks; it then has no body and is drawn at `last`.
        Pose last{};              // Relative to World::origin().
    };
    struct Entry {
        std::uint32_t version = 0; // 0 for a free entry.
        std::uint32_t kind = 0;
        BreakSettings how;
        BodySettings body;
        float mass = 0;
        std::vector<float> health; // Of each joint, 1 is intact and 0 is broken.
        std::vector<float> grip;   // Attachment of each piece to the world, 1 to 0. 0 for a piece that is not attached.
        std::vector<Lump> lumps;
        std::vector<std::uint32_t> lumpOf; // Lump of each piece, or `none`.
        bool weigh = false, whole = true;
    };
    struct Blow {
        std::uint32_t lump;
        glm::vec3 at, way;
        float impulse, speed;
        Body striker;
    };
    struct Place { // Indexed by the slot of a body.
        std::uint32_t version = 0, thing = 0, lump = 0;
    };

    World* world;
    std::size_t most;
    std::vector<Cracks> kinds;
    std::vector<Entry> things;
    std::uint32_t versions = 0, numbers = 0, loaded = 0;
    std::vector<Place> places;
    std::vector<Broke> broke, later;
    std::vector<std::vector<Blow>> blows; // Per thing.
    bool updating = false;

    [[nodiscard]] WorldData& inside() const { return Access::data(*world); }
    [[nodiscard]] const Cracks::Data& cracks(const Entry& entry) const { return *kinds[entry.kind].data; }
    [[nodiscard]] Entry* find(Thing thing) { return thing.version && thing.slot < things.size() && things[thing.slot].version == thing.version ? &things[thing.slot] : nullptr; }
    [[nodiscard]] const Place* find(Body body) const {
        return body && body.owner == inside().owner && body.slot < places.size() && places[body.slot].version == body.version ? &places[body.slot] : nullptr;
    }
    [[nodiscard]] Thing handle(std::uint32_t slot) const { return {slot, things[slot].version}; }
    std::uint32_t kindOf(const Cracks& cracks) {
        const auto index = std::uint32_t(std::ranges::find(kinds, cracks.data, &Cracks::data) - kinds.begin());
        if (index == kinds.size())
            kinds.push_back(cracks);
        return index;
    }
    void remember(std::uint32_t thing, std::uint32_t lump) {
        const auto body = things[thing].lumps[lump].body;
        if (!body)
            return;
        if (places.size() <= body.slot)
            places.resize(body.slot + 1);
        places[body.slot] = {body.version, thing, lump};
    }
    [[nodiscard]] Shape shapeOf(const Entry& entry, const Lump& lump) const {
        const auto& c = cracks(entry);
        if (lump.pieces.size() == c.pieces.size() && lump.origin == Pose{})
            return c.whole;
        const auto inverse = lump.origin.inverse();
        if (lump.pieces.size() == 1) {
            const auto& piece = c.pieces[lump.pieces[0]];
            return lump.origin == piece.pose ? piece.shape : piece.shape.moved(inverse * piece.pose);
        }
        std::vector<physics::Part> parts;
        for (const auto piece : lump.pieces)
            parts.push_back({c.pieces[piece].shape, inverse * c.pieces[piece].pose});
        return compound(parts);
    }
    [[nodiscard]] float massOf(const Entry& entry, const Lump& lump) const {
        float share = 0;
        for (const auto piece : lump.pieces)
            share += cracks(entry).share[piece];
        return std::max(1e-6f, entry.mass * share); // A mass of 0 would select the density.
    }

    // ---- Blows ----
    // Damages the joints near a blow. Returns true when one breaks.
    bool strike(std::uint32_t slot, const Blow& blow) {
        auto& entry = things[slot];
        const auto& c = cracks(entry);
        const auto& lump = entry.lumps[blow.lump];
        if (lump.pieces.empty() || (lump.pieces.size() == 1 && !(entry.grip[lump.pieces[0]] > 0)))
            return false;
        const auto at = (world->exact(lump.body) * lump.origin.inverse()).inverse() * blow.at; // In the space of the thing.
        if (entry.how.shatters) {
            if (blow.impulse < entry.how.strength)
                return false;
            shatter(entry, blow.lump);
            return true;
        }
        const float near = c.reach * c.reach;
        return weaken(entry, blow.lump, [&](glm::vec3 joint) {
            const auto way = joint - at;
            const float away = glm::dot(way, way);
            return blow.impulse * (away > near ? near / away : 1);
        });
    }
    // Damages every joint of a lump and every attachment to the world. `blow` returns the impulse at a position in the
    // space of the thing.
    template <class At> bool weaken(Entry& entry, std::uint32_t index, At&& blow) const {
        const auto& c = cracks(entry);
        bool any = false;
        const auto one = [&](float& health, float strength, glm::vec3 at) {
            if (!(health > 0))
                return;
            const float part = blow(at) / (entry.how.strength * strength);
            if (part > entry.how.tap)
                health = std::max(0.f, health - part);
            any |= !(health > 0);
        };
        for (std::size_t i = 0; i < c.bonds.size(); ++i)
            if (const auto& bond = c.bonds[i]; entry.lumpOf[bond.a] == index && entry.lumpOf[bond.b] == index)
                one(entry.health[i], bond.strength, bond.at);
        for (const auto piece : entry.lumps[index].pieces)
            one(entry.grip[piece], 1, c.centres[piece]);
        return any;
    }
    void shatter(Entry& entry, std::uint32_t index) const {
        const auto& c = cracks(entry);
        for (std::size_t i = 0; i < c.bonds.size(); ++i)
            if (entry.lumpOf[c.bonds[i].a] == index && entry.lumpOf[c.bonds[i].b] == index)
                entry.health[i] = 0;
        for (const auto piece : entry.lumps[index].pieces)
            entry.grip[piece] = 0;
    }

    // Splits a lump along its broken joints. Returns the number of pieces that separated.
    std::uint32_t split(std::uint32_t slot, std::uint32_t index, const Blow* blow) {
        auto& entry = things[slot];
        const auto& c = cracks(entry);
        const auto pieces = entry.lumps[index].pieces;
        Groups groups(c.pieces.size());
        for (std::size_t i = 0; i < c.bonds.size(); ++i)
            if (entry.health[i] > 0 && entry.lumpOf[c.bonds[i].a] == index && entry.lumpOf[c.bonds[i].b] == index)
                groups.join(c.bonds[i].a, c.bonds[i].b);
        struct Group {
            std::uint32_t top;
            std::vector<std::uint32_t> pieces;
            bool held = false;
        };
        std::vector<Group> all;
        for (const auto piece : pieces) {
            const auto top = groups.top(piece);
            auto found = std::ranges::find(all, top, &Group::top);
            if (found == all.end())
                found = all.insert(all.end(), {top, {}, false});
            found->pieces.push_back(piece);
            found->held |= entry.grip[piece] > 0;
        }
        const auto body = entry.lumps[index].body;
        const bool stood = world->motion(body) == Motion::still;
        if (all.size() < 2 && (!stood || all[0].held))
            return 0;
        // The original body keeps the largest attached part, or the largest part when none is attached.
        std::ranges::stable_sort(all, [&](const Group& a, const Group& b) { return a.held != b.held ? a.held : a.pieces.size() > b.pieces.size(); });

        auto& inner = inside();
        const auto now = world->exact(body), before = inner.slots[body.slot].before;
        const auto origin = entry.lumps[index].origin;
        const auto old = origin.inverse();
        const auto spin = world->spin(body);
        std::vector<glm::vec3> speeds; // Velocity of the centre of each new part, read before any change.
        std::vector<Lump> fresh;
        for (std::size_t i = 1; i < all.size(); ++i) {
            Lump lump;
            lump.pieces = std::move(all[i].pieces);
            if (lump.pieces.size() == 1) {
                lump.origin = c.pieces[lump.pieces[0]].pose;
            } else {
                float weight = 0;
                for (const auto piece : lump.pieces)
                    lump.origin.at += c.centres[piece] * c.share[piece], weight += c.share[piece];
                lump.origin.at /= weight;
            }
            fresh.push_back(std::move(lump));
        }
        for (const auto& lump : fresh)
            speeds.push_back(stood ? glm::vec3(0) : world->velocityAt(body, now * (old * middleOf(entry, lump))));

        // This part keeps the handle and the joints of the body.
        std::uint32_t loose = 0;
        {
            auto& rest = entry.lumps[index];
            rest.pieces = std::move(all[0].pieces);
            const auto shape = shapeOf(entry, rest);
            const std::unique_lock lock(inner.guard);
            inner.reshape(inner.slots[body.slot], shape, massOf(entry, rest));
        }
        if (stood && !all[0].held) {
            world->motion(body, Motion::moving);
            const std::unique_lock lock(inner.guard);
            inner.reshape(inner.slots[body.slot], inner.slots[body.slot].shape, massOf(entry, entry.lumps[index]));
            loose += std::uint32_t(entry.lumps[index].pieces.size());
        }
        std::vector<std::uint32_t> made{};
        for (std::size_t i = 0; i < fresh.size(); ++i) {
            auto settings = entry.body;
            const bool held = all[i + 1].held;
            const auto pose = now * (old * fresh[i].origin);
            settings.at = pose.at, settings.turn = pose.turn;
            settings.motion = held ? Motion::still : Motion::moving;
            settings.mass = massOf(entry, fresh[i]);
            settings.velocity = held ? glm::vec3(0) : speeds[i];
            settings.spin = held ? glm::vec3(0) : spin;
            settings.asleep = false;
            settings.moves = settings.turns = glm::bvec3(true);
            settings.belt = glm::vec3(0);
            if (!held && entry.how.rubble)
                settings.layer = *entry.how.rubble;
            try {
                fresh[i].body = world->add(shapeOf(entry, fresh[i]), settings);
            } catch (const Full&) { // Without a free body the pieces are removed immediately.
                inner.report("The world has no capacity for more bodies, so pieces that broke off were removed. Raise Settings::bodies, or give Breakables a lower maximum");
                fresh[i].last = {pose.at - world->origin(), pose.turn}, fresh[i].size = .999f;
            }
            if (!held) {
                fresh[i].number = ++numbers;
                loose += std::uint32_t(fresh[i].pieces.size());
            }
            if (fresh[i].body && !held) { // Interpolation continues from the last drawn pose of the whole.
                const std::unique_lock lock(inner.guard);
                auto& s = inner.slots[fresh[i].body.slot];
                s.before = before * (old * fresh[i].origin);
                s.placed = false;
            }
            const auto lump = std::uint32_t(entry.lumps.size());
            for (const auto piece : fresh[i].pieces)
                entry.lumpOf[piece] = lump;
            entry.lumps.push_back(std::move(fresh[i]));
            remember(slot, lump);
            made.push_back(lump);
        }
        if (blow)
            shove(entry, index, made, *blow, stood);
        // A single piece uses its own centre of mass from here on.
        if (auto& rest = entry.lumps[index]; rest.pieces.size() == 1 && !all[0].held)
            rest.number = rest.number ? rest.number : ++numbers;
        entry.whole = false;
        entry.weigh = entry.how.carries > 0;
        return loose;
    }
    [[nodiscard]] glm::vec3 middleOf(const Entry& entry, const Lump& lump) const { // In the space of the thing.
        const auto& c = cracks(entry);
        glm::vec3 out{0};
        float weight = 0;
        for (const auto piece : lump.pieces)
            out += c.centres[piece] * c.share[piece], weight += c.share[piece];
        return out / weight;
    }
    // The step resolved the contact against a static body. The impulse that exceeds the strength of the joints is
    // redistributed between the striker and the loose pieces in proportion to their mass.
    void shove(Entry& entry, std::uint32_t rest, const std::vector<std::uint32_t>& made, const Blow& blow, bool stood) {
        const float reach = cracks(entry).reach;
        struct Near {
            Body body;
            glm::vec3 centre;
            float mass, weight;
        };
        std::vector<Near> near;
        float mass = 0;
        const auto take = [&](std::uint32_t index) {
            const auto body = entry.lumps[index].body;
            if (!body || world->motion(body) != Motion::moving)
                return;
            const auto centre = world->centre(body);
            const auto way = centre - blow.at;
            const float away = glm::dot(way, way), weight = away > reach * reach ? reach * reach / away : 1, own = world->mass(body);
            near.push_back({body, centre, own, weight});
            mass += own * weight;
        };
        take(rest);
        for (const auto index : made)
            take(index);
        if (near.empty())
            return;
        float left = std::max(0.f, blow.impulse - entry.how.strength);
        if (blow.striker && stood && world->alive(blow.striker)) {
            const float own = world->mass(blow.striker);
            if (own > 0 && world->motion(blow.striker) == Motion::moving) {
                const float back = left * own / (own + mass);
                world->push(blow.striker, blow.way * back);
                left -= back;
            }
        } else if (blow.striker || blow.speed > 0) {
            left = 0; // The body was dynamic, so the step already resolved the impulse.
        }
        for (const auto& one : near) {
            const float part = one.mass * one.weight / mass;
            auto aside = one.centre - blow.at;
            aside -= blow.way * glm::dot(aside, blow.way);
            const float size = std::sqrt(glm::dot(aside, aside));
            const auto out = size > 1e-4f ? aside / size : glm::vec3(0);
            // A piece leaves at most at the speed of its striker. An impulse without one is passed on in full.
            const float given = blow.speed > 0 ? std::min(left * part, blow.speed * one.mass) : left * part;
            world->push(one.body, blow.way * given + out * (.25f * blow.speed * one.weight * one.mass), one.centre + .3f * (blow.at - one.centre));
        }
    }
    void breakUp(std::uint32_t slot, std::uint32_t lump, const Blow* blow, glm::vec3 at) {
        auto& entry = things[slot];
        const bool first = entry.whole;
        if (const auto loose = split(slot, lump, blow))
            (updating ? broke : later).push_back({handle(slot), entry.body.tag, entry.body.material, at, blow ? blow->impulse : 0, loose, first});
    }

    // ---- Load ----
    // Solves the distribution of the weight over the joints, from the free pieces to the attached ones, as a resistor
    // network. Joints above their capacity break, one round per update, so a collapse progresses over several frames.
    void weigh(std::uint32_t slot) {
        auto& entry = things[slot];
        const auto& c = cracks(entry);
        entry.weigh = false;
        const auto count = c.pieces.size();
        std::vector<char> on(count, 0);
        for (std::size_t i = 0; i < count; ++i)
            on[i] = entry.lumpOf[i] != none && entry.lumps[entry.lumpOf[i]].body && world->motion(entry.lumps[entry.lumpOf[i]].body) == Motion::still;
        std::vector<std::size_t> wires;
        for (std::size_t i = 0; i < c.bonds.size(); ++i)
            if (entry.health[i] > 0 && on[c.bonds[i].a] && on[c.bonds[i].b] && entry.lumpOf[c.bonds[i].a] == entry.lumpOf[c.bonds[i].b])
                wires.push_back(i);
        const auto free = [&](std::uint32_t i) { return on[i] && !(entry.grip[i] > 0); };
        std::vector<double> x(count, 0), r(count, 0), p, ap(count, 0);
        double size = 0;
        for (std::uint32_t i = 0; i < count; ++i)
            if (free(i))
                r[i] = double(entry.mass) * double(c.share[i]), size += r[i] * r[i];
        p = r;
        const double enough = size * 1e-6;
        for (std::size_t round = 0; round < 2 * count + 10 && size > enough; ++round) { // Conjugate gradient method.
            std::ranges::fill(ap, 0);
            for (const auto i : wires) {
                const auto& bond = c.bonds[i];
                const double flow = double(bond.strength) * (p[bond.a] - p[bond.b]);
                if (free(bond.a))
                    ap[bond.a] += flow;
                if (free(bond.b))
                    ap[bond.b] -= flow;
            }
            double along = 0;
            for (std::size_t i = 0; i < count; ++i)
                along += p[i] * ap[i];
            if (!(along > 0))
                break;
            const double step = size / along;
            double next = 0;
            for (std::size_t i = 0; i < count; ++i)
                x[i] += step * p[i], r[i] -= step * ap[i], next += r[i] * r[i];
            for (std::size_t i = 0; i < count; ++i)
                p[i] = r[i] + next / size * p[i];
            size = next;
        }
        std::vector<std::uint32_t> torn;
        glm::vec3 at{0};
        for (const auto i : wires) {
            const auto& bond = c.bonds[i];
            if (std::abs(x[bond.a] - x[bond.b]) <= double(entry.how.carries))
                continue;
            entry.health[i] = 0;
            const auto lump = entry.lumpOf[bond.a];
            if (!std::ranges::contains(torn, lump))
                torn.push_back(lump);
            at = world->exact(entry.lumps[lump].body) * (entry.lumps[lump].origin.inverse() * bond.at);
        }
        for (const auto lump : torn)
            breakUp(slot, lump, nullptr, at);
        entry.weigh = !torn.empty(); // The load on the remaining joints has changed.
    }

    // ---- Debris ----
    void age(float seconds) {
        struct Old {
            std::uint32_t number, thing, lump;
        };
        std::vector<Old> rubble;
        for (std::uint32_t t = 0; t < things.size(); ++t) {
            auto& entry = things[t];
            if (!entry.version || entry.whole)
                continue;
            for (std::uint32_t i = 0; i < entry.lumps.size(); ++i) {
                auto& lump = entry.lumps[i];
                if (lump.pieces.empty())
                    continue;
                const bool taken = lump.size == 1 && !world->alive(lump.body); // Removed by the caller.
                if (lump.size < 1 || taken) {
                    lump.size -= taken ? 1 : seconds / fading;
                    if (lump.size <= 0) {
                        lump.size = 0;
                        for (const auto piece : lump.pieces)
                            entry.lumpOf[piece] = none;
                        lump.pieces.clear();
                    }
                    continue;
                }
                if (!lump.number)
                    continue;
                lump.age += seconds;
                if (entry.how.life > 0 && lump.age > entry.how.life)
                    go(lump);
                else
                    rubble.push_back({lump.number, t, i});
            }
        }
        if (rubble.size() > most) {
            const auto over = std::ptrdiff_t(rubble.size() - most);
            std::ranges::nth_element(rubble, rubble.begin() + over - 1, {}, &Old::number);
            std::sort(rubble.begin(), rubble.begin() + over, [](const Old& a, const Old& b) { return a.number < b.number; });
            for (auto old = rubble.begin(); old != rubble.begin() + over; ++old)
                go(things[old->thing].lumps[old->lump]);
        }
    }
    void go(Lump& lump) {
        if (world->alive(lump.body)) {
            lump.last = world->where(lump.body);
            lump.last.at -= world->origin();
            world->remove(lump.body);
        }
        lump.body = {};
        lump.size = .999f;
    }
    void notes(Notes& n);
};

Breakables::Breakables(World& world, std::size_t most) : data(std::make_unique<Data>()) {
    data->world = &world;
    data->most = most;
}
Breakables::~Breakables() = default;
Breakables::Breakables(Breakables&&) noexcept = default;
Breakables& Breakables::operator=(Breakables&&) noexcept = default;

Thing Breakables::add(const Cracks& cracks, const BreakSettings& how, const BodySettings& body) {
    if (!cracks)
        refuse("The Cracks are empty. Create them from pieces first");
    if (!(how.strength > 0) || !finite(how.strength))
        refuse("BreakSettings::strength is " + number(how.strength) + ". It has to be above 0, in newton seconds");
    if (!(how.carries >= 0) || !(how.life >= 0))
        refuse("BreakSettings::carries and life have to be 0 or more");
    if (!(how.tap >= 0 && how.tap <= 1))
        refuse("BreakSettings::tap is " + number(how.tap) + ". It can be from 0 to 1");
    if (body.trigger || body.motion == Motion::driven)
        refuse("A breakable thing has to be Motion::still or Motion::moving, and not a trigger");
    if (how.rubble && how.rubble->value > 31)
        refuse("BreakSettings::rubble is " + std::to_string(how.rubble->value) + ". Layers go from 0 to 31");
    auto& d = *data;
    const auto& c = *cracks.data;
    Data::Entry entry;
    entry.how = how;
    entry.body = body;
    entry.health.assign(c.bonds.size(), 1);
    entry.grip.assign(c.pieces.size(), 0);
    entry.lumpOf.assign(c.pieces.size(), 0);
    Data::Lump lump;
    for (std::uint32_t i = 0; i < c.pieces.size(); ++i)
        lump.pieces.push_back(i);
    lump.body = d.world->add(c.whole, body);
    const Pose pose = d.world->exact(lump.body);
    auto& inner = d.inside();
    if (body.mass > 0) {
        entry.mass = body.mass;
    } else {
        const auto& surfaces = inner.surfaces;
        entry.mass = c.volume * (body.material.value < surfaces.size() ? surfaces[body.material.value].density : 1000);
    }
    if (body.motion == Motion::still) {
        for (std::size_t i = 0; i < c.pieces.size(); ++i)
            entry.grip[i] = c.pieces[i].held;
        if (!std::ranges::contains(entry.grip, 1.f)) { // Attaches the pieces that touch static bodies.
            const std::shared_lock lock(inner.guard);
            struct Standing final : JPH::BroadPhaseLayerFilter {
                bool ShouldCollide(JPH::BroadPhaseLayer layer) const override { return JPH::BroadPhaseLayer::Type(layer) == JPH::BroadPhaseLayer::Type(Kind::still); }
            } standing;
            const JPH::IgnoreSingleBodyFilter others(inner.slots[lump.body.slot].body->GetID());
            JPH::CollideShapeSettings settings;
            settings.mMaxSeparationDistance = .03f;
            for (std::size_t i = 0; i < c.pieces.size(); ++i) {
                JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> found;
                const auto at = pose * c.pieces[i].pose;
                inner.system.GetNarrowPhaseQueryNoLock().CollideShape(ShapeAccess::get(c.pieces[i].shape), JPH::Vec3::sOne(), JPH::RMat44::sRotationTranslation(to(at.turn), JPH::RVec3(to(pose * c.centres[i]))), settings,
                                                                      JPH::RVec3::sZero(), found, standing, {}, others);
                entry.grip[i] = found.HadHit() ? 1.f : 0.f;
            }
        }
        if (!std::ranges::contains(entry.grip, 1.f)) { // Without contact, attaches the lowest pieces.
            const auto down = [&](std::size_t i) { return boundsOf(c.pieces[i].shape, pose * c.pieces[i].pose).low.y; };
            float lowest = INFINITY;
            for (std::size_t i = 0; i < c.pieces.size(); ++i)
                lowest = std::min(lowest, down(i));
            for (std::size_t i = 0; i < c.pieces.size(); ++i)
                entry.grip[i] = down(i) < lowest + .02f ? 1.f : 0.f;
        }
        entry.weigh = how.carries > 0;
    }
    entry.lumps.push_back(std::move(lump));
    entry.kind = d.kindOf(cracks);
    entry.version = ++d.versions;
    auto free = std::ranges::find(d.things, 0u, &Data::Entry::version);
    if (free == d.things.end())
        free = d.things.insert(d.things.end(), Data::Entry{});
    *free = std::move(entry);
    const auto slot = std::uint32_t(free - d.things.begin());
    d.remember(slot, 0);
    return d.handle(slot);
}
bool Breakables::remove(Thing thing) {
    auto* entry = data->find(thing);
    if (!entry)
        return false;
    std::vector<Body> bodies;
    for (const auto& lump : entry->lumps)
        if (lump.body)
            bodies.push_back(lump.body);
    data->world->remove(bodies);
    *entry = {};
    return true;
}
void Breakables::update(float seconds) {
    auto& d = *data;
    d.broke.clear();
    std::swap(d.broke, d.later);
    d.updating = true;
    std::vector<std::pair<std::uint32_t, Data::Blow>> blows;
    for (const auto& contact : d.world->contacts()) {
        if (contact.type == Contact::Type::ended || !(contact.impulse > 0))
            continue;
        for (const bool second : {false, true})
            if (const auto* place = d.find(second ? contact.b : contact.a)) {
                const Data::Blow blow{place->lump, contact.at, second ? contact.normal : -contact.normal, contact.impulse, contact.speed, second ? contact.a : contact.b};
                if (d.strike(place->thing, blow))
                    blows.push_back({place->thing, blow});
            }
    }
    for (const auto& [thing, blow] : blows) // A second blow on the same lump has nothing left to split.
        d.breakUp(thing, blow.lump, &blow, blow.at);
    for (std::uint32_t i = 0; i < d.things.size(); ++i)
        if (d.things[i].version && d.things[i].weigh)
            d.weigh(i);
    d.age(std::max(0.f, seconds));
    d.updating = false;
}
bool Breakables::hit(Body body, glm::vec3 impulse, glm::vec3 at) {
    auto& d = *data;
    const auto* place = d.find(body);
    const float size = std::sqrt(glm::dot(impulse, impulse));
    if (place && finite(impulse) && finite(at) && size > 0) {
        const Data::Blow blow{place->lump, at, impulse / size, size, 0, {}};
        const auto thing = place->thing;
        if (d.strike(thing, blow)) {
            const auto before = d.numbers;
            d.breakUp(thing, blow.lump, &blow, at);
            if (d.numbers != before)
                return true;
        }
    }
    return d.world->push(body, impulse, at) || place;
}
unsigned Breakables::blast(glm::vec3 at, float radius, float impulse, const Filter& filter) {
    auto& d = *data;
    if (finite(at) && radius > 0 && finite(radius) && finite(impulse))
        for (std::uint32_t t = 0; t < d.things.size(); ++t) {
            auto& entry = d.things[t];
            if (!entry.version)
                continue;
            const auto& c = d.cracks(entry);
            const auto count = entry.lumps.size(); // Excludes lumps created by this loop.
            for (std::uint32_t l = 0; l < count; ++l) {
                const auto& lump = entry.lumps[l];
                if (!lump.body || lump.body == filter.ignore)
                    continue;
                const auto& slot = d.inside().slots[lump.body.slot];
                if (!(filter.layers.bits >> slot.layer.value & 1))
                    continue;
                const auto box = slot.body->GetWorldSpaceBounds();
                if (box.GetSqDistanceTo(to(at)) > radius * radius)
                    continue;
                const auto from = (d.world->exact(lump.body) * lump.origin.inverse()).inverse() * at;
                const bool any = d.weaken(entry, l, [&](glm::vec3 joint) { return impulse * c.facing * std::max(0.f, 1 - glm::distance(joint, from) / radius); });
                if (any && entry.how.shatters)
                    d.shatter(entry, l);
                if (any)
                    d.breakUp(t, l, nullptr, at);
            }
        }
    return d.world->blast(at, radius, impulse, filter);
}
std::span<const Broke> Breakables::broke() const { return data->broke; }
bool Breakables::alive(Thing thing) const { return data->find(thing) != nullptr; }
bool Breakables::whole(Thing thing) const {
    const auto* entry = data->find(thing);
    return entry && entry->whole;
}
Body Breakables::body(Thing thing, std::uint32_t piece) const {
    const auto* entry = data->find(thing);
    return entry && piece < entry->lumpOf.size() && entry->lumpOf[piece] != none ? entry->lumps[entry->lumpOf[piece]].body : Body{};
}
Pose Breakables::where(Thing thing, std::uint32_t piece) const {
    const auto* entry = data->find(thing);
    if (!entry || piece >= entry->lumpOf.size() || entry->lumpOf[piece] == none)
        return {};
    const auto& lump = entry->lumps[entry->lumpOf[piece]];
    auto last = lump.last;
    last.at += data->world->origin();
    return (lump.size < 1 ? last : data->world->where(lump.body)) * (lump.origin.inverse() * data->cracks(*entry).pieces[piece].pose);
}
void Breakables::draw(render::DebugDraw& draws, const Picture& picture) const {
    for (std::uint32_t i = 0; i < data->things.size(); ++i) {
        const auto& entry = data->things[i];
        if (!entry.version)
            continue;
        const auto& cracks = data->cracks(entry);
        const auto thing = data->handle(i);
        const auto middle = [&](std::uint32_t piece) {
            const auto* shape = ShapeAccess::get(cracks.pieces[piece].shape);
            return where(thing, piece) * glm::vec3(to(shape->GetCenterOfMass()));
        };
        for (std::size_t bond = 0; bond < cracks.bonds.size(); ++bond) {
            const auto& [a, b, at, strength] = cracks.bonds[bond];
            const float health = entry.health[bond];
            if (!(health > 0) || entry.lumpOf[a] == none || entry.lumpOf[a] != entry.lumpOf[b])
                continue;
            const auto from = middle(a), to = middle(b);
            if (glm::length(from - picture.eye) < picture.distance)
                draws.line(from, to, {.color = {glm::min(1.f, 2.2f - 2 * health), glm::min(1.f, 2 * health), .2f, 1}, .width = picture.width,
                                      .depth = picture.depth, .channel = picture.channel});
        }
    }
}
float Breakables::size(Thing thing, std::uint32_t piece) const {
    const auto* entry = data->find(thing);
    return entry && piece < entry->lumpOf.size() && entry->lumpOf[piece] != none ? entry->lumps[entry->lumpOf[piece]].size : 0;
}
Breakables::Part Breakables::part(Body body) const {
    const auto* place = data->find(body);
    return place ? Part{data->handle(place->thing), data->things[place->thing].lumps[place->lump].pieces} : Part{};
}
std::uint32_t Breakables::loose() const {
    std::uint32_t count = 0;
    for (const auto& entry : data->things)
        for (const auto& lump : entry.lumps)
            count += lump.number && lump.body;
    return count;
}
World& Breakables::world() const { return *data->world; }
std::uint32_t Breakables::changes() const { return data->loaded; }
void Breakables::know(const Cracks& cracks) {
    if (cracks)
        (void)data->kindOf(cracks);
}

// ---- Save ----
void Breakables::Data::notes(Notes& n) {
    std::uint32_t mark = 0x4b415242, format = 2; // "BRAK". Format 1 has no BreakSettings::tap.
    n(mark), n(format), n(versions), n(numbers);
    if (mark != 0x4b415242 || format < 1 || format > 2)
        return n.refuse();
    std::vector<std::uint64_t> prints;
    for (const auto& kind : kinds)
        prints.push_back(kind.data->print);
    n.list(prints);
    if (prints.size() > kinds.size())
        return n.refuse();
    for (std::size_t i = 0; i < prints.size(); ++i)
        if (prints[i] != kinds[i].data->print)
            return n.refuse();
    things.resize(n.count(things.size(), 4));
    for (auto& entry : things) {
        n(entry.version);
        if (!entry.version)
            continue;
        n(entry.kind);
        if (entry.kind >= prints.size())
            return n.refuse();
        const auto& c = cracks(entry);
        n(entry.how.strength), n(entry.how.shatters), n(entry.how.carries), n(entry.how.life);
        if (format > 1)
            n(entry.how.tap);
        auto layer = entry.how.rubble ? entry.how.rubble->value : std::uint16_t(UINT16_MAX);
        n(layer);
        entry.how.rubble = layer == UINT16_MAX ? std::optional<Id>() : Id(layer);
        auto& b = entry.body;
        n(b.motion), n(b.layer.value), n(b.material.value), n(b.inertia), n(b.gravity), n(b.drag), n(b.spinDrag), n(b.sweep), n(b.canSleep), n(b.group), n(b.tag);
        n(entry.mass), n(entry.weigh), n(entry.whole);
        n.list(entry.health), n.list(entry.grip), n.list(entry.lumpOf);
        if (entry.health.size() != c.bonds.size() || entry.grip.size() != c.pieces.size() || entry.lumpOf.size() != c.pieces.size())
            return n.refuse();
        entry.lumps.resize(n.count(entry.lumps.size(), 80));
        for (auto& lump : entry.lumps) {
            n(lump.body.slot), n(lump.body.version), n(lump.origin.at), n(lump.origin.turn), n.list(lump.pieces), n(lump.age), n(lump.number), n(lump.size), n(lump.last.at), n(lump.last.turn);
            lump.body.owner = lump.body.version ? inside().owner : 0;
            for (const auto piece : lump.pieces)
                if (piece >= c.pieces.size())
                    return n.refuse();
        }
        for (const auto lump : entry.lumpOf)
            if (lump != none && lump >= entry.lumps.size())
                return n.refuse();
    }
}
std::vector<std::byte> Breakables::save() const {
    Notes out;
    data->notes(out);
    return out.sealed();
}
bool Breakables::load(const Save& save, std::span<const std::byte> own, const std::function<Shape(std::uint64_t)>& shape) {
    auto& d = *data;
    Notes in(own);
    Data next;
    next.world = d.world, next.most = d.most, next.kinds = d.kinds, next.loaded = d.loaded + 1;
    if (in.good())
        next.notes(in);
    if (!in.good() || !in.done()) {
        d.inside().report("Breakables::load() changed nothing. The data is damaged, or it was saved with other Cracks. Use the same Cracks in the same order first");
        return false;
    }
    for (std::uint32_t t = 0; t < next.things.size(); ++t)
        for (std::uint32_t l = 0; l < next.things[t].lumps.size(); ++l)
            next.remember(t, l);
    if (!Access::load(*d.world, save, [&](std::uint64_t tag, Body body) {
            const auto* place = next.find(body);
            if (!place)
                return shape ? shape(tag) : Shape{};
            const auto& entry = next.things[place->thing];
            const auto& lump = entry.lumps[place->lump];
            return next.shapeOf(entry, lump);
        }))
        return false;
    for (const auto& entry : next.things)
        for (const auto& lump : entry.lumps)
            if (lump.body && !d.world->alive(lump.body))
                d.inside().report("Breakables::load() got data that does not match the save of the world. Take both at the same moment");
    *data = std::move(next);
    return true;
}
} // namespace raysynapse::physics
