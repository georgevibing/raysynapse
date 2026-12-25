# Physics Yard

A yard to break. Walk a crash test dummy up the stairs, swim, drive a buggy through a wall, get knocked over and hold one key to undo it all. It uses everything in the physics module at once and runs on Windows and in the browser from the same [main.cpp](main.cpp).

[Play it in your browser](https://raysynapse.com/physics-yard/). Or build it:

```sh
./dev physics-yard          # Windows
./dev physics-yard --web    # Chromium, Edge or another browser with WebGPU
```

| Key | What happens |
|---|---|
| **W** **A** **S** **D** | Walk, swim or drive |
| **Shift** | Run |
| **Space** | Jump, or the handbrake |
| **Mouse** | Look and aim |
| **E** | Get into the buggy or out of it |
| **1** | Throw an iron ball |
| **2** | Set off a bomb where you look |
| **3** | Let go and fall. Again to get up |
| **Q** | Hold to go back in time, up to eight seconds |
| **4** | Show what the physics sees, and its cost |
| **5** | Show where the time of a frame goes |
| **6** | Show the next [layer of the picture](../../docs/picture-layers.md), such as colour or shadow maps |
| **F1** | Open the [console](../../docs/console.md). Try `speed 0.2`, `gravity 2`, `memory` or `help` |
| **P**, **N** | [Pause](../../docs/pause-and-inspect.md), and move on by one frame |
| **,** and **.** | [Look back](../../docs/look-back.md) at the shapes and values of the last frames |
| **I** | Say what is in the middle of the picture |
| **`** | Fly freely, and back |

## What to try

| Go here | You see | Guide |
|---|---|---|
| The stairs, the ramp and the lift | Even steps, no slide on the slope and a ride on what moves | [Walking](../../docs/walking.md) |
| The turning bar | A blow that is too hard. The dummy falls, lies still and gets up from its back or its front | [Falling](../../docs/ragdolls.md) |
| The buggy | An engine, gears and tyres that slide. A hard stop throws the driver out | [Vehicles](../../docs/vehicles.md) |
| The wall | A ball makes a hole. A car takes all of it | [Breaking](../../docs/breaking.md) |
| The glass | It falls to pieces where it is hit | [Breaking](../../docs/breaking.md) |
| The roof at the back | It stands on four pillars. One less costs a corner and two bring it down | [Breaking](../../docs/breaking.md) |
| The pond | Light crates float, heavy ones lie deep, and you can push them | [Floating](../../docs/floating.md) |
| Anywhere, with key 5 | What each step costs, and what holds the frame back | [Profiler](../../docs/profiler.md) |
| Anywhere, with key Q | Everything runs back, with what broke and who fell | [Going back](../../docs/physics-saves.md) |

## How it is made

[main.cpp](main.cpp) is the game: the player, the rules and the camera. [yard.hpp](yard.hpp) has the measures, the models and the cuts of what breaks. [dummy.mjs](dummy.mjs) makes the dummy with its nine movements during the build. No picture, scan or recording is needed.

Two parts are worth copying. `brace` lets a dummy go just before something fast arrives, so a car meets a body with a weight. `remember` and `goBack` keep thirty moments a second and load them in turn.

## Check it

`?smoke=900` plays the same scene each time. `window.game.snapshot()` has `game.physics` with the bodies, the joints, how many are awake and the time of a step.
