# A lift that comes when somebody waits

People find their way over the lift by themselves. They wait for it, ride and step off. See [find the way](../navigation.md#walk-on-a-ship-a-train-or-a-lift).

```cpp
#include <raysynapse/navigation/crowd.hpp>
#include <algorithm>
#include <vector>

class Lift {
    static constexpr float speed = 2, stay = 2, most = 10; // Metres in a second, and seconds at a floor.
    glm::vec3 shaft;                            // Its middle, on the lowest floor.
    std::vector<float> floors;                  // Metres above that.
    std::vector<raysynapse::navigation::Link> doors;
    raysynapse::navigation::Platform cabin;
    std::size_t next = 0;
    float height = 0, still = 0, here = 0;

  public:
    // The cabin is 3 by 3 metres. Every floor ends 0.1 metres in front of it, on the side of lower z.
    Lift(raysynapse::navigation::Map& map, glm::vec3 where, std::vector<float> heights) : shaft(where), floors(std::move(heights)), cabin(map.platform({.at = where})) {
        const std::vector<glm::vec3> plate{{-1.5f, 0, -1.5f}, {-1.5f, 0, 1.5f}, {1.5f, 0, 1.5f}, {-1.5f, 0, -1.5f}, {1.5f, 0, 1.5f}, {1.5f, 0, -1.5f}};
        map.add({.points = plate}, {}, 1, cabin);
        for (const float up : floors)
            doors.push_back(map.link({.from = where + glm::vec3(0, up, -2.1f), .to = {0, 0, -.6f}, .seconds = .6f, .toOn = cabin, .gap = 1.6f, .wait = 4}));
    }
    // Once a frame, before map.update().
    void update(raysynapse::navigation::Map& map, const raysynapse::navigation::Crowd& crowd, float seconds) {
        for (const auto& one : crowd.crossings()) // It stays while people get on and off.
            if (std::ranges::find(doors, one.link) != doors.end())
                still = 0;
        const bool stands = height == floors[next];
        still = stands ? still + seconds : 0, here = stands ? here + seconds : 0;
        if (still > stay || here > most)
            for (std::size_t i = 1; i <= floors.size(); ++i) // The next floor where somebody waits, outside or in the cabin.
                if (const auto floor = (next + i) % floors.size(); crowd.waiting(doors[floor])) {
                    next = floor;
                    break;
                }
        height = std::clamp(floors[next], height - speed * seconds, height + speed * seconds);
        map.drive(cabin, {.at = shaft + glm::vec3(0, height, 0)});
    }
    float at() const { return height; } // To draw it.
};
```

## What you should see

Somebody who is sent to another floor walks to the lift and stands in front of it. The lift comes, they step on, and it takes them to their floor. Several people get on one after the other.

## Likely mistakes

- **Nobody gets on**: an end of the link is not on ground. `map.draw` shows it in red. The edge of a floor is the radius of a body away from its real edge.
- **They take the stairs**: the search takes those for quicker. `.wait` has the seconds that somebody usually stands at the door and in the cabin.
- **People step on while it still moves**: make `.gap` of the links smaller. It is the distance between the two ends, so it cannot be less than that at the stop.
