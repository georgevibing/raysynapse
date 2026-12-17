# RaySynapse

[![CI](https://github.com/georgevibing/raysynapse-renderer/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/georgevibing/raysynapse-renderer/actions/workflows/ci.yml)
[![Alpha 2](https://img.shields.io/badge/v0.1.0--alpha.2-preview-ff854e)](https://github.com/georgevibing/raysynapse-renderer/releases/tag/v0.1.0-alpha.2)
[![License: MIT](https://img.shields.io/badge/license-MIT-39826e)](LICENSE)

**One C++23 renderer for Windows and the web.** Share scene data and Slang shaders across Direct3D 12 and WebGPU. The core needs only GLM.

[**Fly through three worlds**](https://georgevibing.github.io/raysynapse-renderer/) · [Open the model viewer](https://georgevibing.github.io/raysynapse-renderer/viewer/) · [Read the docs](https://georgevibing.github.io/raysynapse-renderer/docs/) · [Download the alpha](https://github.com/georgevibing/raysynapse-renderer/releases/tag/v0.1.0-alpha.2)

[![Heliopause — an enormous solar gate rising from red dunes in a live RaySynapse WebGPU scene](website/media/share.jpg)](https://georgevibing.github.io/raysynapse-renderer/?world=heliopause)

**Take the controls.** Press backtick to leave the guided flight. Fly with WASD and look around with the mouse. The worlds use custom WGSL passes. [Watch the 24-second reel](https://georgevibing.github.io/raysynapse-renderer/media/raysynapse.mp4) without WebGPU.

**Bring a model.** Drop a GLB into the viewer and press Space to sweep light across it. Your model stays on your device.

## Build your first frame

With a C++23 compiler, CMake 3.28+, Ninja, Node 24 and GNU Make, run

```sh
git clone https://github.com/georgevibing/raysynapse-renderer.git
cd raysynapse-renderer
make example
```

Expect `Opaque draws: 1`. [Build without Make](docs/build.md#run-the-portable-no-gpu-check) or [add RaySynapse to your app](docs/build.md#integrate-with-cmake).

**New in alpha 2** · Run `make lights` to see how 64 lights become two candidates for one pixel. [Many-light rendering](docs/many-lights.md) is experimental. APIs and asset formats may change.

[Changelog](CHANGELOG.md) · [Contribute](CONTRIBUTING.md) · [Report a bug](https://github.com/georgevibing/raysynapse-renderer/issues/new/choose) · [Security](SECURITY.md) · [Credits](NOTICES.md)
