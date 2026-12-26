#pragma once
// Physics for what a Stage shows: objects that follow their bodies, and levels that are solid.
//
//     engine::physics::Props props(world, stage);
//     props.add(stage.spawn(crate, at), {.mass = 20});
//
//     world.update(seconds);
//     props.show(); // Moves the objects whose bodies moved.
//
// CMake: engine::physics and engine::stage.

#include "../stage/level.hpp"
#include "../stage/stage.hpp"
#include "breakable.hpp"
#include "scene.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::physics {
// A transform as a place, a rotation and a size along its own axes. Throws for one that slants.
struct Stand {
    Pose pose{};
    glm::vec3 scale{1};
};
[[nodiscard]] inline Stand standOf(const glm::mat4& at) {
    Stand out;
    out.pose.at = glm::vec3(at[3]);
    glm::vec3 axis[3]{glm::vec3(at[0]), glm::vec3(at[1]), glm::vec3(at[2])};
    for (int i = 0; i < 3; ++i) {
        out.scale[i] = std::sqrt(glm::dot(axis[i], axis[i]));
        if (!(out.scale[i] > 1e-6f))
            throw std::invalid_argument("Physics: An object without a size cannot have a body");
        axis[i] /= out.scale[i];
    }
    if (std::max({std::abs(glm::dot(axis[0], axis[1])), std::abs(glm::dot(axis[1], axis[2])), std::abs(glm::dot(axis[2], axis[0]))}) > 2e-3f)
        throw std::invalid_argument("Physics: An object that slants cannot have a body. It was turned below a parent with different scales. Apply the scale of the parent");
    if (glm::dot(glm::cross(axis[0], axis[1]), axis[2]) < 0) // A mirror image.
        out.scale.x = -out.scale.x, axis[0] = -axis[0];
    out.pose.turn = glm::quat_cast(glm::mat3(axis[0], axis[1], axis[2]));
    return out;
}

// The triangles of a model on a stage, for shapes: hull(trianglesOf(stage, model)).
[[nodiscard]] inline Triangles trianglesOf(const stage::Stage& stage, stage::Model model) {
    Triangles out;
    std::unordered_map<std::string, std::uint32_t> seen; // By the bytes of the place.
    const auto add = [&](glm::vec3 at) {
        at += 0.f; // -0 and 0 are one place.
        const auto [found, fresh] = seen.try_emplace(std::string(reinterpret_cast<const char*>(&at), sizeof(at)), std::uint32_t(out.points.size()));
        if (fresh)
            out.points.push_back(at);
        out.indices.push_back(found->second);
    };
    if (!stage.faces(model, [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, std::uint32_t material) {
            add(a), add(b), add(c);
            out.materials.push_back(material);
        }))
        throw std::invalid_argument("Physics: The model is not on the stage, or it is animated. Give an animated one a capsule, or a Ragdoll");
    if (out.indices.empty())
        throw std::invalid_argument("Physics: The model " + std::string(stage.modelName(model)) + " has no triangles to make a shape of");
    return out;
}

// Objects of a stage that follow bodies. Both the world and the stage must outlive it.
class Props {
    World& world;
    stage::Stage& stage;
    struct Follower {
        Body body;
        stage::Object object;
        glm::vec3 scale{1};
        Pose offset{}; // Of the object in the body.
    };
    std::unordered_map<std::uint32_t, std::vector<Follower>> all; // By the slot of the body.
    struct Known {
        stage::Model model;
        bool falls = false;
        Shape shape;
    };
    std::vector<Known> shapes;

  public:
    Props(World& world, stage::Stage& stage) : world(world), stage(stage) {}

