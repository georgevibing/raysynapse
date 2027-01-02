#pragma once
// Fills a map from a level file. Its models are the ground, and custom properties of its nodes define the rest.
//
//     raysynapse::navigation::Map map;
//     raysynapse::navigation::LevelGround ground(level.file(), map, {.kinds = {"ground", "mud", "road"}});
//     map.finish();
//     map.open(ground.door("Gate"), true);
//
// In Blender they are Object Properties > Custom Properties. On a node with a model:
//
//     ground     A name of LevelRules::kinds, `wall` for geometry that only blocks, or `none` to leave it out.
//                Nodes that move or do not collide in RaySynapse::physics are left out as well: those with a mass, driven,
//                breaks, a trigger, or the collider none.
//
// On an empty, which takes a box of twice its scale, as a cube-shaped empty shows it:
//
//     ground     The kind of the ground in the box.
//     door       true, or a number with its keys: an agent with one of these bits in Who::keys can pass it when closed.
//     open       true for a door that is open at first.
//     link       The name of the node where a jump, a ladder or a lift goes to from here. With `seconds`, `wait`, `kind`,
//                `room` and `oneway`, as in LinkSettings.
//
// CMake: RaySynapse::navigation and RaySynapse::stage.

#include "../stage/level.hpp"
#include "scene.hpp"

#include <string>
#include <string_view>
#include <unordered_map>

namespace raysynapse::navigation {
struct LevelRules {
    std::vector<std::string> kinds;  // The names of the kinds of ground, from kind 0 on.
    glm::mat4 at{1};                 // Placement of the level, without scale.
    Platform on{};                   // Platform that carries the whole level, such as a ship. `at` is then in its space.
    bool triangles = true;           // False when Map::load() has read them from a baked file.
};
class LevelGround {
    std::unordered_map<std::string, Door> doors;
    std::unordered_map<std::string, Link> links;
    std::unordered_map<std::string, Zone> zones;
    std::vector<Ground> grounds;
    std::vector<Obstacle> walls;

    static bool on(const stage::LevelNode& node, std::string_view key) {
        const auto* p = node.property(key);
        return p && (p->flag || p->number != 0 || (!p->text.empty() && p->text != "false"));
    }
    static std::invalid_argument wrong(const stage::LevelNode& node, const std::string& what) { return std::invalid_argument("Navigation: The node " + node.name + " " + what); }
    static float number(const stage::LevelNode& node, std::string_view key, float otherwise) {
        const auto* p = node.property(key);
        if (!p)
            return otherwise;
        if (p->type != stage::LevelProperty::Type::number)
            throw wrong(node, "has the property " + std::string(key) + ", which has to be a number");
        return float(p->number);
    }
    template <class T> static T named(const std::unordered_map<std::string, T>& all, std::string_view name) {
        const auto found = all.find(std::string(name));
        return found == all.end() ? T{} : found->second;
    }

