# Attach an object to a hand

Place a held prop on an animated character's joint each frame using `raysynapse::animation::attachment`.

```cpp
#include "host/world.hpp"
#include <raysynapse/animation/attachments.hpp>
#include <glm/gtc/matrix_transform.hpp>

// Call after world.animate(seconds) so player->joints() holds the current frame's pose.
inline bool attachPropToJoint(host::World& world, const host::Model& actor, raysynapse::stage::Object prop,
                              std::string_view boneName, glm::vec3 localOffset = {0.f, 0.1f, 0.f}) {
    const auto* rig = world.stage.rig(actor.model);
    const auto* player = world.stage.player(actor.object);
    if (!rig || !player) return false;
    const int bone = rig->bone(boneName);
    if (bone < 0) return false;
    const glm::mat4 actorWorld = world.stage.where(actor.object);
    const glm::mat4 offset = glm::translate(glm::mat4(1.f), localOffset);
    const glm::mat4 propWorld = raysynapse::animation::attachment(actorWorld, player->joints(), bone, offset);
    return world.stage.move(prop, propWorld);
}
```

## What you should see

The prop follows the named skeleton joint (for example `"HeadJoint"` or `"HandR"`) cleanly through idle, walking, and turning animations, inheriting both position and orientation.

## Likely mistakes

- **Calling `attachPropToJoint` before `world.animate(seconds)`**: `player->joints()` still holds the previous frame's matrices, making the prop lag one frame behind the hand.
- **Passing a negative or unknown bone index to `attachment()`**: `rig->bone(name)` returns `-1` when a joint name does not exist; `attachment()` throws `std::out_of_range` if you do not check `bone >= 0`.
