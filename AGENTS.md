# RaySynapse

A C++23 renderer for real-time 3D games on Direct3D 12, Vulkan and WebGPU. A game owns its window, loop and content, and calls the library. This file is for work on the renderer. The `AGENTS.md` files of [the starter](examples/starter/template/AGENTS.md) and [the TypeScript package](packages/raysynapse/AGENTS.md) are for games.

## Rules

- A browser draws with WebGPU only. There is no WebGL, not even as a fallback.
- `raysynapse/` is generic. Scenes, assets and looks come from the caller, and nothing in it depends on `examples/`.
- Shared code decides what a frame does. The code for one graphics API only carries it out. Each effect, setting and call exists once, perhaps under another name. Search before you add one.
- A renderer feature comes to all three APIs in the same change. Ask what a device can do, not which platform it is. A technique that only some devices can run is welcome. Elsewhere the nearest one draws, and the renderer reports it.
- `RaySynapse::render` depends only on GLM. Every other module, such as sound or physics, is optional.
- Only the maintainers change a [project decision](docs/engineering/decisions.md) or ask for a [release](docs/releases.md#maintain-a-release).

## Build and test

Run `pnpm install --frozen-lockfile --ignore-scripts` once, with Node 24. Builds go under `out/`. `./dev list` (`dev.cmd list` on Windows) shows every player and task.

| You changed | Run |
|---|---|
| Anything | `pnpm lint`. It needs a C++ compiler, but no graphics card |
| The core, shared code or an example | `make check` |
| An [optional module](raysynapse/README.md#choose-modules), such as sound or animation | `make portable`. `make check` leaves these out |
| A shader, pass or adapter | Also [compare the pictures of all three APIs](CONTRIBUTING.md#compare-pictures-between-the-apis) |

For a quick check, run [one test](ARCHITECTURE.md#a-test), or the rules alone with `node --test tools/architecture.test.mjs tools/boundary.test.mjs`.

## Where to look

| When you | Go to |
|---|---|
| Add an effect | [On the scene](ARCHITECTURE.md#an-effect-on-the-scene) or [on the finished picture](ARCHITECTURE.md#an-effect-on-the-finished-picture) |
| Add a setting or a public call | [A setting with its fallback](ARCHITECTURE.md#a-setting-with-its-fallback), [a public call](ARCHITECTURE.md#a-public-call) |
| Change something else in a frame | The tasks in [ARCHITECTURE.md](ARCHITECTURE.md) |
| Look for a crash or a wrong picture | [Find a fault](ARCHITECTURE.md#find-a-fault) |
| Write C++, a shader or a comment | [Coding conventions](docs/engineering/conventions.md) |
| Write a guide, the README or a record | [Documentation](docs/engineering/documentation.md) |
| Set a limit, or judge a picture or time | [What a limit asks for](docs/qualification.md#what-a-limit-asks-for) |
| Open a pull request or update a generated file | [CONTRIBUTING.md](CONTRIBUTING.md) |

## Done

- The checks for your change pass, for shared code and shaders on all three APIs. Name what you could not run, and a reviewer runs it before the merge. It stays open only if no contributor has the hardware.
- You have watched a visible change in motion on a graphics card, with the feature on, off and on its fallback.
- The guide, the example and the tests changed with the behaviour. What users will notice has a line in the [changelog](CHANGELOG.md).

Add a line here only if almost every task needs it, it was needed more than once, and neither the code nor a test can show it. Correct or remove an untrue line in the same change.
