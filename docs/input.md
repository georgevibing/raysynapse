# Keyboard, mouse, gamepads and touch

Ask for "jump", not for the space bar. You name what the player can do and list the keys, buttons and fingers for it. The same code runs on Windows and in the browser, no press gets lost, and hints show the right button. The module is optional. A game that does not link it pays nothing.

## Use it

New games have it. Give each action a name and its controls in `actions.hpp`:

```cpp
enum class Do { move, look, jump, pause };

{Do::move, "move", Type::stick, {wasd, arrows, Pad::leftStick, Touch::stick}},
{Do::look, "look", Type::look, {Mouse::move, Pad::rightStick, Touch::look}},
{Do::jump, "jump", Type::button, {Key::space, Pad::south, Touch::tap}},
{Do::pause, "pause", Type::button, {Key::escape, Pad::start}},
```

Then ask in `update` of `main.cpp`:

```cpp
const glm::vec2 way = player.stick(Do::move);  // Up to 1 long. Up and right are positive.
const glm::vec2 turn = player.look(Do::look);  // Radians since the last frame.
if (player.pressed(Do::jump)) jump();          // Once a press.
```

An older game or your own host links the module, and calls both lines once a frame:

```cmake
set(RAYSYNAPSE_BUILD_INPUT ON)          # Before adding the engine
target_link_libraries(my_player PRIVATE RaySynapse::input)
```

```cpp
#include <raysynapse/input/input.hpp>

raysynapse::input::Devices devices({.window = handle, .canvas = "#view"}); // The HWND, or the canvas of the page.
raysynapse::input::Actions player(devices, actions());

devices.poll();
player.update();
```

Your game keeps its window and its loop. The module only listens. Keys are places, so `Key::w` is right for walking on a French keyboard too. `devices.label(Key::w)` tells what is printed there.

### Ask about a button

| Call | True or the value |
|---|---|
| `pressed`, `presses` | It went down since the last frame, and how often |
| `down`, `heldFor` | It is held, and for how many seconds |
| `released` | The player let go |
| `cancelled` | It ended without the player: a menu opened, or the gamepad is gone |
| `tapped`, `doubleTapped` | Let go within 0.2 s, and again within 0.3 s |
| `longPressed`, `longPress` | Held for 0.4 s, and how far it is on the way there |
| `repeated`, `navigate` | Steps through a menu while it is held |
| `take(Do::jump, .1f)` | Pressed up to 0.1 s ago. Ask it on the ground, and a jump that came just too early still counts |

Loose a charged shot on `released`, and drop it on `cancelled`.

### Move in fixed steps

A game with physics in equal steps asks what `step` returns. Each press reaches exactly one step at any frame rate:

```cpp
while (behind >= tick) {
    const auto& now = player.step(tick);
    if (now.pressed(Do::jump)) jump();
    behind -= tick;
}
```

Turn the camera once a frame from `player.look`, so it stays smooth.

### Turn the camera with the mouse

`devices.capture(true)` hides the pointer and turns the camera without end, with the raw movement of the mouse. A browser does so at the player's next click. Escape gives the pointer back in a browser and arrives as your pause key. Show your menu whenever `devices.captured()` turns false, and call `devices.capture(false)` when you open one. `Mouse::drag` turns the camera without any of this while a button is held.

### Open a menu, drive a car

Actions can belong to a set. The set that was turned on last is asked first, and what it uses is hidden from the others:

```cpp
enum class Set { always, menu };
{Do::accept, "accept", Type::button, {Key::enter, Pad::south}, Set::menu},

player.enable(Set::menu, true); // Only the menu hears the player.
player.disable(Set::menu);
```

A button that is held while a menu opens or closes starts nothing on the other side.

### Combine controls

| Write | For |
|---|---|
| `chord(Key::leftControl, Key::s)` | Ctrl and S. S alone is not pressed |
| `pair(Key::q, Key::e)` | Down and up on an axis |
| `cross(Key::i, Key::j, Key::k, Key::l)` | Four keys as a stick. `wasd`, `arrows` and `dpad` are ready |
| `Mouse::wheel` | An axis. `player.change(Do::zoom)` counts its notches |
| `joystickButton(3)`, `joystickAxis(1)` | Wheels, flight sticks and gamepads without a known layout |

### Show the right button

