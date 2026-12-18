# RaySynapse

[![CI](https://github.com/georgevibing/raysynapse/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/georgevibing/raysynapse/actions/workflows/ci.yml)
[![Alpha 3](https://img.shields.io/badge/v0.1.0--alpha.3-preview-ff854e)](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.3)
[![License: MIT](https://img.shields.io/badge/license-MIT-39826e)](LICENSE)

**Build a tiny solar system. Give it a brass dial. Watch the light catch every tick.**

RaySynapse is a C++23 renderer for Windows and the web. Take the same meshes, materials and Slang shaders from Direct3D 12 to WebGPU. The CPU core needs only GLM.

[**Play with Pocket Cosmos**](https://georgevibing.github.io/raysynapse/viewer/?orrery) · [Drop in a GLB](https://georgevibing.github.io/raysynapse/viewer/) · [Read the guides](https://georgevibing.github.io/raysynapse/docs/) · [Download](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.3)

[![Pocket Cosmos, a blue marbled planet surrounded by brass orbits, an enamel sun and tiny moons. Rendered in RaySynapse.](examples/model-viewer/cosmos.png)](https://georgevibing.github.io/raysynapse/viewer/?orrery)

**Try it in desktop Chromium.** Drag to orbit. Press **Space** to sweep the light across the enamel. Scroll in to inspect the brasswork. Backtick lets you fly between the rings.

## Your first two shapes

A sphere makes the planet. A tilted torus gives it a ring. Pick two finishes and let the builder take care of the buffers and bounds.

```cpp
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <glm/ext/matrix_transform.hpp>

engine::render::Scene planet() {
    using namespace engine::render;
    MeshBuilder b;
    auto jade = b.material({.name = "Jade", .base = {.17f, .83f, .76f, 1}, .roughness = .24f});
    auto gold = b.material({.name = "Gold", .base = {1, .52f, .14f, 1}, .roughness = .28f, .metallic = .72f});
    auto tilt = glm::rotate(glm::mat4(1), -.35f, glm::vec3(0, 0, 1));
    auto orbit = glm::rotate(tilt, 1.83f, glm::vec3(1, 0, 0));
    b.mesh(sphere(.72f, 96, 48), jade);
    b.mesh(torus(1.13f, .025f, 128), gold, orbit);
    return b.finish();
}
```

[Run this function](examples/first-frame/planet.cpp) with a C++23 compiler, CMake 3.28+, Ninja, Node 24 and GNU Make. Use a developer shell on Windows.

```sh
git clone https://github.com/georgevibing/raysynapse.git
cd raysynapse
make example
```

The CPU check prints the draw counts. To **see your edits**, [build the viewer](docs/drawing.md#see-the-pixels). The [complete scene](examples/model-viewer/orrery.hpp) paints bands of colour on the globe, places the moons and stamps out the dial from one box. Try making the jade rougher or tipping the ring upright.

[Choose a shape](docs/primitives.md) · [Extrude a drawing](docs/paths.md) · [Use your own mesh](docs/meshes.md) · [Coming from Three.js](docs/drawing.md#coming-from-threejs) · [Add to CMake](docs/build.md#integrate-with-cmake)

## Where to next?

[![Heliopause, a solar gate rising above red dunes](website/media/share.jpg)](https://georgevibing.github.io/raysynapse/?world=heliopause)

| Try it | What to do |
|---|---|
| [Fly through three worlds](https://georgevibing.github.io/raysynapse/) | Freeze an eclipse or a breaching whale. Take the controls with backtick. The flights use custom WebGPU passes. [Watch the reel](https://georgevibing.github.io/raysynapse/media/raysynapse.mp4) on any screen. |
| [The Last Coal](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction) | Press **M** for sound. Kick up a gust, cut the fuel and listen to the fire die down. |
| [Particle Lab](https://georgevibing.github.io/raysynapse/particle-lab/) | Wire a moving surface to a burst, then save and replay the graph. |
| [Night Line](examples/night-line/README.md) | Build a railway hall in Blender and light a shot at the ticket counter. |

RaySynapse is in developer alpha. Check [tested hardware and limits](docs/build.md#qualification-and-limitations) before choosing a target.

[Changelog](CHANGELOG.md) · [Roadmap](docs/roadmap.md) · [Contribute](CONTRIBUTING.md) · [Report a bug](https://github.com/georgevibing/raysynapse/issues/new/choose) · [Security](SECURITY.md) · [Credits](NOTICES.md)
