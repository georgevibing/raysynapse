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

// What the custom properties of a level's nodes say. In Blender they are Object Properties > Custom Properties:
//
//     collider   mesh, hull, box or none. Without it, what LevelRules::collider says.
//     mass       Kilograms. Lets it fall, as a hull unless collider says box.
//     driven     true for a door or a lift that the game moves.
//     trigger    true, or a name of yours, to tell who is inside instead of stopping them.
//     material   The name of a Material of the world.
//     layer      The name of a Layer.
//
// A node without a model gets a body only when it has a collider or a trigger: a box of twice its scale, which is what
// a cube-shaped empty shows in Blender.
enum class Collider { none, mesh, hull, box };
struct LevelRules {
    Collider collider = Collider::mesh; // For nodes with a model that say nothing.
    Id layer{};
    std::uint64_t firstTag = 0;         // The body of node n has the tag firstTag + n.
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
    std::vector<Kind> shapes;
    std::vector<Plan> plans;
    std::vector<Body> placed; // One for each node.
    const stage::LevelFile* file;
    std::size_t shaped = 0, scaled = 0, added = 0;

    static bool on(const stage::LevelNode& node, std::string_view key) {
        const auto* p = node.property(key);
        return p && (p->flag || p->number != 0 || (!p->text.empty() && p->text != "false"));
    }
    static std::string text(const stage::LevelNode& node, std::string_view key) {
        const auto* p = node.property(key);
        return p ? p->text : std::string{};
    }

  public:
    // Reads what the nodes say and throws with the name of the one that says something wrong. The file must outlive
    // the calls of make().
    LevelBodies(const stage::LevelFile& level, const World& world, const LevelRules& rules = {}) : placed(level.nodes.size()), file(&level) {
        for (std::uint32_t n = 0; n < level.nodes.size(); ++n) {
            const auto& node = level.nodes[n];
            const auto wrong = [&](const std::string& what) { return std::invalid_argument("Physics: The node " + node.name + " " + what); };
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
            else if (!says.empty())
                throw wrong("has the collider \"" + says + "\". It can be mesh, hull, box or none");
            if (collider == Collider::none)
                continue;
            if (node.model < 0)
                collider = Collider::box;
            if (collider == Collider::mesh && plan.body.motion == Motion::moving)
                throw wrong("has a mass and the collider mesh. What falls needs hull or box");
            plan.body.layer = rules.layer;
            if (const auto name = text(node, "layer"); !name.empty()) {
                const auto id = world.layer(name);
                if (!id)
                    throw wrong("is on the layer \"" + name + "\", which Settings::layers does not have");
                plan.body.layer = *id;
            }
            if (const auto name = text(node, "material"); !name.empty()) {
                const auto id = world.material(name);
                if (!id)
                    throw wrong("is made of \"" + name + "\", which Settings::materials does not have");
                plan.body.material = *id;
            }
            plan.body.tag = rules.firstTag + n;
            Stand stand;
            try {
                stand = standOf(node.world);
            } catch (const std::invalid_argument&) {
                throw wrong("slants, because it was turned below a parent with different scales. Apply the scale of the parent");
            }
            plan.body.at = stand.pose.at;
            plan.body.turn = stand.pose.turn;
            plan.scale = stand.scale;
            const auto same = std::ranges::find_if(shapes, [&](const Kind& kind) { return kind.model == node.model && kind.collider == collider; });
            plan.shape = std::uint32_t(same - shapes.begin());
            if (same == shapes.end())
                shapes.push_back({node.model, collider});
            plans.push_back(std::move(plan));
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
                kind.shape = kind.collider == Collider::mesh ? mesh(model) : kind.collider == Collider::hull ? hull(model) : box(model);
            } catch (const std::invalid_argument& error) {
                throw std::invalid_argument(std::string(error.what()) + " (the model " + file->models[std::size_t(kind.model)].name + " of the level)");
            }
        }
        if (shaped < shapes.size())
            return false;
        for (; scaled < plans.size(); ++scaled)
            plans[scaled].made = shapes[plans[scaled].shape].shape.scaled(plans[scaled].scale);
        return true;
    }
    // Puts at most so many bodies into the world. True when the whole level is there. Call it when make() returned true.
    bool add(World& world, std::size_t bodies = SIZE_MAX) {
        if (scaled < plans.size())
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
        return added == plans.size();
    }
    // Takes at most so many away again. True when none is left.
    bool remove(World& world, std::size_t bodies = SIZE_MAX) {
        const auto count = std::min(bodies, added);
        std::vector<Body> gone;
        for (std::size_t i = 0; i < count; ++i)
            gone.push_back(std::exchange(placed[plans[--added].node], Body{}));
        world.remove(gone);
        return !added;
    }
    // The body of a node, or an empty one.
    [[nodiscard]] Body body(std::size_t node) const { return placed.at(node); }
    // Lets the objects of the level that move follow their bodies.
    void follow(Props& props, const stage::Level& level, const World& world) const {
        for (std::size_t n = 0; n < placed.size(); ++n)
            if (placed[n] && world.motion(placed[n]) != Motion::still && level.object(n).slot != UINT32_MAX)
                props.follow(level.object(n), placed[n]);
    }
};
} // namespace engine::physics
