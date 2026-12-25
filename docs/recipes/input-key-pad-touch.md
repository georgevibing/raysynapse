# React to a key, a gamepad and touch

Read `host::Input::move()`, `down()`, `pressed()`, and `look` — the same code responds to the keyboard, a gamepad and the touch controls in the browser. For names of your own, such as `Do::jump`, and controls you choose, see [actions](../input.md).

```cpp
#include "host/game.hpp"
#include <algorithm>
#include <cmath>

struct PlayerControl {
    glm::vec3 position{0.f};
    float heading = 0.f, verticalSpeed = 0.f;
    bool grounded = true;

    // The same for WASD, the arrows, the left stick and the touch stick in the browser.
    void step(const host::Input& input, float seconds) {
        const glm::vec2 stick = input.move(); // x = right, y = forward; length <= 1.
        const float runSpeed = input.down(host::Key::shift) ? 7.f : 4.f;
        const glm::vec3 wish(stick.x, 0.f, -stick.y); // W / up moves toward -Z.
        position += wish * (runSpeed * seconds);
        if (glm::length(stick) > 0.05f) heading = std::atan2(wish.x, wish.z); // yaw 0 faces +Z.

        // Space, the lower button of a gamepad or the touch button triggers once on press and never repeats while held.
        if (grounded && input.pressed(host::Key::space)) {
            verticalSpeed = 5.5f;
            grounded = false;
        }
        verticalSpeed -= 16.f * seconds;
        position.y += verticalSpeed * seconds;
        if (position.y <= 0.f) { position.y = 0.f; verticalSpeed = 0.f; grounded = true; }
    }
};
```

On Windows Escape closes the game. Override `escape()` to use the key first, for example to close a panel. The start button of a gamepad asks the same and closes nothing. In the browser both ask the game too.

```cpp
#include "host/game.hpp"
#include <utility>

class PanelGame : public host::Game { // Your MyGame, which also has update, draw and renderer.
    bool panel = false;
    bool escape() override { return std::exchange(panel, false); } // True only while a panel was open.
};
```

## What you should see

Pressing WASD/arrows, pushing the left stick of a gamepad or dragging the virtual stick on touch screens moves and turns the character smoothly, holding Shift sprints, and tapping Space jumps once without bouncing repeatedly while held. Escape closes an open panel, and a second press closes the window.

## Likely mistakes

- **Using `input.down(Key::space)` for one-shot actions like jump or fire**: `down()` stays true every frame while held; use `input.pressed()` for rising edges.
- **Forgetting that `stick.y` is `+1` forward while world forward is `-Z`**: negate `stick.y` when mapping to world `Z` (`vec3(stick.x, 0, -stick.y)`).
