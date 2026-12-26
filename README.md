<h1 align="center">RaySynapse</h1>

<p align="center">
  <b>A C++23 renderer for real-time 3D games.</b><br>
  Write the game once. Ship it as a Windows Direct3D 12 executable and as a WebGPU page anyone can open.
</p>

<p align="center">
  <a href="https://github.com/georgevibing/raysynapse/actions/workflows/ci.yml"><img src="https://github.com/georgevibing/raysynapse/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI status"></a>
  <a href="https://github.com/georgevibing/raysynapse/releases"><img src="https://img.shields.io/github/v/release/georgevibing/raysynapse?include_prereleases&label=release&color=ff854e" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-39826e" alt="MIT licence"></a>
  <img src="https://img.shields.io/badge/C%2B%2B-23-00599c?logo=cplusplus&logoColor=white" alt="C++23">
  <img src="https://img.shields.io/badge/Direct3D-12-0078d4" alt="Direct3D 12">
  <img src="https://img.shields.io/badge/WebGPU-browser-1a73e8" alt="WebGPU">
  <img src="https://img.shields.io/badge/shaders-Slang-7b3fe4" alt="Slang shaders">
</p>

<p align="center">
  <a href="https://raysynapse.com/"><b>Website</b></a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#features">Features</a> ·
  <a href="#gallery">Gallery</a> ·
  <a href="#documentation">Documentation</a> ·
  <a href="https://raysynapse.com/night-shift/?pipeline"><b>Play a demo</b></a>
</p>

<p align="center">
  <a href="https://raysynapse.com/?world=choir"><img src="website/media/choir.webp" alt="The Drowned Choir. Daylight falls into a flooded cathedral with stained-glass windows and hanging lanterns." width="100%"></a>
  <br>
  <sub><b>The Drowned Choir</b>, running in real time in a browser tab. It adds its own surface shaders to the stock pipeline. <a href="https://raysynapse.com/?world=choir">Fly through it</a>.</sub>
</p>

## Why RaySynapse

- **You keep your game.** The loop, the rules and the art direction stay yours. Hand RaySynapse a scene and a camera each frame. It culls, lights, shadows and finishes the image.
- **Ship to a link.** The same C++ and the same Slang shaders build a Windows executable and a WebGPU page. Players open it without installing anything.
- **A playable game in three commands.** The starter comes with an animated character, sun shadows, text, keyboard, gamepad and touch input, live reload and packaging.
- **Blender is the level editor.** Export a scene with its lights, cameras and instances. Save again and the running game updates.
- **Made for AI agents.** Say what you want to play. Your agent builds it, plays it, looks at the picture and fixes what is wrong. Every error names its fix, and guides, recipes and settings are there to search offline. [See how](docs/agents.md).
- **Take only what you need.** Use the whole game pipeline, or link a single module into an engine you already have. The render core needs only GLM.

| Direct3D 12 | WebGPU |
|---|---|
| ![Meridian in the Windows player](examples/meridian/windows.png) | ![Meridian in the browser player](examples/meridian/web.png) |

<p align="center"><sub><b>Meridian</b>, the stock-pipeline showcase. A Blender level, three animated characters, glass, brass and velvet, with no custom passes. <a href="examples/meridian/README.md">Build it yourself</a>.</sub></p>

## Quick start

