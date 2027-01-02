# TypeScript example

The robot walks around a yard with a lamp, shoves crates and throws balls at them, and its motor hums, in about 150 lines of [main.ts](main.ts). The game uses the `raysynapse` package and nothing else. [controls.ts](controls.ts) lists what the player can do and holds the flying camera. It plays with a keyboard and mouse or a gamepad. On a touchscreen you can walk and look around. Read [the guide](../../docs/typescript.md) for the package itself.

## Play it

```sh
make setup          # Once
./dev typescript    # Any browser with WebGPU
```

You need [Emscripten, Slang, CMake and Ninja](../../docs/build.md), because this builds the package from the checkout first.

| Key | Gamepad | What happens |
|---|---|---|
| **W** **A** **S** **D** | Left stick | Walk. Forward is where the camera looks |
| Drag | Right stick | Look around the robot. The camera turns behind it again as it walks |
| **E** | Top button | Hold it to glide to the face, with a soft background |
| **Space** | Bottom button | Leave a blue copy behind. The oldest of eight goes |
| **T** | Right shoulder button | Throw a ball. The oldest of twelve goes |
| Click | | Light up a robot or a crate |
| **F** | Left button | Fog on and off |
| **1** **2** **3** | | Low, medium and high quality |
| **`** | View or Create | Fly the camera: look and move as before, Q and E or the triggers for down and up. Press it again to return |

On a touchscreen, a finger on the left half walks, and the stick moves to it. A drag on the right half looks around. The other actions need keys or a gamepad.

## Start your own

Copy `index.html`, `main.ts` and `controls.ts` into a new [Vite](https://vite.dev/guide/) project with `raysynapse` installed, and put `robot.glb` and `sounds/` in `public/`. The [robot](../starter/template/models/) and the [sounds](../starter/template/sounds/) of this example are in the starter.

## What to expect

- The first frame shows the robot, its shadow and the crates. Fog appears a moment after the first **F**, because its shaders download then.
- In a browser without WebGPU the page says what to do and stops before the renderer downloads.
- The robot stops at a crate, or shoves it along. The stack at the back falls over when a ball hits it.
- The motor follows the robot, a copy, a click and a hard knock have a sound where they happen, and all of it starts with the first click or key.
- If the graphics device is lost, the page asks you to reload.
