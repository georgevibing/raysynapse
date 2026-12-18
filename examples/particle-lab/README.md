# Particle Lab

[Open the live editor](https://georgevibing.github.io/raysynapse/particle-lab/). It starts with a two-second preview. Everything runs locally. The controls and the glow material belong to this example. The underlying [particle API](../../docs/fx-runtime.md) starts empty.

## Make your first effect

1. Start with **Sparks**. Set **Wind** to −4 m/s. Watch the stream bend to the left. Set **Trail** to 0.4 seconds.
2. Pause. Drag the middle of the size graph up, or focus **Midpoint** and press the arrow keys. This changes the size halfway through life. Change the colour. Existing trails retain their recorded widths until replaced.
3. Set **Children** to 3. Turn **Mesh** off to trigger children at death instead of impact. Turn it back on and lower **Bounce**. Press **Restart**, then **Step** to advance one tick at a time.
4. Choose **Save JSON**. Choose **Reset all**, then **Import** and select that file. The same seed and settings reconstruct the preview. The file holds the recipe. It excludes camera, playback time and backend. Keep the same backend for comparisons.

Switch **Recipe** to **Rain** for a downward shower. On CPU it emits along four segments. The GPU uses a rectangular source. Increase **Fall**, shorten **Trail** and check the splashes. Changing recipes loads their defaults. Save your changes first.

**Drag** to orbit, scroll to zoom, or use the zoom buttons on touch screens. The crosshair restores the camera. Backtick toggles free flight. Move with WASD, E to rise and Q to descend. Move the mouse to look around. Space pauses or resumes when the preview has focus. Reduced motion starts paused.

## Use your own inputs

[lab.cpp](lab.cpp) compiles for native testing and WebAssembly. Copy the relevant calls into your host. Replace the source point, surface and appearance with your own inputs.

| Control | Renderer call | Units |
|---|---|---|
| Seed, rate and motion | [World::play](../../docs/fx-runtime.md) with a source and particle description | Particles/s, m/s, m/s² |
| Size and colour | [World::setCurve](../../docs/fx-events.md) | Normalized age, radius multiplier and linear RGBA |
| Mesh and bounce | [World::setCollider](../../docs/fx-events.md) | World-space triangles, restitution and friction |
| Children | [World::setChain](../../docs/fx-events.md) | Child count per qualifying contact or death |
| Trail | [Trail::push and build](../../docs/trails.md) | Metres and seconds |
| WebGPU | [createParticleBatch](../../docs/particle-batch.md) and [the lab shader](gpu.mjs) | One 60 Hz simulation, view-dependent sorting and an indirect draw |

Changing motion replays 120 fixed steps. Colour and scale update immediately. The CPU preview holds up to 4,096 live particles. Each parent keeps at most 36 trail points. **Hits** counts contacts, including resting touches. This example suppresses children below 0.35 m/s normal impact speed. If **dropped** appears, lower the rate or child count. The wire grid is a guide. Sprites and ribbons use additive blending without scene depth.

**WebGPU** switches to independent random slots and a flat floor. Rate approximates the expected births per second when all slots are vacant. The occupied fraction reduces that rate. The preview draws with the device's sorted indices. It disables mesh-specific controls, ribbons and secondary emission. Use **CPU · Wasm** for those features or if device setup fails. Neither path requires a remote service. Only open trusted JSON exported by this example. Imports reject unknown fields, invalid ranges, unsupported versions and files above 8 KiB before changing settings.

## Run locally

Use the [site build tools](../../website/README.md#develop-locally). Run from the repository root.

```sh
make lab-test
make particle-lab PORT=8080
```

Open [localhost](http://127.0.0.1:8080/). Use Ctrl+C to stop the server. With Playwright and its Chromium channel installed, set `VIEWER_PLAYWRIGHT` to the absolute Playwright module directory if needed. From a second terminal run the editor checks. Use fresh output names.

```sh
node examples/particle-lab/review.mjs http://127.0.0.1:8080/ out/lab-review
node examples/particle-lab/review.mjs http://127.0.0.1:8080/ out/lab-hardware --gpu
```

The first run forces CPU fallback and checks mobile layout, playback, keyboard editing, recipe rejection and exact recovery. The second requires an RTX 4090 and captures the managed GPU draw. See [the qualification log](../../docs/progress.md#particle-lab) for limits.
