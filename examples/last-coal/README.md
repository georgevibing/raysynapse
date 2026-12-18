# The Last Coal

[Light the fire](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction) · [Watch the recording](https://georgevibing.github.io/raysynapse/media/last-coal.mp4) · [Read the scene code](scene.hpp)

A wood fire in a cast iron bowl. One simulation moves the hot gas, smoke, sparks and ash. The Windows and browser players share C++ scene code and Slang shaders. Build this experimental example from the source archive or main.

**Look along the grain.** Press **B** to switch between the two burns. In the new one the same pattern places gas vents and bright cracks. **L** adds light scattered from the surrounding smoke. **T** traces curved paths through the heated air. Restart with **R** after changing the burn for a comparison from the same initial conditions. The [original burn](https://georgevibing.github.io/raysynapse/last-coal/) remains available.

[Try scattering and heat distortion together](https://georgevibing.github.io/raysynapse/last-coal/?scatter&refraction). Compare the smoke above the left log and watch the background through the hot air. These are experimental options. On Windows rebuild and copy the whole player folder, including `compositeDefault.dxil` for the original view.

## Try a gust

1. Open the [live example](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction) in desktop Chromium with hardware WebGPU. Drag to orbit and scroll closer. With reduced motion enabled, press **Play**.
2. Press **M** or click **Sound off** for fire and music. Press again to drop the music, then again for silence. [Hear how the mix works](audio/README.md).
3. Choose **Gust**. The tips lean before the smoke clears. Move **Wind** left to push them back.
4. Zoom out and look down at the wet stone. Move around the bowl until you see the reflected flame. Open **Controls** to switch between **Detailed** and **Linear** flow. Changing flow restarts the burn.
5. Choose **Cut fuel**. Listen for the coals. Watch the flames vanish while smoke and hot particles continue to move.
6. Choose **Restart** to rewind the sound and restore the initial wind, fuel and camera. Reload to clear the whole session.

No settings are saved. If WebGPU is unavailable, the poster replaces the live controls. Choose **Watch recording** to see a Windows capture. The player retries a temporary shader or texture download failure once. Reload to try again. Choose **Live view** to return to the simulation. The recording has its own stereo mix and volume control.

| Action | Web | Windows |
| --- | --- | --- |
| Orbit and zoom | Drag and scroll | Drag and scroll |
| Push the flame sideways | Gust | G |
| Stop or restore the source | Cut fuel or Relight | F |
| Burn along grain | Controls or B | B |
| Switch smoke scattering | Controls or L | L |
| Switch heat refraction | Controls or T | T |
| Fire with music, fire only, sound off | Sound button or M | M |
| Pause or resume | Space | Space |
| Step one tick | Period | Period |
| Restart the burn | R | R |
| Free flight and return | Backtick | Backtick |
| Move in flight | WASD, E up, Q down, mouse to look | Same |
| Hide browser controls | H | Window has no overlay |

## Run from source

Use the [build guide](../../docs/build.md) and put [Slang 2026.24](https://github.com/shader-slang/slang/releases/tag/v2026.24) on PATH. The first build fetches GLM. The checkout includes [two scanned surfaces](surfaces/README.md). CMake copies their 5.33 MiB pack beside the player. If loading fails, rebuild and serve that folder with its `coal.bin` intact.

In a Visual Studio developer shell on Windows, run

~~~sh
make coal
out/coal-native/player/last-coal.exe --hearth --scatter --refraction
~~~

For WebGPU activate Emscripten 7.0.5 and run

~~~sh
make coal-serve
~~~

Open [localhost](http://127.0.0.1:8080/). Use `make coal-serve PORT=8082` if another application uses port 8080. Stop the server with Ctrl+C. If a browser tab has an older player, rebuild and reload it before comparing frames.

## Look closer

- Pause and zoom into the forked crack across the front log. Step through a flare. Only the recessed fibres glow. The changing gas above them lights the surrounding grain.
- Move the camera low and look across the paving. A film joins the wet stone to the deeper pools. Only the level water traces a ray through the fire.
- Cut fuel once the fire is burning. Watch the two joints under the top log. They cool at different rates. A final small flame can survive on one side while the other sends up smoke.

## Change the source

The [example](scene.hpp) owns the wood positions, seed, ignition and cooling schedule. Change `seed = 42` to `seed = 31` in `Shot` and rebuild. The jets should change. Restore 42 to recover the reference. On Windows, try `--wind 0.8` for a steady crosswind.

For your own effect, start with the renderer’s [CPU emitters](../../docs/fx-runtime.md), [GPU particle operations](../../docs/gpu-particles.md) or [grid solver](../../docs/flow.md). These are independent building blocks. The Last Coal uses the GPU path. It defines [emission and motion](motes.slang), [combustion](combustion.slang), [gas shading](pyro-render.slang), [lighting](fire-lights.slang) and [meshes](brazier.hpp) here in the example. Read the [walkthrough](../../docs/pyro.md) to trace a tick through to a draw.

## Save a matched frame

~~~sh
out/coal-native/player/last-coal.exe --capture reflection.png --take --ticks 310
out/coal-native/player/last-coal.exe --capture calm.png --ticks 100
out/coal-native/player/last-coal.exe --capture gust.png --ticks 130 --gust 105
out/coal-native/player/last-coal.exe --capture smoke.png --ticks 155 --cut 130
~~~

Each command starts from tick zero at 60 simulation ticks per second. Choose a new file name to preserve earlier captures. Use `--take` with ticks 1–720 to follow the recording, including the foreground reflection at tick 310. Use `--linear` for trilinear scalar sampling. `--mode 1` hides the fire and keeps the compute workload active. `--mode 4` also skips the compute work. [Compare both players](review/README.md) with the same inputs.

## Compare the optics

Pause after the smoke rises. Press **L** and orbit around the plume. Light from the sky and fuel now scatters towards you according to the view angle and smoke density. Press **T** and look down through the hot air at the paving. The shimmer follows the heat along each ray. Try one switch at a time, then both. Press the same keys to restore the usual smoke and shimmer without resetting the burn.

Launching without options starts the original burn with both optics off. Open the [live comparison](https://georgevibing.github.io/raysynapse/last-coal/?scatter&refraction) or add `--scatter` and `--refraction` to a Windows command. The switches only affect the normal view, mode 0.

~~~sh
out/coal-native/player/last-coal.exe --capture optics.png --ticks 150 --elevation .54 --scatter --refraction
~~~

Use the [lighting and refraction primitives](../../docs/medium.md) with your own field or [compare the two players](review/README.md#compare-optics).

## Compare particle costs

The default pool has 256 slots, with up to 42 active. Each step samples the simulated air velocity, updates ash and sparks, sorts by depth and draws visible instances indirectly. Use `--dense` or `?dense` to skip sorting and submit every slot.

To stress the pool, choose `--particles 1024` or `?particles=1024`. This replaces both the allocation and active limit. Try 0, 1, 1024 and 65536. The last setting can be slow on some devices. Remove the option to restore the normal fire. The [GPU guide](../../docs/gpu-particles.md) explains the storage layout.

## Record the camera move

Build the player first. Each command needs a new directory. The web command uses the same [Playwright setup](review/README.md) as the comparison tests.

~~~sh
node examples/last-coal/record.mjs native out/fire-native
node examples/last-coal/record.mjs web out/fire-web
~~~

Both commands replay the original twelve seconds of input. To reproduce the current website recording, use the [grain burn and motion commands](review/README.md#compare-the-wood-and-flame). The camera pulls back, the wind changes direction and the fuel cuts off. Each folder contains 360 numbered PNG files and the hashes of the player inputs. Play at 30 frames per second. The simulation runs at 60 ticks per second. Recording reads pixels back to the CPU and cannot measure performance.

## Current limits

The simulation occupies a local 0.8 × 1.6 × 0.8 metre grid. A strong crosswind can carry smoke beyond it. The wood is static. Exposed seams emit gas and the coals change brightness. The model approximates combustion and illumination. It cannot predict real temperatures, smoke exposure or fire spread. The [qualification log](../../docs/progress.md) distinguishes working examples from production-ready features.

See [how the brazier is built](construction.md) and [the research and acceptance plan](../../docs/last-coal-plan.md).
