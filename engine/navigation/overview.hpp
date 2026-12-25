#pragma once
// Inside the module: the whole world in short, for ways over ground that is not loaded. The world is cut into square
// regions. A room is ground of one region that hangs together there, and gates lead from room to room.
#include "map.hpp"

namespace engine::navigation::detail {
struct Overview {
    struct Gate {
        std::array<glm::vec3, 2> at{}; // On both sides. The same place, or the ends of a link.
        std::array<std::uint32_t, 2> rooms{};
        float cost = 0;
        bool both = true;
    };
    struct Room {
        Key region;
        std::vector<std::uint32_t> gates;
        std::vector<float> costs; // From each gate to each other one.
    };
    struct Floor {               // Of one room in one tile.
        std::uint64_t cells = 0; // 8 by 8 of them, and where the room is.
        std::uint32_t room = 0;
        std::int16_t bottom = 0, top = 0; // Quarters of a metre.
    };
    struct Leg {
        std::uint32_t gate = 0;
        unsigned side = 0; // From which it goes through.
        float rest = 0;    // Metres from there to the goal.
    };
    int side = 16; // Tiles of a region.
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
} // namespace engine::navigation::detail
