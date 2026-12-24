# Fires

A log fire, a yard with five burning drums and a car that burns its tyres. All of it is [live fire and smoke](../../docs/volumes.md) of the stock pipeline: no shader and no pass of its own. Copy what you need from [places.hpp](places.hpp).

## Play it

```sh
./dev fires          # Windows, D3D12
./dev fires --web    # Browser, WebGPU
```

| Key | What it does |
| --- | --- |
| **1**, **2**, **3** | Logs, the yard, the tyres |
| **Space** | Shut the fuel, or let it in again |
| **E** | A gust |
| **Q** | Wind on and off |
| **C** | Hold the gas still |
| **A**, **D** | Go round the fire |
| Backtick | Fly freely. Press it again to go back |

The line at the top names the technique that draws, the cells and the memory. Choose Low on the quality menu to see the reduced version.

## What to copy

- **Logs** in `places::logs`: three cylinders whose bark feeds the flame through a pattern of cracks, two slits of gas between them, one lamp and some sparks. The bowl and the logs are the mesh of [The Last Coal](../last-coal/README.md), drawn with stock materials.
- **Drums** in `places::yard`: five volumes at once. Their boxes are wide to leave room for the smoke in the wind, so `scale` gives the size of the fire. A wall of the drum stops the gas. The ball is a mover.
- **Tyres** in `places::tyres`: dark, heavy smoke that hangs behind a car that slides past. `fade` is close to zero, the albedo is low and the red tail lamps light it.

`places::Fires` keeps the lists of a frame in one place, because `setVolumes` only looks at them during the call.

## Check it

```sh
node examples/fires/check.mjs out/fires/player out/fires-frames
node examples/fires/check.mjs --web out/fires-web/player out/fires-frames
```

Each view plays four seconds, saves its last frame and compares what the pipeline reports with what it should: the technique, the volumes in the list and in sight, no step while paused, and a mistake that is refused while the last good fire goes on. `--web` needs Playwright. Set `PLAYWRIGHT_PATH` when it is installed elsewhere.

`node examples/fires/cost.mjs <player folder> logs,off logs yard,off yard` prints the time on the graphics card. Build the Windows player with `-DFIRES_COST=ON` first. The browser needs no other build.
