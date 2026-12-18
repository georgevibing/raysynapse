# Changelog

Notable changes to the RaySynapse developer preview are recorded here.

## [Unreleased](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.2...HEAD)

### Added

- Experimental [mesh contacts, event chains and lifetime curves](docs/fx-events.md), [ribbons](docs/trails.md), [managed GPU particle batches](docs/particle-batch.md) and [sampling helpers for scattering and refraction](docs/medium.md). Use [Particle Lab](examples/particle-lab/README.md) to edit and replay an emitter. The fire example has separate optics controls. Rebuild consumers of the extended particle structures.

### Changed

- **Breaking change on main for experimental effects.** [Emitter runtime v2](docs/fx-runtime.md) takes point or segment sources and a particle description. The previous fire preset and its cooling controls have left the SDK. [GPU particle configuration](docs/gpu-particles.md) accepts custom simulation and appearance. [Grid transport](docs/flow.md) replaces the old combustion-specific layout. Rebuild custom bindings and shaders together. [The Last Coal](examples/last-coal/README.md) owns the complete fire recipe. Released alpha archives are unchanged.

- The [repository](https://github.com/georgevibing/raysynapse) and [hosted demos and guides](https://georgevibing.github.io/raysynapse/) have new addresses. Existing alpha tags, downloads and checksums are unchanged. For an HTTPS checkout with the project as `origin`, run `git remote set-url origin https://github.com/georgevibing/raysynapse.git`.

## [0.1.0-alpha.2](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.2) · 2026-12-17

### Added

- [Many-light selection (L03)](docs/many-lights.md) for moving spotlights and layered transparency. Opt into separate coverage, tighter spotlight bounds and a second grid for lights near the camera plane.
- [CPU example](examples/light-selection/README.md) with a forced overflow check. Run `make lights`.

- Added three [WebGPU flights](examples/worlds/README.md) with a C++ camera, custom world shaders, guided routes and free flight.
- Added the [site and generated documentation](website/README.md), search, a captured reel and the hosted alpha model viewer. The original release files are unchanged.

### Changed

- Rebuild the C++ light producer, shaders and applications together. The packed light data changed. The new options default to off.
- Full tiles check all sources in order. The 512-light fallback still exceeds 16.67 ms on both tested GPU paths. Very dim contributions can round to zero.

[Compare with alpha 1](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.1...v0.1.0-alpha.2)

## [0.1.0-alpha.1](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.1) · 2026-12-17

### Added

- Portable C++23 render core (`engine::render`) covering scene assembly, perspective camera, frustum culling, draw queueing, indexed pass encoding, temporal jitter and history, photometry, light lists, shadow page scheduling, atmosphere and volume helpers and world coordinates and residency (`engine/world/`).
- Default-off modular engine libraries (`engine::assets`, `engine::device` for Windows Direct3D 12 and Emscripten WebGPU with Slang shaders, `engine::animation`, `engine::materials`, `engine::editor` and Windows-only `engine::upscale` with an SDK-free default and no bundled proprietary DLLs).
- Minimal CPU-only example in `examples/first-frame` printing `Opaque draws: 1` without a GPU.
- Standalone native D3D12 and Emscripten WebGPU model viewer in `examples/model-viewer` with a generated MIT hero scene (`example.pack`), local browser `.glb` packing up to 32 MiB, `low`/`standard`/`high` quality profiles, loopback server (`serve.mjs`) and Node tests.
- Developer preview root [`README.md`](README.md), [`Makefile`](Makefile), [`NOTICES.md`](NOTICES.md), [`CONTRIBUTING.md`](CONTRIBUTING.md), [`SECURITY.md`](SECURITY.md) and portable no-GPU CI ([`.github/workflows/ci.yml`](.github/workflows/ci.yml)) guarded to public repositories only.

### Known limitations

- Hardware runs are confirmed only on NVIDIA GeForce RTX 4090 (Windows Direct3D 12 and desktop Chromium WebGPU). Other GPUs, Linux and macOS GPU backends and mobile browsers are unqualified.
- Inline DXR 1.1 ray tracing is Windows-only and hardware-dependent. WebGPU runs the raster path only.
- Experimental lighting, filtering, live material map replacement, GPU visibility culling and Streamline options default to off and may change during alpha.
- No production readiness, cross-GPU stability or cross-backend visual parity is claimed.