You need [Node.js 24](https://nodejs.org) and Git. For Windows add Visual Studio 2022 or newer with *Desktop development with C++*. For the browser add [the web toolchain](examples/starter/README.md#what-you-need) and desktop Chromium.

```sh
git clone https://github.com/georgevibing/raysynapse.git
cd raysynapse
./dev new ../my-game
cd ../my-game
./dev
```

In PowerShell use `./dev.cmd`. Add `--web` to play in the browser, and run `./dev package` to write a folder you can share.

**Next:** [Make a game](examples/starter/README.md) · [Add the renderer to an existing engine](docs/build.md#integrate-with-cmake) · [Build with an AI agent](docs/agents.md) · [Is it right for you?](docs/fit.md)

## Features

Everything runs on both Direct3D 12 and WebGPU. A new game starts with the first column. You turn on the second when a scene needs it.

| | In every new game | Turn on when you need it |
|---|---|---|
| **Light** | Physically based materials, image-based lighting, a sun with [cascaded shadows](docs/sun-shadows.md), [many local lights](docs/many-lights.md) | [Volumetric fog](docs/fog.md), [ambient occlusion](docs/ambient-occlusion.md), [screen reflections](docs/reflections.md), [indirect light](docs/indirect-light.md) |
| **Image** | [Automatic exposure](docs/exposure.md), [HDR display output](docs/hdr-display.md), [bloom](docs/finish.md), temporal antialiasing | Four-sample geometry antialiasing |
| **Materials** | glTF materials, compressed textures, [surface and vertex shaders in Slang](docs/shaders.md) | [Glass, cloth sheen and brushed metal](docs/surfaces.md#glass-cloth-and-brushed-metal) |
| **Characters** | Skeletal animation and an [animation graph](docs/animation-graph.md) with blending and IK | [Skinning on the GPU](docs/skinning.md) for crowds |
| **World** | [Blender levels](docs/levels.md) with instances, lights and cameras | [Terrain](docs/terrain.md), [level streaming](docs/streaming.md), [particles](docs/gpu-particles.md) |
| **Game kit** | [Text](docs/text.md), [input](docs/input.md), [physics](docs/physics.md), [pathfinding](docs/navigation.md), [saved games](docs/saving.md), [quality tiers picked per device](docs/reach.md), live reload, packaging | A second camera view, frame and pass timings |

The [feature matrix](docs/features.md) lists every option with its cost, its limit and what it cannot be combined with.

## Gallery

Every image is a real-time frame from RaySynapse. Select one to run it in your browser.

<table>
  <tr>
    <td width="33%"><a href="https://raysynapse.com/?world=heliopause"><img src="website/media/heliopause.webp" alt="Heliopause. A machine gate towers over red dunes at sunset."></a><br><sub><b>Heliopause</b> · own surface shaders</sub></td>
    <td width="33%"><a href="https://raysynapse.com/?world=meridian"><img src="website/media/meridian.webp" alt="Blue Meridian. An aurora and a ringed planet above an icy fjord."></a><br><sub><b>Blue Meridian</b> · own surface shaders</sub></td>
    <td width="33%"><a href="https://raysynapse.com/last-coal/?hearth"><img src="website/media/last-coal.webp" alt="The Last Coal. A wood fire in an iron brazier reflected in a puddle on wet cobbles."></a><br><sub><b>The Last Coal</b> · custom passes, experimental fire</sub></td>
  </tr>
  <tr>
    <td width="33%"><a href="https://raysynapse.com/night-shift/?pipeline"><img src="examples/game/salute.png" alt="Night Shift. A clockwork clerk salutes in a station hall as a night train leaves."></a><br><sub><b>Night Shift</b> · a game you can play</sub></td>
    <td width="33%"><a href="https://raysynapse.com/tidal-relay/"><img src="website/media/tidal-relay.webp" alt="Tidal Relay. A tug tows buoys past a lighthouse on a bright reef seen from above."></a><br><sub><b>Tidal Relay</b> · an arcade game</sub></td>
    <td width="33%"><a href="https://raysynapse.com/viewer/?orrery"><img src="examples/model-viewer/cosmos.png" alt="A brass orrery with a banded planet in the model viewer."></a><br><sub><b>Model viewer</b> · drop in your own glTF</sub></td>
  </tr>
</table>

Stock-pipeline examples use only what a new game gets. The worlds add their own surface shaders to it. Custom-pass examples add their own shaders on top of the render core. [See all games and examples](docs/examples.md).

## Documentation

| I want to… | Start here |
|---|---|
| Make my first game | [Starter guide](examples/starter/README.md) |
| See what the renderer does | [Take the tour](docs/tour.md) · [Feature matrix](docs/features.md) |
| Decide whether it fits my project | [Is RaySynapse right for your game?](docs/fit.md) |
| Add it to an engine I already have | [Install with vcpkg or Conan](docs/distribution.md) · [Build from source](docs/build.md) · [Choose an API](docs/game-api.md) · [Modules](engine/README.md#choose-modules) |
| Build a level in Blender | [Levels](docs/levels.md) · [What imports](docs/import-support.md) |
| Let an AI agent build the game | [Agent guide](docs/agents.md) · [Error codes](docs/errors.md) |
| Reach more devices | [Quality tiers](docs/reach.md) · [Device support](docs/devices.md) |
| Read every guide | [Guides online](https://raysynapse.com/docs/) |

## Platforms

| Player | Graphics API | Status |
|---|---|---|
| Windows 10 and 11 | Direct3D 12 | Supported |
| Desktop Chromium browsers | WebGPU | Supported |
| Phones and other WebGPU browsers | WebGPU | Runs where the browser provides WebGPU. Test your device. |

Browser rendering is WebGPU only. A browser without it gets clear guidance before any game data downloads. There is no native mobile or console backend, and no visual editor. [Read the limits](docs/fit.md#limits) before you commit.

## Project status

RaySynapse is a developer preview. The API can still change between releases, and several optional effects have known limits in motion. Nothing is hidden: the [roadmap](docs/roadmap.md) records what works, what is parked and why, and the [changelog](CHANGELOG.md) records each release.

## Contributing

Bug reports, questions and pull requests are welcome. Read the [contributing guide](CONTRIBUTING.md) and the [code of conduct](CODE_OF_CONDUCT.md) first. Report security issues [privately](SECURITY.md).

## Licence

[MIT](LICENSE). Third-party notices are in [NOTICES.md](NOTICES.md).
