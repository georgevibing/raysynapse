# Particle Lab

[Open the live editor](https://georgevibing.github.io/raysynapse/particle-lab/). It starts with a two-second preview. Everything runs locally. The controls and the glow material belong to this example. The underlying [particle API](../../docs/fx-runtime.md) starts empty.

## Make your first effect

1. Start with **Sparks**. Set **Wind** to −4 m/s. Watch the stream bend to the left. Set **Trail** to 0.4 seconds.
2. Pause. Drag the middle of the size graph up, or focus **Midpoint** and press the arrow keys. This changes the size halfway through life. Change the colour. Existing trails retain their recorded widths until replaced.
3. Set **Children** to 3. Turn **Mesh** off to trigger children at death instead of impact. Turn it back on and lower **Bounce**. Press **Restart**, then **Step** to advance one tick at a time.
4. Choose **Save JSON**. Choose **Reset all**, then **Import** and select that file. The same seed and settings reconstruct the preview. The file holds the graph and its node positions. It excludes camera, playback time and backend. Keep the same backend for comparisons.

Switch **Recipe** to **Rain** for a downward shower. On CPU it emits along four segments. The GPU uses a rectangular source. Increase **Fall**, shorten **Trail** and check the splashes. Changing recipes loads their defaults. Save your changes first.

**Drag** to orbit, scroll to zoom, or use the zoom buttons on touch screens. The crosshair restores the camera. Backtick toggles free flight. Move with WASD, E to rise and Q to descend. Move the mouse to look around. Space pauses or resumes when the preview has focus. Reduced motion starts paused.

## Add a second burst

1. Open **Graph** on **Sparks**. Choose **Add node → Burst**. Set **Trigger** to **death**, **Children** to 2 and **Lifetime** to 0.6 s.
2. Select the pink socket on the right of the new node, then **Next** on the first Burst. A spark hits the mesh and spawns two particles. Each of those releases two more sparks at death. Select **×** beside **Next** to see the difference.
3. Choose **Undo** to reconnect. Select **Mesh** and raise **Travel** to 0.8 m. The wireframe moves with the surface. Watch the change in contacts as the surface drops and rises. Use **CPU · Wasm** for this step.
4. Save the graph. Close **Graph** to return to the quick controls. **Children** edits the first connected Burst. Leave **Trigger** on **auto** if you want to switch between impact and death with **Mesh**.

Select any node title for its controls. Use **Duplicate** to try another setting. Connect the copy to the same input to replace the original. Only branches connected to **Output** affect the preview. If the preview goes blank, check **Emitter → Source** on **Simulate** and **Simulate → Particles** on **Output**. Check **Rate** too.

Drag between matching sockets or use Tab and Enter on the output and then its input. Escape cancels. Drag a title or move it with arrow keys. **Arrange** separates overlapping nodes and **Fit** shows the whole graph. Select **1:1** to edit at full size. The arrow buttons undo and redo edits.

## Use your own inputs

[lab.cpp](lab.cpp) compiles for native testing and WebAssembly. Copy the relevant calls into your host. Replace the source point, surface and appearance with your own inputs.

| Control | Renderer call | Units |
|---|---|---|
| Seed, rate and motion | [World::play](../../docs/fx-runtime.md) with a source and particle description | Particles/s, m/s, m/s² |
| Size and colour | [World::setCurve](../../docs/fx-events.md) | Normalized age, radius multiplier and linear RGBA |
| Mesh, travel and bounce | [World::setCollider and setMovingCollider](../../docs/fx-events.md) | World-space triangles at both ends of a tick, restitution and friction |
| Burst | [World::setChain](../../docs/fx-events.md) | Child count, launch speed scale and maximum lifetime per generation |
| Trail | [Trail::push and build](../../docs/trails.md) | Metres and seconds |
| WebGPU | [createParticleBatch](../../docs/particle-batch.md) and [the lab shader](gpu.mjs) | One 60 Hz simulation, view-dependent sorting and an indirect draw |

Changing motion replays 120 fixed steps. Colour and scale update immediately. The CPU preview holds up to 4,096 live particles. Each parent keeps at most 36 trail points. **Hits** counts contacts, including resting touches. This example suppresses children below 0.35 m/s normal impact speed. If **dropped** appears, lower the rate or child count. The wire grid is a guide. Sprites and ribbons use additive blending without scene depth.

**WebGPU** supports static triangles and burst chains. It reserves slots per family, up to 64 including the primary particle. Rate approximates births per second when all primary slots are vacant. Occupied slots reduce it. The preview draws with the device's sorted indices and omits ribbons. A moving mesh, oversized family or unavailable adapter returns you to CPU mode. Preview backends use different random sequences, lifetime distributions and source sampling.

## Read the graph in code

The [graph module](graph.mjs) is part of this example. It compiles the connected nodes to the same inputs used by the quick controls. From the repository root try this in Node.

```js
import {compile, connect, fromPreset} from "./examples/particle-lab/graph.mjs";
const sparks = fromPreset();
const noMesh = connect(sparks, null, 5, "mesh");
console.log(compile(noMesh).settings.chain[0].trigger); // death
```

**Save JSON** writes version 2. Each node has a stable integer ID, a kind, its canvas position, values and links from its named inputs to upstream IDs. The editor accepts one output, up to 32 nodes and up to eight burst generations. A zero child count stops that chain. Files over 32 KiB, unknown fields, mismatched ports, missing providers, loops and invalid values are rejected before playback changes. **Import** also upgrades a version 1 recipe to a connected graph. Keep the original file if you still need version 1.

## Run locally

Use the [site build tools](../../website/README.md#develop-locally). Run from the repository root.

```sh
node --test examples/particle-lab/graph.test.mjs
make lab-test
make particle-lab PORT=8080
```

Open [localhost](http://127.0.0.1:8080/). Use Ctrl+C to stop the server. With Playwright and its Chromium channel installed, set `VIEWER_PLAYWRIGHT` to the absolute Playwright module directory if needed. From a second terminal run the editor checks. Use fresh output names.

```sh
node examples/particle-lab/review.mjs http://127.0.0.1:8080/ out/lab-review
node examples/particle-lab/review.mjs http://127.0.0.1:8080/ out/lab-hardware --gpu
```

The first run forces CPU fallback and checks mobile layout, playback, rewiring by keyboard and drag, moving contacts, a second burst, invalid graphs and exact recovery. The second requires an RTX 4090 and captures the managed GPU draw before testing the switch back to CPU. See [the qualification log](../../docs/progress.md#particle-lab) for limits.

## Design references

The editor keeps source, motion and rendering separate as in Krajcevski and Reppy’s [declarative particle API](https://people.cs.uchicago.edu/~jhr/papers/2011/padl-particles.pdf). The [STEPS dataflow study](https://tinlizzie.org/VPRIPapers/tr2007008_steps.pdf#page=26) informed the live preview and visible links between values. [Unity VFX Graph](https://docs.unity3d.com/Packages/com.unity.visualeffectgraph@17.0/manual/GraphLogicAndPhilosophy.html) informed the typed sockets. [Niagara events](https://dev.epicgames.com/documentation/en-us/unreal-engine/events-and-event-handlers-in-niagara-effects-for-unreal-engine) informed the separate impact and death choices. Particle Lab compiles one active simulation and a bounded chain of events.
