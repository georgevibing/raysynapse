# Get started

RaySynapse is an MIT-licensed C++23 renderer for real-time games. You own the game loop and ship the same scene, code and Slang shaders to Windows Direct3D 12 and browser WebGPU. The starter includes an animated character, input, lighting and live saves.

| Meridian · Direct3D 12 | Meridian · WebGPU |
|---|---|
| ![Windows player at the observatory](../../examples/meridian/windows.png) | ![Browser player at the observatory](../../examples/meridian/web.png) |

From a current checkout with Node 24 and the platform tools installed, run these three commands. In PowerShell use `./dev.cmd`. For the browser, add `--web` to the last command.

```sh
./dev new ../my-game
cd ../my-game
./dev
```

[Install the C++ library](../../docs/distribution.md) · [Make a game](../../examples/starter/README.md) · [Feature matrix](../../docs/features.md) · [Is it right for you?](../../docs/fit.md) · [Use an AI agent](../../docs/agents.md)