  public:
    // Adds the level to the map, which builds it in update() or finish(). Throws std::invalid_argument with the name of
    // the node for an invalid property.
    LevelGround(const stage::LevelFile& level, Map& map, const LevelRules& rules = {}) {
        std::unordered_map<std::int32_t, render::Scene> models; // Each is read once.
        std::vector<bool> loose(level.nodes.size());            // The node or one of its parents moves.
        for (std::size_t n = 0; n < level.nodes.size(); ++n) {
            const auto& node = level.nodes[n];
            const auto place = rules.at * node.world;
            const auto* says = node.property("ground");
            const auto* solid = node.property("collider");
            loose[n] = (node.parent >= 0 && loose[std::size_t(node.parent)]) || node.property("mass") || on(node, "driven") || node.property("breaks");
            std::uint8_t kind = 0;
            const bool wall = says && says->text == "wall", none = says && says->text == "none";
            if (says && !wall && !none) {
                const auto found = std::ranges::find(rules.kinds, says->text);
                if (found == rules.kinds.end() || found - rules.kinds.begin() >= std::ptrdiff_t(kinds))
                    throw wrong(node, "has the ground \"" + says->text + "\". It can be wall, none or a name of LevelRules::kinds");
                kind = std::uint8_t(found - rules.kinds.begin());
            }
            if (node.model >= 0) {
                if (!rules.triangles || none || (!says && (loose[n] || on(node, "trigger") || (solid && solid->text == "none"))))
                    continue;
                auto known = models.find(node.model);
                if (known == models.end())
                    known = models.emplace(node.model, level.scene(std::size_t(node.model))).first;
                if (std::ranges::none_of(known->second.draws, [](const auto& draw) { return draw.indexCount > 0; }))
                    continue;
                grounds.push_back(map.add(meshOf(known->second, place).as(kind, !wall), {}, 1, rules.on));
                continue;
            }
            // The box of an empty, or the place where a link begins.
            Pose pose{.at = glm::vec3(place[3])};
            glm::vec3 size(0);
            glm::mat3 turn(1);
            for (int axis = 0; axis < 3; ++axis) {
                size[axis] = glm::length(glm::vec3(place[axis]));
                if (size[axis] > 0)
                    turn[axis] = glm::vec3(place[axis]) / size[axis];
            }
            if (glm::determinant(turn) < 0)
                turn[0] = -turn[0];
            pose.turn = glm::quat_cast(turn);
            const auto room = [&] {
                if (!(std::min({size.x, size.y, size.z}) > 0))
                    throw wrong(node, "has zero scale on an axis, so its box is empty");
                return box(size * 2.f);
            };
            if (says && !none && !wall && !node.property("door"))
                zones[node.name] = map.mark(room(), pose, kind, rules.on);
            else if (wall)
                walls.push_back(map.block(room(), pose, true, rules.on));
            if (const auto* door = node.property("door"); door && (on(node, "door") || door->type == stage::LevelProperty::Type::number)) {
                const auto made = map.door(room(), pose, door->type == stage::LevelProperty::Type::number ? std::uint32_t(door->number) : 0, rules.on);
                map.open(made, on(node, "open"));
                doors[node.name] = made;
            }
            if (const auto* link = node.property("link")) {
                const auto* to = level.node(link->text);
                if (!to)
                    throw wrong(node, "links to \"" + link->text + "\", and the level has no node with this name");
                LinkSettings set{.from = pose.at, .to = glm::vec3(rules.at * to->world[3]), .fromOn = rules.on, .toOn = rules.on};
                set.seconds = number(node, "seconds", 1), set.wait = number(node, "wait", 0);
                const float use = number(node, "kind", 0), most = number(node, "room", 1);
                if (use < 0 || use > 31 || most < 1 || !(set.seconds >= 0) || !(set.wait >= 0))
                    throw wrong(node, "has a link with a value out of range: kind is 0 to 31, room 1 or more, and seconds and wait 0 or more");
                set.kind = std::uint8_t(use), set.room = unsigned(most), set.both = !on(node, "oneway");
                links[node.name] = map.link(set);
            }
        }
    }
    // The object made from the node with this name. Empty if there is none.
    [[nodiscard]] Door door(std::string_view name) const { return named(doors, name); }
    [[nodiscard]] Link link(std::string_view name) const { return named(links, name); }
    [[nodiscard]] Zone zone(std::string_view name) const { return named(zones, name); }
    // Removes everything of the level from the map: its ground, walls, doors, links and zones.
    void remove(Map& map) {
        for (const auto one : grounds)
            map.remove(one);
        for (const auto one : walls)
            map.remove(one);
        for (const auto& [name, one] : doors)
            map.remove(one);
        for (const auto& [name, one] : links)
            map.remove(one);
        for (const auto& [name, one] : zones)
            map.remove(one);
        grounds.clear(), walls.clear(), doors.clear(), links.clear(), zones.clear();
    }
};
} // namespace raysynapse::navigation
