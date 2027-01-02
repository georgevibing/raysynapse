# People in a world that loads in parts

Keep only the ground around the player and still find ways through the whole world. See [find the way](../navigation.md#load-a-large-world-in-parts).

```cpp
#include <raysynapse/navigation/crowd.hpp>
#include <functional>
#include <set>

using raysynapse::navigation::Area;
constexpr float side = 64; // Metres of a part. The world has 16 by 16 of them, from 0, 0 on.
constexpr int across = 16;
Area partAt(int i) {
    const glm::vec2 low(float(i % across) * side, float(i / across) * side);
    return {low, low + side};
}

// In a tool, before the game ships: `whole` has all of the level.
void bakeParts(const raysynapse::navigation::Map& whole, const std::function<void(std::string name, std::vector<std::byte>)>& write) {
    for (int i = 0; i < across * across; ++i)
        write("ground-" + std::to_string(i), whole.bake(partAt(i)));
    write("overview", whole.bakeOverview());
}

// In the game: map.loadOverview() while it starts, and this once a frame.
class Ground {
    std::set<int> here;

  public:
    // `read` gets the file of a part, now or some frames later, and gives it to map.stream().
    void update(raysynapse::navigation::Map& map, raysynapse::navigation::Crowd& crowd, glm::vec3 player, const std::function<void(int)>& read) {
        std::vector<glm::vec3> wanted{player};
        for (const auto& agent : crowd.agents()) // Whoever waits for ground gets it, up to 300 metres away.
            if (agent.why == raysynapse::navigation::Why::notLoaded && length(agent.at - player) < 300)
                wanted.push_back(agent.at);
        for (int i = 0; i < across * across; ++i) {
            const auto part = partAt(i);
            float off = 1e9f;
            for (const auto at : wanted) {
                const glm::vec2 p(at.x, at.z);
                off = std::min(off, length(max(max(part.low - p, p - part.high), glm::vec2(0))));
            }
            if (off < side && here.insert(i).second)
                read(i);
            else if (off > side * 1.5f && here.erase(i))
                map.unload(part);
        }
        map.update();
    }
};
```

## What you should see

Somebody who is sent across the world sets out at once, although most of it is not there. The ground comes in front of them and goes behind them.

## Likely mistakes

- **Somebody stops at the edge of a part**: `agent.why` is `notLoaded`. Load what is around them, as here, or take them out until the player comes near.
- **Ground is missing at the edge of the world**: a tile belongs to the part that its middle is in. Let the outer parts reach a few metres further.