    // A body where the object is now, with the shape of its model: a hull for what moves and all triangles for what
    // stands. The shape is made for the first copy of a model and used again for the next.
    Body add(stage::Object object, const BodySettings& settings = {}) {
        const auto model = stage.modelOf(object);
        const bool falls = settings.motion != Motion::still;
        auto known = std::ranges::find_if(shapes, [&](const Known& one) { return one.model == model && one.falls == falls; });
        if (known == shapes.end()) {
            std::erase_if(shapes, [&](const Known& one) { return !stage.loaded(one.model); });
            const auto made = trianglesOf(stage, model);
            known = shapes.insert(shapes.end(), {model, falls, falls ? hull(made) : mesh(made)});
        }
        return add(object, known->shape, settings);
    }
    // The same with a shape of yours, in the space of the model. It takes the scale of the object.
    Body add(stage::Object object, const Shape& shape, BodySettings settings = {}) {
        const auto stand = standOf(stage.where(object));
        settings.at = stand.pose.at;
        settings.turn = stand.pose.turn;
        const auto body = world.add(shape.scaled(stand.scale), settings);
        all[body.slot].push_back({body, object, stand.scale});
        return body;
    }
    // Lets an object follow a body from where the two are now. A body can have several.
    void follow(stage::Object object, Body body) {
        const auto stand = standOf(stage.where(object));
        all[body.slot].push_back({body, object, stand.scale, world.where(body).inverse() * stand.pose});
    }
    // Takes away the body and the objects that follow it.
    bool remove(Body body) {
        if (const auto found = all.find(body.slot); found != all.end()) {
            std::erase_if(found->second, [&](const Follower& one) {
                if (one.body == body)
                    stage.remove(one.object);
                return one.body == body;
            });
            if (found->second.empty())
                all.erase(found);
        }
        return world.remove(body);
    }
    // The objects of a body, to colour or hide them.
    [[nodiscard]] std::vector<stage::Object> objects(Body body) const {
        std::vector<stage::Object> out;
        if (const auto found = all.find(body.slot); found != all.end())
            for (const auto& one : found->second)
                if (one.body == body)
                    out.push_back(one.object);
        return out;
    }
    // Once a frame, after World::update. It costs time only for bodies that moved.
    void show() {
        for (const auto& moved : world.moved()) {
            const auto found = all.find(moved.body.slot);
            if (found == all.end())
                continue;
            std::erase_if(found->second, [&](const Follower& one) {
                if (one.body != moved.body)
                    return !world.alive(one.body);
                return !stage.move(one.object, (moved.pose * one.offset).matrix(one.scale), moved.placed ? stage::Motion::teleport : stage::Motion::continuous);
            });
            if (found->second.empty())
                all.erase(found);
        }
    }
};

// The pieces of a thing that breaks, from objects that stand where they belong. `origin` is where the thing is.
[[nodiscard]] inline std::vector<Piece> piecesOf(const stage::Stage& stage, std::span<const stage::Object> objects, const Pose& origin = {}) {
    std::vector<Piece> out;
    for (const auto object : objects) {
        const auto stand = standOf(stage.where(object));
        out.push_back({hull(trianglesOf(stage, stage.modelOf(object))).scaled(stand.scale), origin.inverse() * stand.pose});
    }
    return out;
}
// The pictures of what breaks. All three must outlive it.
class Shards {
    struct Shown {
        Thing thing{};
        std::vector<stage::Object> pieces{};
        std::vector<Stand> stands{}; // Of each object in its piece.
        stage::Object whole{};
        Stand stand{};               // Of that one in the first piece.
        bool open = false;         // The pieces are shown.
    };
    Breakables& things;
    stage::Stage& stage;
    std::unordered_map<std::uint32_t, Shown> all; // By the slot of the thing.
    std::uint32_t seen = 0;

    void put(const Shown& one, std::uint32_t piece, stage::Motion motion) {
        const float size = things.size(one.thing, piece);
        const auto object = one.pieces[piece];
        if (!(size > 0)) {
            stage.show(object, false);
            return;
        }
        const auto& stand = one.stands[piece];
        stage.move(object, (things.where(one.thing, piece) * stand.pose).matrix(stand.scale * size), motion);
    }
    void put(const Shown& one, stage::Motion motion) {
        if (!one.open)
            stage.move(one.whole, (things.where(one.thing, 0) * one.stand.pose).matrix(one.stand.scale), motion);
        else
            for (std::uint32_t i = 0; i < one.pieces.size(); ++i)
                put(one, i, motion);
    }
    void open(Shown& one, bool now) {
        one.open = now;
        stage.show(one.whole, !now);
        for (const auto object : one.pieces)
            stage.show(object, now);
    }

  public:
    Shards(Breakables& things, stage::Stage& stage) : things(things), stage(stage), seen(things.changes()) {}