`player.prompt(Do::jump).text` is "Space", "A" or "Cross", after what the player used last. A bumped mouse or a stick that drifts changes nothing. The text of `game.json` takes the names in braces: `"{jump} jump"`. For a picture of your own look at `prompt().binding` and `family`.

### Let gamepads shake

```cpp
player.rumble({.low = .8f, .high = .3f, .seconds = .2f});
```

It runs on the gamepad in use, as strong as `Settings::rumble` allows, and stops by itself. Effects at the same time combine, up to 32 of them. The weakest gives way.

### Set the feel

`player.settings()` holds dead zones, curves, speeds, inverted axes and the times of the table above. Change a copy and give it back with `player.settings(copy)`. Offer at least the camera speeds, both inversions and the strength of rumble. [Let players choose their controls](own-controls.md) too.

### Put a stick and buttons on a touchscreen

A finger that drags turns the camera, and a short one is `Touch::tap`: up to `Settings::touchTap` seconds and `Settings::touchMove` pixels. In a page, any element becomes a control by its name:

```html
<div data-input="Touch.stick"><div id="knob"></div></div>
<button data-input="Touch.button1">Jump</button>
```

It gets the class `down` while it is held, and a stick has `--x` and `--y` from -1 to 1 for its knob. `devices.contacts()` has every finger and pen for a game that draws its own.

### Play with several people

Make one `Actions` for each player and call `own(device)`. `devices.pressed()` is the device of the last press, to join with. A player without a device hears all of them.

### Bring your own events

A game with a window library or a test makes `Devices` without a window. Add devices with `connect`, send what happens with `post`, and call `advance(seconds)` in place of `poll`. [Recordings](input-recordings.md) do this for you.

## Cost

- **Processor.** 40 actions and a mouse with 8000 reports a second take under 0.01 ms a frame.
- **Delay.** None is added. `poll` hands over all that has happened until then.
- **Threads.** Two on Windows, asleep unless needed. None in the browser.
- **Download.** About 35 kB in the browser.

## Limits

| | Windows | Browser |
|---|---|---|
| Keyboard, mouse, wheel | Yes | Yes |
| Xbox gamepads, and those that act like one | Up to four | Yes |
| DualShock 4, DualSense, Switch Pro | Yes | Yes |
| Joy-Cons and others | Through Steam | Yes |
| Rumble | Yes | Chrome and Edge, and Safari on a Mac |
| Raw mouse movement | Yes | Yes. On Linux as the system moves the pointer |
| Hold the mouse | At once | At the next click. Not on iPhones, so offer a drag |
| Labels of the player's keyboard | Yes | Chrome and Edge. Others learn them from the keys pressed |

- **A page sees no gamepad** until the player presses a button on it.
- **Some keys belong to the system.** Browsers keep Ctrl+W, Ctrl+T and Ctrl+N, and Windows keeps its own key. With Ctrl, Alt or Cmd a key goes to the browser, unless one of your actions uses that one.
- **Typing.** This is no text field, but `devices.write(true)` makes `devices.typed()` return what the player writes, as their keyboard makes it. It opens no keyboard on a touchscreen. In a page, keys typed into a text field do not reach the game.
- **Not there yet.** Gyros, touchpads as pointers, lights, adaptive triggers and force feedback of wheels.
- **Tested so far** with real keys, mice and window messages, and with gamepads that a test pretends to have. The [test log](progress.md#play-with-gamepads-and-touch) says what nobody has tried.

## When it fails

A wrong list of actions throws at once and names the action. Nothing throws in play. A call that does not fit its action returns the value of a control at rest, is printed once and kept in `player.problems()`:

- **pressed() cannot read "move", which is a stick.** Call `stick`, or change its type.
- **pressed() cannot read action 12, which is not in the list of actions.** Add it to `actions.hpp`.
- **Input: Window::canvas "#view" matches no element.** It names another canvas.
- **Input: Devices has to be created on the thread that created Window::window.** Windows sends messages only there.
- **A gamepad does nothing in a page.** Press a button on it first. A page that shows yours in a frame can turn gamepads off.
- **A key does nothing.** A set above it may use it. `player.enabled(set)` tells.
- **One gamepad acts twice on Windows.** A remapping program adds a copy. Hide the original there, or set `Window::directPads` to false.

[Compiled example](../examples/starter/template/actions.hpp) · [How this was measured](progress.md#play-with-gamepads-and-touch) · [How it works](engineering/how-it-works.md#input)
