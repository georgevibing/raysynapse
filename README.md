# RaySynapse

[![CI](https://github.com/georgevibing/raysynapse/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/georgevibing/raysynapse/actions/workflows/ci.yml)
[![Alpha 2](https://img.shields.io/badge/v0.1.0--alpha.2-preview-ff854e)](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.2)
[![License: MIT](https://img.shields.io/badge/license-MIT-39826e)](LICENSE)

**One C++23 renderer for Windows and the web.** Share scene data and Slang shaders across Direct3D 12 and WebGPU. The core needs only GLM. Bring your own models, materials and [particle effects](docs/fx-runtime.md).

[**Fly through three worlds**](https://georgevibing.github.io/raysynapse/) · [Open the model viewer](https://georgevibing.github.io/raysynapse/viewer/) · [Read the docs](https://georgevibing.github.io/raysynapse/docs/) · [Download the alpha](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.2)

[![Heliopause — an enormous solar gate rising from red dunes in a live RaySynapse WebGPU scene](website/media/share.jpg)](https://georgevibing.github.io/raysynapse/?world=heliopause)

**Take the controls.** Click the diamond on the timeline to freeze an eclipse, a rising orrery or a whale mid-leap. Press backtick to leave the guided flight. Fly with WASD and look around with the mouse. The worlds use custom WGSL passes. [Watch the 30-second reel](https://georgevibing.github.io/raysynapse/media/raysynapse.mp4) without WebGPU.

**[Play with fire.](https://georgevibing.github.io/raysynapse/last-coal/)** Press **M** for sound. Push a gust through the flames, cut the fuel and listen to the coals. [Build the example](examples/last-coal/README.md) from main.

**[Open Particle Lab.](https://georgevibing.github.io/raysynapse/particle-lab/)** Shape a ribbon, change the wind and spawn particles on impact. [Save and replay](examples/particle-lab/README.md) your settings.

**Bring a model.** Drop a GLB into the viewer and press Space to sweep light across it. Your model stays on your device.

Try the [Night Line tutorial](examples/night-line/README.md) to build a Blender scene, light it and compare Studio with the standard viewer. Requires a source build.

## Build your first frame

With a C++23 compiler, CMake 3.28+, Ninja, Node 24 and GNU Make, run

```sh
git clone https://github.com/georgevibing/raysynapse.git
cd raysynapse
make example
```

Expect `Opaque draws: 1`. [Build without Make](docs/build.md#run-the-portable-no-gpu-check) or [add RaySynapse to your app](docs/build.md#integrate-with-cmake).

**New in alpha 2** · Run `make lights` to see how 64 lights become two candidates for one pixel. [Many-light rendering](docs/many-lights.md) is experimental. APIs and asset formats may change.

[Roadmap](docs/roadmap.md) · [Changelog](CHANGELOG.md) · [Contribute](CONTRIBUTING.md) · [Report a bug](https://github.com/georgevibing/raysynapse/issues/new/choose) · [Security](SECURITY.md) · [Credits](NOTICES.md)
