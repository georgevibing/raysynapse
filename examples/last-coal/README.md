# The Last Coal

This example uses experimental custom passes. [Meridian](../meridian/README.md) takes you through a level built on the stock path.

[Light the fire](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction&water&shore) · [Watch the recording](https://georgevibing.github.io/raysynapse/media/last-coal.mp4) · [Read the scene code](scene.hpp)

A wood fire in a cast iron bowl. One simulation moves the hot gas, smoke, sparks and ash. The Windows and browser players share C++ scene code and Slang shaders. Build this experimental example from the source archive or main.

**Start at the water.** Pause with Space and tap **P** to compare the original puddles with [the reflected view](water.slang). Watch the slots in the bowl, the stones beneath the surface and the ripples moving across the flame. Scroll closer to follow the flame up to the wood or press **C** to switch views. Resume, press **Gust** and watch both flames bend. **M** starts the sound.

**Look along the grain.** Press **B** to switch between the two burns. In the new one the same pattern places gas vents and bright cracks. **L** adds light scattered from the surrounding smoke. **T** traces curved paths through the heated air. Restart with **R** after changing the burn for a comparison from the same initial conditions. The [original burn](https://georgevibing.github.io/raysynapse/last-coal/) remains available.

[Try scattering and heat distortion together](https://georgevibing.github.io/raysynapse/last-coal/?scatter&refraction). Compare the smoke above the left log and watch the background through the hot air. These are experimental options. On Windows rebuild and copy the whole player folder, including `compositeDefault.dxil` for the original view.

## Try a gust

1. Open the [live example](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction&water&shore) in desktop Chromium with hardware WebGPU. Drag to orbit and scroll closer. With reduced motion enabled, press **Play**.
2. Press **M** or click **Sound off** for fire and music. Press again to drop the music, then again for silence. [Hear how the mix works](audio/README.md).
3. Choose **Gust**. The tips lean before the smoke clears. Move **Wind** left to push them back.
4. Zoom out and look down at the wet stone. Move around the bowl until you see the reflected flame. Open **Controls** to switch between **Detailed** and **Linear** flow. Changing flow restarts the burn.
5. Choose **Cut fuel**. Listen for the coals. Watch the flames vanish while smoke and hot particles continue to move.
6. Choose **Restart** to rewind the sound and restore the initial wind, fuel and camera. Reload to clear the whole session.

No settings are saved. If WebGPU is unavailable, the poster replaces the live controls. Choose **Watch recording** to see a Windows capture. The player retries a temporary shader or texture download failure once. Reload to try again. Choose **Live view** to return to the simulation. The recording has its own stereo mix and volume control.

| Action | Web | Windows |
| --- | --- | --- |
| Frame the wood or the water | Controls or C | C |
| Orbit and zoom | Drag and scroll | Drag and scroll |
| Push the flame sideways | Gust | G |
| Stop or restore the source | Cut fuel or Relight | F |
| Burn along grain | Controls or B | B |
| Switch smoke scattering | Controls or L | L |
| Switch water reflections | Controls or P | P |
| Switch heat refraction | Controls or T | T |
| Fire with music, fire only, sound off | Sound button or M | M |
| Pause or resume | Space | Space |
| Step one tick | Period | Period |
| Restart the burn | R | R |
| Free flight and return | Backtick | Backtick |
| Move in flight | WASD, E up, Q down, mouse to look | Same |
| Hide browser controls | H | Window has no overlay |

## Record the film

The [18-second recording](https://georgevibing.github.io/raysynapse/media/last-coal.mp4) comes from the same Windows player. Use the build below. Choose a new directory for the frames and another for [the stereo mix](audio/README.md).

~~~sh
out/coal-native/player/last-coal.exe --sequence out/fire-4k --film --uhd
python examples/last-coal/audio/film.py out/fire-mix
ffmpeg -framerate 30 -start_number 1 -i out/fire-4k/coal-%d.png -i out/fire-mix/mix.m4a -vf "scale=1920:1080:flags=lanczos:out_color_matrix=bt709:out_range=tv,format=yuv420p,fade=t=out:st=17.4:d=0.5667" -c:v libx264 -crf 15 -maxrate 18M -bufsize 12M -profile:v high -level:v 4.1 -g 60 -colorspace bt709 -color_trc bt709 -color_primaries bt709 -c:a copy -movflags +faststart out/fire.mp4
python examples/last-coal/audio/film.py --check out/fire.mp4
~~~

The player warms up for 120 ticks, then writes 540 images, one every two ticks. Omit `--uhd` for 1672 × 941 review frames. For a single frame use `--capture water.png --film --ticks 60`. Pick an even tick from 2 to 1080. The output shows the simulation at a fixed time. Encoding speed says nothing about live frame rate.

## Run from source

Use the [build guide](../../docs/build.md) and put [Slang 2026.24](https://github.com/shader-slang/slang/releases/tag/v2026.24) on PATH. The first build fetches GLM. The checkout includes [two scanned surfaces](surfaces/README.md). CMake copies their 5.33 MiB pack beside the player. If loading fails, rebuild and serve that folder with its `coal.bin` intact.

In a Visual Studio developer shell on Windows, run

~~~sh
make coal
out/coal-native/player/last-coal.exe --hearth --scatter --refraction --water --shore
~~~

For WebGPU activate Emscripten 7.0.5 and run

~~~sh
make coal-serve
~~~

Open [localhost](http://127.0.0.1:8080/). Use `make coal-serve PORT=8082` if another application uses port 8080. Stop the server with Ctrl+C. If a browser tab has an older player, rebuild and reload it before comparing frames.

## Look closer

- Pause and zoom into the forked crack across the front log. Step through a flare. Only the recessed fibres glow. The changing gas above them lights the surrounding grain.
- Add `--shore` for the low camera and `--water` for reflected geometry. The browser accepts `?water&shore`. Press **P** again if the extra surface pass is too costly. The original shallow-water approximation remains available without the switch.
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

See [how the brazier is built](construction.md) and [the research and acceptance plan](../../docs/engineering/last-coal-plan.md).
