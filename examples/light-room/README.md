# Light room

Compare [diffuse lighting](../../docs/indirect-light.md) on the same level in Windows D3D12 and browser WebGPU. The ceiling panel is the only source. The floor, blocks and sphere all use the same white material. Look for red and green reflections on them and for darkening where they touch.

For a large, sunlit interior, run the separate [Sponza GI benchmark](../sponza-gi/README.md) with Intel’s colored curtains.

## Run

Use a source checkout containing this example. Releases before alpha 5 predate the grid shaders. Follow the [starter prerequisites](../starter/README.md#what-you-need). From the renderer root, choose an empty folder outside the checkout and run

```sh
node examples/light-room/create.mjs ../light-room
cd ../light-room
./dev
```

On Windows PowerShell use `./dev.cmd`. Stop with Ctrl+C, then run `./dev --web` and open the printed address in Chrome or Edge. The starter checks for WebGPU before downloading the room. If the check fails, follow the instructions on the page or run the Windows build. The [level](room.glb) is included, so playing needs no Blender installation.

| Control | Result |
| --- | --- |
| **1** | Turn off diffuse lighting. The emitter remains visible from the front. Away from the panel the picture goes dark. |
| **2** | Use shared visibility. Both players trace the room geometry in compute. |
| **3** | Request automatic selection. Both players currently choose shared. |
| **Space** | Slide the short block and watch its shadow. Press again to reverse. |
| **4** | Move the light towards the green wall and back. |
| **5** | Show or hide the starter character walking through the door. It is absent from the reference images. |
| **6** | Request enhanced visibility. Windows can use DXR 1.1. On WebGPU or if DXR cannot run, this selects shared. Press again for probes, and a third time for probes with [traced contact shadows](../../docs/ambient-occlusion.md#contact-shadows-for-probes). |
| **Left Shift + 6** | Compare probe tracing. The first press requests hardware tracing on Windows. The next requests software. If probes are already on, contact shadows keep their setting. |
| **Enter** | Switch bloom off or back on. Exposure stays fixed. |
| **C** | Cycle through front, floor strip, doorway and behind the tall block. The doorway view looks back from the unlit room. |
| **Backtick** | Fly from the current view with WASD, Q/E and drag. Press again to return. |

On Windows F5 chooses Auto and F6–F8 choose Low, Medium and High. Use the quality menu in the browser. Changing tiers selects reduced shared lighting at Low, shared at Medium or automatic at High. Medium also draws the picture at 67% of each side and Low at 50%, because the room has no temporal scale. Use the number keys to compare techniques at the same resolution. These settings belong to [this game](main.cpp).

In a fixed view, flick the browser stick right to change camera, left to move the light, up to toggle the character or down to switch between off and the current quality. Tap Space to move the block. The front view widens in portrait. Use 16:9 for the reference framing.

## Compare

In the generated game run these separately. [shots.json](shots.json) disables bloom, takes each camera with the light off, shared, automatic and enhanced, then checks the moving objects and return from free flight.

```sh
./dev shot --windows --input shots.json --out out/shots/windows --json
./dev shot --web --input shots.json --out out/shots/web --json
```

Each PNG has a matching JSON file. Compare `front-shared`, `front-forced` and `front-restored` on each player. Compare `front-enhanced` to `front-shared` on WebGPU to check the fallback. On Windows check which path ran before comparing the two frames.

Read `game.requested` and `game.diffuseLight` together. The latter reports `off`, `surface`, `rayTraced`, `probes` or `hardwareProbes` after the draw. `game.diffuseLimited` flags reduced coverage or detail, including approximations for deformed geometry. The other fields give slide positions from 0 to 1, bloom, character visibility and draw slots. In the live browser read `(await window.game.snapshot()).game`.

Compare the shadow under the sphere and the step across the sill as the lamp moves. The extra contact calculation applies to small scenes with a single area source and simple blockers. Adding the walking character can change how contact is estimated. See [coverage and lighting limits](../../docs/indirect-light.md#limits).

Use the [Cycles references](reference/README.md) to judge the result. The game uses a bounded approximation and its own display transform. The [kit](../kit-check/README.md) measures linear light on matching synthetic geometry. See the [limits and test plan](../../docs/engineering/indirect-light-plan.md) before relying on this experimental setting in another level.

### Compare probe tracing

Press **Left Shift + 6** to enter the experiment. Both sides trace the original sphere so the comparison keeps the same geometry. Ordinary probes can use a simpler sphere. Press **6** alone to resume the usual cycle or **3** to return to automatic lighting.

Run the [two-shot replay](probes.json) from the generated game at 640 × 360, High.

```sh
./dev shot --windows --input probes.json --out out/probes/windows --json
./dev shot --web --input probes.json --out out/probes/web --json
```

In both reports expect `game.comparingProbes` to be true and `game.requested` to be `probes`. The first asks for `game.probeTracing` of `preferHardware`. Only `game.diffuseLight` of `hardwareProbes` confirms DXR for the probe field. WebGPU, unsupported Windows devices and scenes that cannot use the hardware hierarchy report `probes` and keep software tracing. The second asks for `software` and should always report `probes`. Judge the lighting after it settles. Switching modes can take extra time and memory on Windows.

## Edit

Open [room.blend](room.blend) in Blender 5.1. Export to `levels/room.glb` using the [level settings](../../docs/levels.md#export-settings). Keep the four cameras and the `delta` custom properties on `Short` and `Panel`. Keep the starter player in `game.json` for the walking test. If the importer rejects an edit or a control stops working, restore the supplied GLB and the original player settings.

To verify the original level and input script after installing the repository packages, run `node --test examples/light-room/room.test.mjs` from the renderer root.
