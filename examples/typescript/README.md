# TypeScript example

The robot walks around a yard with crates and a lamp, in about 80 lines of [main.ts](main.ts). The game uses the `raysynapse` package and nothing else. [controls.ts](controls.ts) holds the keyboard and the flying camera. Read [the guide](../../docs/typescript.md) for the package itself.

## Play it

```sh
make setup          # Once
./dev typescript    # Any browser with WebGPU
```

You need [Emscripten, Slang, CMake and Ninja](../../docs/build.md), because this builds the package from the checkout first.

| Key | What happens |
|---|---|
| **W** **A** **S** **D** | Walk |
| **Space** | Leave a blue copy behind. The oldest of eight goes |
| Click | Light up a robot or a crate |
| **F** | Fog on and off |
| **1** **2** **3** | Low, medium and high quality |
| **`** | Fly the camera: drag to look, WASD to move, Q and E for down and up. Press it again to return |

## Start your own

Copy `index.html`, `main.ts` and `controls.ts` into a new [Vite](https://vite.dev/guide/) project with `raysynapse` installed, and put a `robot.glb` in `public/`. The robot of this example is in [the starter](../starter/template/models/).

## What to expect

- The first frame shows the robot, its shadow and the crates. Fog appears a moment after the first **F**, because its shaders download then.
- In a browser without WebGPU the page says what to do and stops before the renderer downloads.
- If the graphics device is lost, the page asks you to reload.
