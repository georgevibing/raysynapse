# Get started

RaySynapse is an open-source C++23 renderer for real-time 3D games. You write the game. It draws each frame, on Windows with Direct3D 12 and in the browser with WebGPU, from the same code and the same shaders.

| Meridian on Windows | Meridian in a browser |
|---|---|
| ![Windows player at the observatory](../../examples/meridian/windows.png) | ![Browser player at the observatory](../../examples/meridian/web.png) |

## Make a game

You need [Node.js 24](https://nodejs.org) and Git. For Windows add Visual Studio 2022 or newer with *Desktop development with C++*. For the browser add [the web tools](../../examples/starter/README.md#what-you-need) and desktop Chromium.

```sh
git clone https://github.com/georgevibing/raysynapse.git
cd raysynapse
./dev new ../my-game
cd ../my-game
./dev
```

In PowerShell use `./dev.cmd`. Add `--web` to the last command to play in the browser.

The new game has an animated character, sun shadows, text, input from keyboard, gamepad and touch, and live reload. The [starter guide](../../examples/starter/README.md) takes it from there.

## Choose your path

| You want to | Read |
|---|---|
| Make a new game | [Make a game](../../examples/starter/README.md) |
| Make a browser game in TypeScript | [Use it from TypeScript](../../docs/typescript.md) |
| Let an agent build it | [Build with an AI agent](../../docs/agents.md) |
| Add the renderer to your own engine | [Install with vcpkg or Conan](../../docs/distribution.md), then [choose a rendering path](../../docs/game-api.md) |
| See what it can draw | [All features](../../docs/features.md) and the [examples](../../docs/examples.md) |
| Check it suits your project | [Is it right for your game?](../../docs/fit.md) |
| Look up a function | [API reference](../../docs/api/index.md) |