    // One object for each piece, in the order of the Cracks, where they are now. With `whole`, that object is shown until
    // the thing breaks and the pieces wait unseen.
    void add(Thing thing, std::span<const stage::Object> pieces, stage::Object whole = {}) {
        Shown one{.thing = thing, .pieces = {pieces.begin(), pieces.end()}, .whole = whole};
        if (!things.alive(thing) || pieces.empty() || (things.part(things.body(thing)).pieces.size() != pieces.size() && things.whole(thing)))
            throw std::invalid_argument("Physics: Shards::add needs a thing, and one object for each of its pieces");
        for (std::uint32_t i = 0; i < pieces.size(); ++i) {
            auto stand = standOf(stage.where(pieces[i]));
            stand.pose = things.where(thing, i).inverse() * stand.pose;
            one.stands.push_back(stand);
        }
        const bool has = whole.slot != UINT32_MAX;
        if (has) {
            one.stand = standOf(stage.where(whole));
            one.stand.pose = things.where(thing, 0).inverse() * one.stand.pose;
        }
        open(one, !has || !things.whole(thing));
        all[thing.slot] = std::move(one);
    }
    // Takes away the thing and its objects.
    bool remove(Thing thing) {
        if (const auto found = all.find(thing.slot); found != all.end() && found->second.thing == thing) {
            for (const auto object : found->second.pieces)
                stage.remove(object);
            stage.remove(found->second.whole);
            all.erase(found);
        }
        return things.remove(thing);
    }
    // Once a frame, after Breakables::update.
    void show() {
        const bool loaded = seen != things.changes();
        seen = things.changes();
        for (auto& [slot, one] : all) {
            const bool whole = things.whole(one.thing);
            if (loaded || (!one.open && !whole)) {
                open(one, one.whole.slot == UINT32_MAX || !whole);
                put(one, loaded ? stage::Motion::teleport : stage::Motion::continuous);
            }
            if (!whole) // Those that go.
                for (std::uint32_t i = 0; i < one.pieces.size(); ++i)
                    if (things.size(one.thing, i) < 1 && stage.visible(one.pieces[i]))
                        put(one, i, stage::Motion::continuous);
        }
        for (const auto& moved : things.world().moved()) {
            const auto part = things.part(moved.body);
            const auto found = all.find(part.thing.slot);
            if (part.pieces.empty() || found == all.end() || found->second.thing != part.thing)
                continue;
            const auto motion = moved.placed ? stage::Motion::teleport : stage::Motion::continuous;
            if (!found->second.open)
                put(found->second, motion);
            else
                for (const auto piece : part.pieces)
                    put(found->second, piece, motion);
        }
    }
};

// What the custom properties of a level's nodes say. In Blender they are Object Properties > Custom Properties:
//
//     collider   mesh, hull, box or none. Without it, what LevelRules::collider says.
//     mass       Kilograms. Lets it fall, as a hull unless collider says box.
//     driven     true for a door or a lift that the game moves.
//     trigger    true, or a name of yours, to tell who is inside instead of stopping them.
//     material   The name of a Material of the world.
//     layer      The name of a Layer.
//     breaks     Newton seconds. The nodes below it are its pieces, and its own model is shown until then. It falls when
//                it has a mass. The others are BreakSettings: shatters, carries, life, and rubble with a name of a Layer.
//                `held` on a piece fixes that one to the world.
//
// A node without a model gets a body only when it has a collider or a trigger: a box of twice its scale, which is what
// a cube-shaped empty shows in Blender.
enum class Collider { none, mesh, hull, box, cylinder };
struct LevelRules {
    Collider collider = Collider::mesh; // For nodes with a model that say nothing.
    Id layer{};
    std::uint64_t firstTag = 0;         // The body of node n has the tag firstTag + n.
    Breakables* things = nullptr;       // For the nodes that break. It has to outlive the bodies.
};
// The bodies of a level. Each shape is made once, whatever number of nodes use it. A large level can arrive over
// several frames, and make() can run on another thread while the game plays:
//
//     engine::physics::LevelBodies solid(level.file(), world);
//     std::thread maker([&] { while (!solid.make()) {} });  // Or once a frame: solid.make(1);
//     // Then, once a frame:
//     solid.add(world, 200);
class LevelBodies {
    struct Plan {
        std::uint32_t node = 0, shape = 0;
        BodySettings body{};
        glm::vec3 scale{1};
        Shape made{};
    };
    struct Kind {
        std::int32_t model = -1;
        Collider collider = Collider::box;
        Shape shape{};
    };
    struct Group { // A node that breaks.
        std::uint32_t node = 0;
        std::vector<std::uint32_t> nodes{}, shapes{}; // Its pieces.
        std::vector<Stand> stands{};                  // In the thing.
        std::vector<char> held{};
        BodySettings body{};
        BreakSettings how{};
        Cracks cracks{};
        Thing thing{};
    };
    std::vector<Kind> shapes;
    std::vector<Plan> plans;
    std::vector<Group> groups;
    Breakables* things = nullptr;
    std::size_t cut = 0, built = 0; // Groups with cracks, and those in the world.
    std::vector<Body> placed; // One for each node.
    const stage::LevelFile* file;
    std::size_t shaped = 0, scaled = 0, added = 0;

