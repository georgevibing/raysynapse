# Rewind time

Hold a key and everything that fell flies back to where it was. Let go and the game goes on from there. See [save the physics and go back](../physics-saves.md).

```cpp
#include <raysynapse/physics/physics.hpp>

#include <deque>

class Rewind {
  public:
    explicit Rewind(raysynapse::physics::World& world, float seconds = 10) : world(world), most(std::size_t(seconds * 10)) {}

    // Once a frame, in place of world.update(). `back` is true while the player holds the key.
    void update(float seconds, bool back) {
        since += seconds;
        if (!back) {
            world.update(seconds);
            if (since < .1f)
                return;
            since = 0;
            moments.push_back(world.save());
            if (moments.size() > most)
                moments.pop_front();
        } else if (since >= .1f && !moments.empty()) {
            since = 0;
            world.load(moments.back());
            if (moments.size() > 1)
                moments.pop_back(); // The first one stays, so time stops there.
        }
    }

  private:
    raysynapse::physics::World& world;
    std::deque<raysynapse::physics::Save> moments;
    std::size_t most;
    float since = 0;
};
```

## What you should see

A tower that fell stands up again, ten pictures a second, and falls the same way when you let go. Take a save every frame for a smooth rewind of a small scene.

## Likely mistakes

- **The hero stays where they are**: their `Character` is in the world's save, but health, clips and the camera are yours. Keep them beside each save.
- **Memory grows**: 1,000 bodies in motion take about half a megabyte a save. Keep fewer seconds.
- **Nothing moves on the screen**: call `props.show()` in every frame, also while the key is held.
