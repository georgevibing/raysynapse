#pragma once
// Internal: coarse graph of the whole world, for routes over ground that is not loaded. The world is divided into square
// regions. A room is a connected part of the ground within one region, and gates join the rooms.
#include "map.hpp"

namespace raysynapse::navigation::detail {
struct Overview {
    struct Gate {
        std::array<glm::vec3, 2> at{}; // Position on both sides: the same point, or the ends of a link.
        std::array<std::uint32_t, 2> rooms{};
        float cost = 0;
        bool both = true;
    };
    struct Room {
        Key region;
        std::vector<std::uint32_t> gates;
        std::vector<float> costs; // Cost from each gate to every other one.
    };
    struct Floor {               // The part of a room in one tile.
        std::uint64_t cells = 0; // Occupancy mask of 8 by 8 cells.
        std::uint32_t room = 0;
        std::int16_t bottom = 0, top = 0; // Quarters of a metre.
    };
    struct Leg {
        std::uint32_t gate = 0;
        unsigned side = 0; // Side from which the gate is entered.
        float rest = 0;    // Metres from there to the goal.
    };
    int side = 16; // Tiles along one side of a region.
    std::vector<Gate> gates;
    std::vector<Room> rooms;
    std::vector<std::pair<Key, Floor>> floors; // Sorted by tile.

    [[nodiscard]] std::vector<std::uint32_t> at(glm::vec3 point, const Reach& reach, double tileSize) const; // Rooms there, the nearest first.
    bool route(glm::vec3 from, std::span<const std::uint32_t> starts, glm::vec3 to, std::span<const std::uint32_t> goals, std::vector<Leg>& out) const;
    template <class F> bool open(std::uint32_t room, F&& missing) const { // Whether something of that room is missing.
        const auto [z, x] = rooms[room].region;
        for (int row = z * side; row < (z + 1) * side; ++row)
            for (auto it = std::ranges::lower_bound(floors, Key(row, x * side), {}, &std::pair<Key, Floor>::first); it != floors.end() && it->first < Key(row, (x + 1) * side); ++it)
                if (it->second.room == room && missing(it->first))
                    return true;
        return false;
    }
};
} // namespace raysynapse::navigation::detail
