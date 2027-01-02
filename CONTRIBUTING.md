# Contributing to RaySynapse

You can help without a GPU. Try a [first build](docs/build.md#run-the-portable-no-gpu-check), fix a confusing step in a guide or narrow down a bug in the [issue tracker](https://github.com/georgevibing/raysynapse/issues). Please follow our [code of conduct](CODE_OF_CONDUCT.md).

## What makes a good renderer change?

The [architecture contract](ARCHITECTURE.md) has a [table of tasks](ARCHITECTURE.md#find-the-place-for-a-change) that leads to the place for each change. In your change, identify the caller and affected ARC rules, the existing extension point, configurations tested, failure and recovery cases, and how to roll back. Ask an independent reviewer to check any boundary change. Run `node --test tools/architecture.test.mjs tools/boundary.test.mjs` before the full checks.

Start with the game action that should look better or become easier. A useful report might show a character losing a shadow when a camera cuts, or a model that loads in the viewer and fails in a game. Include the input, the smallest replay, the expected result and the first frame where it goes wrong.

For an API change, show the smallest program that uses the call: its includes, CMake targets and shaders, data of its own and a visible result. Name the owner of the data and demonstrate what happens after a failed edit. Prefer one simple path with an explicit way to take control of cost. The [API guide](docs/game-api.md) lists the available paths. Check the [current priorities](docs/roadmap.md#work-order) before starting a large change, and follow the [coding conventions](docs/engineering/conventions.md). The [project decisions](docs/engineering/decisions.md) say what is settled.

Develop each renderer feature for [all three backends](docs/engineering/decisions.md#develop-on-all-three-backends) in the same change. Include the implementation, tests and guide for Windows D3D12, browser WebGPU and native Vulkan. Keep one public setting and explain which technique draws when a capability is missing.

## Get help or share an idea

- **Need help?** [Search the guides](https://raysynapse.com/docs/) or [ask a question](https://github.com/georgevibing/raysynapse/issues/new). Tell us what you tried and where you got stuck.
- **Found a bug?** [Send a bug report](https://github.com/georgevibing/raysynapse/issues/new?template=bug.yml). For a rendering issue, the built-in [viewer model](examples/model-viewer/README.md) or a [flight](examples/worlds/README.md) with a timeline position makes a useful test case.
- **Have a feature in mind?** [Describe your use case](https://github.com/georgevibing/raysynapse/issues/new?template=feature.yml) before starting a large change, especially one affecting public APIs, shader bindings or pack formats.
- **Suspect a vulnerability?** [Report it privately](SECURITY.md). Keep sensitive details out of public issues and pull requests.

## Open a pull request

Fork the repository, create a branch from `main` and keep the change focused. A small documentation fix can go straight to a pull request.

1. For a behavior change, update the affected [guide](docs/engineering/documentation.md#guides), runnable example and test together. Explain how to try it, what to expect, limits and how to undo it. Add a line under **Unreleased** in the [changelog](CHANGELOG.md) for what somebody who updates would notice: a new feature, a repaired fault, or a changed call, default, file format or picture. Name the replacement for anything that breaks. Work on the inside, tests and tools needs no line.
2. Keep `raysynapse/` usable on its own with GLM as the only dependency of `RaySynapse::render`. Keep optional modules off by default. Put application logic in the host or example. Training scripts and motion models go to the [authoring repository](https://github.com/georgevibing/raysynapse-authoring).
3. Keep builds under `out/`. Remove credentials and private data from logs and captures. Share only material you can publish. Pin new dependencies by hash and record third-party dependencies and assets in [NOTICES.md](NOTICES.md).
4. Open the pull request against `main`. Link any related issue, describe the result and list checks you ran or could not run. Contributions use the [MIT license](LICENSE).

## Check your change

Run commands from the repository root. See the [build guide](docs/build.md#run-the-portable-no-gpu-check) for prerequisites and commands without GNU Make.

For a quick check without a graphics card, run `pnpm lint` or `node tools/lint.mjs`. It needs three things:

- Node 24.
- The packages. Run `pnpm install --frozen-lockfile --ignore-scripts` once.
- A C++ compiler. Some tests compile code with `cl` on Windows and `c++` elsewhere. On Windows use a Visual Studio developer shell. `CXX` names another compiler that takes the same options.

The command checks JavaScript syntax and local Markdown file links. Then it runs about 900 tests of the architecture, the release metadata, the guides, the tools, the starter and the TypeScript package. It checks tracked files in a checkout and scans the sources directly in an extracted ZIP. Expect file and link counts, then `fail 0`. A few tests are skipped when an optional tool such as `slangc` is missing.

When the architecture test fails, start with its first failed test. Each line has the number of a [rule](ARCHITECTURE.md), the file, what to remove and, for an include, the file that brings it in. Repair that one. Some later tests change the same sources on purpose, so they fail along with it.

While you work, build and run one test alone. [A test](ARCHITECTURE.md#a-test) has the commands and the place for a new one.

| Change | What to check |
| --- | --- |
| Code or examples | Run `make check` for the CPU core, first frame and viewer tests. Look for `Opaque draws: 1`. |
| An optional module: text, input, sound, saves, navigation, physics, assets, animation or materials | Run `make portable`. It builds all of them and runs their tests without a graphics card. `make check` leaves these tests out. |
| Guides or the README | See [what goes where](docs/engineering/documentation.md). Run `pnpm lint`. Preview the page with [the site](https://github.com/georgevibing/raysynapse.com#what-is-where) and this checkout. |
| The site | Its landing page and look have [their own repository](https://github.com/georgevibing/raysynapse.com). |
| Rendering | A change to shared code or a shader needs D3D12, Vulkan and hardware WebGPU before it is merged. If you cannot run one of them, say so in the pull request, and a reviewer runs it before the merge. It stays open in the [test log](docs/progress.md) only if nobody here has the hardware. For any other change run the smallest test that decides it. Use the [viewer](examples/model-viewer/README.md) or an example that exercises your change, and [compare the pictures](#compare-pictures-between-the-apis) with those of the other APIs. For a custom flight shader, run `make games` and open [the site](https://github.com/georgevibing/raysynapse.com#what-is-where) with this checkout. |

### Update the generated files

Change the source, then run the command. The tests fail when a file is old. Never edit these files by hand.

| File | Made from | Command |
| --- | --- | --- |
| The tables in [docs/features.md](docs/features.md) | The rows in [features.mjs](tools/features.mjs) and the public options | `node tools/features.mjs --write` |
| The settings that need or exclude each other in the [game API](docs/game-api.md) | [raster-options.def](raysynapse/device/raster-options.def) | `node tools/raster-options.mjs --write` |
| [docs/api](docs/api/index.md) | The public headers | `node tools/digest.mjs` |
| The options of the TypeScript package and [their page](docs/typescript-api.md) | The same headers | `node packages/raysynapse/generate.mjs`, then `node packages/raysynapse/build.mjs --api`, which needs the [packages](#check-your-change) |

### Compare pictures between the APIs

An image profile is a small program that draws one feature. The same source builds for Direct3D 12, Vulkan and a browser. The targets are called `raysynapse-vulkan-<name>` in every build. This needs a graphics card, the packages above, CMake, Ninja, a Vulkan SDK and [slangc](https://github.com/shader-slang/slang/releases) on your PATH. On Windows use a Visual Studio developer shell.

1. **Build the profile twice.** `output` is the example here. Use a separate folder for each API.

   ```sh
   cmake -S raysynapse -B out/vk -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DRAYSYNAPSE_MATERIAL_MAPS=ON -DRAYSYNAPSE_VULKAN=ON
   cmake -S raysynapse -B out/dx -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DRAYSYNAPSE_MATERIAL_MAPS=ON -DRAYSYNAPSE_BUILD_DEVICE=ON
   cmake --build out/vk --target raysynapse-vulkan-output
   cmake --build out/dx --target raysynapse-vulkan-output
   ```

2. **Build the browser page.** It holds all profiles, so it takes longer.

   ```sh
   emcmake cmake -S raysynapse -B out/web -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DRAYSYNAPSE_MATERIAL_MAPS=ON -DRAYSYNAPSE_BUILD_DEVICE=ON -DRAYSYNAPSE_WEB_PROFILES=ON -DRAYSYNAPSE_WEB_EXCEPTIONS=-fwasm-exceptions
   cmake --build out/web --target raysynapse-web-profiles
   ```

3. **Draw and compare.** Name a new folder for each run. The browser needs [Playwright](https://playwright.dev/). Set `PLAYWRIGHT_PATH` to its absolute path when it is not installed here.

   ```sh
   node tests/vulkan-run.mjs out/vk/device out/compare --d3d12 out/dx/device --webgpu out/web/device/profiles --only output
   ```

Expect one line for each comparison with the largest difference. The folder keeps the pictures, the logs and `results.json`. Leave out `--d3d12` or `--webgpu` if you cannot build it, and say so in the pull request. `node tests/vulkan-run.mjs --help` lists the profiles. After a change to how Vulkan draws the scene, add `--alike`. It draws six profiles again as on a device without `independentBlend` and compares them. To see what your change does while it is off, build the unchanged revision in a second checkout and compare the picture files of both.

### Check refused calls

CI compiles the Vulkan device and all of its test programs, but it has no graphics card to run them on. Three of them compare no pictures. They close a device while its threads work, fill the memory of the card, and refuse, delay or lose one call at a time. Run them on Windows after a change to an adapter in `raysynapse/device`, to memory or to the order of work. Use the folders from above.

```sh
cmake --build out/vk --target raysynapse-vulkan-workers raysynapse-vulkan-memory raysynapse-fault-tests
cmake --build out/dx --target raysynapse-vulkan-workers raysynapse-vulkan-memory raysynapse-fault-tests
node tests/vulkan-run.mjs out/vk/device out/faults --faults --d3d12 out/dx/device
```

Expect one line for each program and API. A failure names its log. To build every program that needs a card, name the target `raysynapse-hardware-tests`.

For visual changes, compare the same view in motion before and after the change. Use actual captures and identify custom shaders. For each backend, include the GPU, settings, active technique and [fallback](ARCHITECTURE.md#arc-05--portable-operations-and-exceptions). List what you could not run, with the commands for the reviewer.

Measure one thing at a time on a graphics card, because another program on it changes the times. Give an interactive test scene a free camera: the backtick key starts it and returns to the view from before.