    static bool on(const stage::LevelNode& node, std::string_view key) {
        const auto* p = node.property(key);
        return p && (p->flag || p->number != 0 || (!p->text.empty() && p->text != "false"));
    }
    static float value(const stage::LevelNode& node, std::string_view key) {
        const auto* p = node.property(key);
        return p ? float(p->number) : 0;
    }
    std::uint32_t kindOf(std::int32_t model, Collider collider) {
        const auto same = std::ranges::find_if(shapes, [&](const Kind& kind) { return kind.model == model && kind.collider == collider; });
        const auto index = std::uint32_t(same - shapes.begin());
        if (index == shapes.size())
            shapes.push_back({model, collider});
        return index;
    }
    static std::string text(const stage::LevelNode& node, std::string_view key) {
        const auto* p = node.property(key);
        return p ? p->text : std::string{};
    }

  public:
    // Reads what the nodes say and throws with the name of the one that says something wrong. The file must outlive
    // the calls of make().
    LevelBodies(const stage::LevelFile& level, const World& world, const LevelRules& rules = {}) : things(rules.things), placed(level.nodes.size()), file(&level) {
        std::vector<std::int32_t> piece(level.nodes.size(), -1); // Which group a node is a piece of.
        const auto slants = [&](const stage::LevelNode& node) {
            return std::invalid_argument("Physics: The node " + node.name + " slants, because it was turned below a parent with different scales. Apply the scale of the parent");
        };
        const auto standing = [&](const stage::LevelNode& node) {
            try {
                return standOf(node.world);
            } catch (const std::invalid_argument&) {
                throw slants(node);
            }
        };
        for (std::uint32_t n = 0; n < level.nodes.size(); ++n)
            if (level.nodes[n].property("breaks"))
                piece[n] = std::int32_t(groups.size()), groups.push_back({.node = n});
        for (std::uint32_t n = 0; n < level.nodes.size(); ++n)
            for (auto parent = level.nodes[n].parent; parent >= 0 && piece[n] < 0; parent = level.nodes[std::size_t(parent)].parent)
                if (level.nodes[std::size_t(parent)].property("breaks"))
                    piece[n] = piece[std::size_t(parent)];
        for (std::uint32_t n = 0; n < level.nodes.size(); ++n) {
            const auto& node = level.nodes[n];
            const auto wrong = [&](const std::string& what) { return std::invalid_argument("Physics: The node " + node.name + " " + what); };
            const auto named = [&](BodySettings& body) {
                body.layer = rules.layer;
                if (const auto name = text(node, "layer"); !name.empty()) {
                    const auto id = world.layer(name);
                    if (!id)
                        throw wrong("is on the layer \"" + name + "\", which Settings::layers does not have");
                    body.layer = *id;
                }
                if (const auto name = text(node, "material"); !name.empty()) {
                    const auto id = world.material(name);
                    if (!id)
                        throw wrong("is made of \"" + name + "\", which Settings::materials does not have");
                    body.material = *id;
                }
                body.tag = rules.firstTag + n;
            };
            if (piece[n] >= 0) {
                auto& group = groups[std::size_t(piece[n])];
                if (group.node != n) {
                    if (node.model >= 0)
                        group.nodes.push_back(n), group.shapes.push_back(kindOf(node.model, Collider::hull)), group.held.push_back(on(node, "held"));
                    continue;
                }
                if (!things || &things->world() != &world)
                    throw wrong("breaks. Give LevelRules::things the Breakables of this world");
                named(group.body);
                group.body.motion = node.property("mass") ? Motion::moving : Motion::still;
                group.body.mass = value(node, "mass");
                group.how = {.strength = value(node, "breaks"), .shatters = on(node, "shatters"), .carries = value(node, "carries"), .life = value(node, "life")};
                if (!(group.how.strength > 0))
                    throw wrong("has breaks without a number above 0. It is the blow in newton seconds that breaks a joint");
                if (group.body.mass < 0 || (group.body.motion == Motion::moving && !(group.body.mass > 0)) || !(group.how.carries >= 0) || !(group.how.life >= 0))
                    throw wrong("has a mass, carries or life below 0");
                if (const auto name = text(node, "rubble"); !name.empty()) {
                    group.how.rubble = world.layer(name);
                    if (!group.how.rubble)
                        throw wrong("breaks into the layer \"" + name + "\", which Settings::layers does not have");
                }
                const auto stand = standing(node);
                group.body.at = stand.pose.at, group.body.turn = stand.pose.turn;
                continue;
            }
            const auto says = text(node, "collider");
            auto collider = node.model < 0 ? Collider::none : rules.collider;
            Plan plan{.node = n};
            if (const auto* mass = node.property("mass")) {
                if (!(mass->number > 0))
                    throw wrong("has a mass that is not above 0");
                plan.body.motion = Motion::moving;
                plan.body.mass = float(mass->number);
                collider = Collider::hull;
            } else {
                plan.body.motion = on(node, "driven") ? Motion::driven : Motion::still;
            }
            plan.body.trigger = on(node, "trigger");
            if (plan.body.trigger)
                collider = Collider::hull;
            if (says == "none")
                continue;
            if (says == "mesh")
                collider = Collider::mesh;
            else if (says == "hull")
                collider = Collider::hull;
            else if (says == "box")
                collider = Collider::box;
            else if (says == "cylinder")
                collider = Collider::cylinder;
            else if (!says.empty())
                throw wrong("has the collider \"" + says + "\". It can be mesh, hull, box, cylinder or none");
            if (collider == Collider::none)
                continue;
            if (node.model < 0)
                collider = Collider::box;
            if (collider == Collider::mesh && plan.body.motion == Motion::moving)
                throw wrong("has a mass and the collider mesh. What falls needs hull or box");
            named(plan.body);
            const auto stand = standing(node);
            plan.body.at = stand.pose.at;
            plan.body.turn = stand.pose.turn;
            plan.scale = stand.scale;
            if (collider == Collider::cylinder && std::abs(std::abs(plan.scale.x) - std::abs(plan.scale.z)) > 1e-3f * std::abs(plan.scale.x))
                collider = Collider::hull; // An oval is no cylinder.
            plan.shape = kindOf(node.model, collider);
            plans.push_back(std::move(plan));
        }
        for (auto& group : groups) {
            const auto& node = level.nodes[group.node];
            if (group.nodes.empty())
                throw std::invalid_argument("Physics: The node " + node.name + " breaks and has no pieces. Make them its children");
            const auto inverse = Pose{group.body.at, group.body.turn}.inverse();
            for (const auto n : group.nodes) {
                auto stand = standing(level.nodes[n]);
                stand.pose = inverse * stand.pose;
                group.stands.push_back(stand);
            }
        }
    }
    // Makes the shapes of at most so many models. True when all are there. Any thread, one at a time.
    bool make(std::size_t models = SIZE_MAX) {
        for (; shaped < shapes.size() && models; ++shaped, --models) {
            auto& kind = shapes[shaped];
            if (kind.model < 0) {
                kind.shape = box({2, 2, 2});
                continue;
            }
            try {
                const auto model = trianglesOf(file->scene(std::size_t(kind.model)));
                kind.shape = kind.collider == Collider::mesh ? mesh(model) : kind.collider == Collider::hull ? hull(model) : kind.collider == Collider::cylinder ? cylinder(model) : box(model);
            } catch (const std::invalid_argument& error) {
                throw std::invalid_argument(std::string(error.what()) + " (the model " + file->models[std::size_t(kind.model)].name + " of the level)");
            }
        }
        if (shaped < shapes.size())
            return false;
        for (; scaled < plans.size(); ++scaled)
            plans[scaled].made = shapes[plans[scaled].shape].shape.scaled(plans[scaled].scale);
        for (; cut < groups.size() && models; ++cut, --models) {
            auto& group = groups[cut];
            const auto same = std::find_if(groups.begin(), groups.begin() + std::ptrdiff_t(cut), [&](const Group& other) {
                if (other.shapes != group.shapes || other.held != group.held)
                    return false;
                for (std::size_t i = 0; i < group.stands.size(); ++i) {
                    const auto &a = group.stands[i], &b = other.stands[i];
                    if (glm::distance(a.pose.at, b.pose.at) > 1e-4f || std::abs(glm::dot(a.pose.turn, b.pose.turn)) < 1 - 1e-6f || glm::distance(a.scale, b.scale) > 1e-4f)
                        return false;
                }
                return true;
            });
            if (same != groups.begin() + std::ptrdiff_t(cut)) { // Fifty windows of one kind.
                group.cracks = same->cracks;
                continue;
            }
            std::vector<Piece> pieces;
            for (std::size_t i = 0; i < group.nodes.size(); ++i)
                pieces.push_back({shapes[group.shapes[i]].shape.scaled(group.stands[i].scale), group.stands[i].pose, group.held[i] != 0});
            group.cracks = Cracks(pieces);
        }
        return cut == groups.size();
    }
    // Puts at most so many bodies into the world. True when the whole level is there. Call it when make() returned true.
    bool add(World& world, std::size_t bodies = SIZE_MAX) {
        if (scaled < plans.size() || cut < groups.size())
            return false;
        std::vector<New> next;
        const auto count = std::min(bodies, plans.size() - added);
        next.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            next.push_back({plans[added + i].made, plans[added + i].body});
        const auto made = world.add(next);
        for (std::size_t i = 0; i < count; ++i)
            placed[plans[added + i].node] = made[i];
        added += count;
        // Last, so that they find what they stand on.
        for (auto left = bodies - count; added == plans.size() && built < groups.size() && left; ++built, --left) {
            auto& group = groups[built];
            group.thing = things->add(group.cracks, group.how, group.body);
        }
        return added == plans.size() && built == groups.size();
    }
    // Takes at most so many away again. True when none is left.
    bool remove(World& world, std::size_t bodies = SIZE_MAX) {
        for (; built && bodies; --bodies)
            things->remove(std::exchange(groups[--built].thing, Thing{}));
        const auto count = std::min(bodies, added);
        std::vector<Body> gone;
        for (std::size_t i = 0; i < count; ++i)
            gone.push_back(std::exchange(placed[plans[--added].node], Body{}));
        world.remove(gone);
        return !added && !built;
    }
    // The thing of a node that breaks, or an empty one.
    [[nodiscard]] Thing thing(std::size_t node) const {
        const auto found = std::ranges::find(groups, std::uint32_t(node), &Group::node);
        return found == groups.end() ? Thing{} : found->thing;
    }
    // The body of a node, or an empty one.
    [[nodiscard]] Body body(std::size_t node) const { return placed.at(node); }
    // Lets the objects of the level that move follow their bodies.
    void follow(Props& props, const stage::Level& level, const World& world) const {
        for (std::size_t n = 0; n < placed.size(); ++n)
            if (placed[n] && world.motion(placed[n]) != Motion::still && level.object(n).slot != UINT32_MAX)
                props.follow(level.object(n), placed[n]);
    }
    // And lets the pictures of what breaks do the same.
    void follow(Shards& shards, const stage::Level& level) const {
        for (const auto& group : groups) {
            if (!group.thing)
                continue;
            std::vector<stage::Object> pieces;
            for (const auto n : group.nodes)
                pieces.push_back(level.object(n));
            shards.add(group.thing, pieces, level.object(group.node));
        }
    }
};
} // namespace engine::physics
