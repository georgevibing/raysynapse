# Play and blend animation clips

Crossfade between named clips on an animated stage object and advance all skeletons once per frame.

```cpp
#include "host/world.hpp"

// Switch clips by action name with a smooth crossfade, then advance all animated copies.
inline raysynapse::stage::UpdateReport updateClipBlend(host::World& world, const host::Model& character,
                                                   bool moving, float seconds) {
    // world.play() only starts a crossfade when the target clip changes.
    world.play(character, moving ? "walk" : "idle", 0.25f);

    // Or drive any spawned animated copy directly through Stage::play():
    const int clip = world.stage.clip(character.model, moving ? "Walk" : "Idle");
    if (clip >= 0) {
        if (auto* player = world.stage.player(character.object); player && player->clip() != clip)
            (void)world.stage.play(character.object, clip, true, 0.25f);
    }
    return world.animate(seconds);
}
```

## What you should see

The character smoothly blends from its idle pose into its walk cycle over 0.25 seconds when `moving` becomes `true`, and blends back when stopped. Stage reports packed motion to the pipeline. Leave `effects.packedMotion` unset to use previous limb positions.

## Likely mistakes

- **Calling `Stage::play()` unconditionally every frame**: restarting a clip every tick freezes it at time 0; check `player->clip() != clip` or use `host::World::play()`.
- **Passing negative or NaN `seconds` to `world.animate(seconds)`**: `Stage::update` rejects invalid times and returns an `UpdateReport` with `UpdateError::invalidTime`.
