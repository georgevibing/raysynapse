# Build and play

```sh
make start
```

This opens a menu of every game, demo and tool. Pick one with the arrow keys and press **Enter**. It builds what changed, then opens the Windows player or your browser. **Tab** changes the player and renderer. **I** shows the exact commands. **Esc** stops a page or a build. Projects you made with `new` beside this checkout are listed first. Any other project folder found there is listed last and asks once before it runs, with its full path.

No developer shell is needed. The menu finds Visual Studio with its CMake and Ninja, and Emscripten when `EMSDK` is set or an `emsdk` folder sits beside the checkout or in your home folder. A missing Slang compiler is downloaded once into `out/tools` and checked. If something else is missing, the entry names it and how to install it.

Without Make, run `./dev`, or `./dev.cmd` on Windows. It opens the same menu. Both need Node.js 24.

| Command | Use |
| --- | --- |
| `make start` | Open the menu |
| `make start GAME=orbit` | Skip the menu. Add `WEB=1` for the browser |
| `make new DIR=../my-game` | [Start your own game](../examples/starter/README.md) |
| `make check` | Build and test the core, the examples and the tools, without a GPU |
| `make test` | Node tests only |
| `make games` | Build every browser game that raysynapse.com hosts into `out/games` |

`make` prints this list. `make help-all` adds the single builds used by CI, such as `make portable`, which tests the [optional modules](../raysynapse/README.md#choose-modules). Run those from an x64 developer shell, with Emscripten active for the browser targets.

## Launch one player

`./dev` with a name builds a player with its make target and starts it. On Windows it opens the Direct3D 12 player. Elsewhere it serves the WebGPU build on 127.0.0.1.

### Light the fire

From the repository root run

```sh
./dev fire
```

In PowerShell use `./dev.cmd fire`. In cmd use `dev fire`.

On Windows this runs `make coal`, then opens `out/coal-native/player/last-coal.exe --hearth --scatter --refraction --water --shore`. CMake only rebuilds what changed and the target repeats its CPU tests. The first build needs the tools in the [build guide](build.md).

If a tool is missing, an existing build still opens. dev prints what is missing and the path and time of the build it reuses. Source changes since that build are not included.

Try these next.

```sh
./dev fire --web                 # WebGPU fire at http://127.0.0.1:8080/?hearth&scatter&refraction&water&shore
./dev fire --plain               # original burn without the preset switches
./dev fire --no-build -- --wind 0.8
./dev cosmos --dry-run           # show the build and launch steps only
./dev doctor                     # check tools, ports and every player
```

## Start a project

```sh
./dev new ../my-game
```

This copies the [starter template](../examples/starter/README.md) into a new folder outside the checkout. It refuses a folder that already has files. The project has its own `./dev`.

| In the project | Use |
| --- | --- |
| `./dev` | Build and play on Windows. Add `--web` for the browser. It keeps running and [puts each file you save into the running game](../examples/starter/README.md#change-it-while-it-runs) |
| `./dev build` | Build without starting. Add `--clean` to rebuild everything |
| `./dev check` | Build and verify headless (`--windows`, `--web`, `--all`, `--json`). See [Build a game with an AI agent](agents.md) |
| `./dev shot` | Play a JSON input script and capture named PNGs and states (`--input`, `--json`) |
| `./dev compare` | Compare two PNG frames and report pixel diffs (`--out`, `--max-percent`, `--json`) |
| `./dev package` | Write `dist/windows`, `dist/web` and an archive of each |
| `./dev serve` | Serve `dist/web` from a subfolder to test hosting |
| `./dev upgrade` | Move the pinned renderer to a newer commit (updates managed `AGENTS.md` without clobbering your notes) |
| `./dev doctor` | Check Node, git, compilers, Emscripten, Slang, Playwright/Chromium and GPU (`--json`) |
| `./dev list` | List commands and built player artifacts (`--json`) |

The project records this checkout in `raysynapse.local.json` and the commit to share in `raysynapse.json`. See [the renderer is pinned](../examples/starter/README.md#the-renderer-is-pinned). `make starter-web` builds the unchanged template for the site.

## Players

| Player | Native on Windows | Web |
| --- | --- | --- |
| `fire` | `make coal`, [The Last Coal](../examples/last-coal/README.md) with the preset | `make coal-web` with the preset query |
| `viewer` | `make viewer`, [model viewer](../examples/model-viewer/README.md) | `make viewer-web` |
| `cosmos` | `make viewer` with `--orrery`, see [Pocket Cosmos](drawing.md) | `make viewer-web` with `?orrery` |
| `night-line` | `make viewer`, then the [Night Line](../examples/night-line/README.md) pack | `make viewer-web` with `?stage` |
| `particles` | None. `make lab-test` replays on the CPU | `make particle-lab-web`, [Particle Lab](../examples/particle-lab/README.md) |
| `crossing` | `make crossing`, [Signal Crossing](../examples/stage-check/README.md#signal-crossing) with a live mirror | `make crossing-web` |
| `game` | `make game`, [Night Shift](../examples/game/README.md) at the ticket counter | `make game-web` |
| `orbit` | `make orbit`, [Tidal Relay](../examples/orbit/README.md) at the reef | `make orbit-web` |
| `district` | `make district`, the [District](../examples/district/README.md) level | `make district-web` |
| `relay` | `make relay`, [Relay](../examples/relay/README.md) telegraph keys | `make relay-web` |
| `typescript` | None. The package draws in browsers | `make typescript-web`, the [TypeScript example](../examples/typescript/README.md) |
| `lamps` | None. It measures in the browser | `make kit-check-web`, [what the shadows of lamps cost](../examples/kit-check/README.md#shadows-of-lamps) on your computer |

`./dev list` shows each make target and whether it is built. `./dev help fire` explains one player. Aliases include `night-shift`, `coal`, `orrery` and `lab`.

### Try a game

Use `./dev game -- --pipeline` for the lit station or `./dev game --web -- pipeline` for the browser. The plain `game` command keeps the forward path. Try `./dev orbit` or `./dev orbit --web` for a smaller game that builds without Blender after one `pnpm install --frozen-lockfile`. On Windows substitute `./dev.cmd`. To replay the same rescue unattended run `./dev orbit -- --smoke 900` or `./dev orbit --web -- smoke=900`.

### Prepare the Blender packs

The first build of `night-line`, `game` or `relay` needs Blender 5.1 and one `pnpm install --frozen-lockfile`. Set `BLENDER` to the executable if it is not on PATH.

```sh
./dev night-shift
./dev night-shift -- --fps
./dev night-shift --web -- play
./dev relay
```

Night Line and Night Shift share `out/night-line/night-line.pack`. After an update that changes the station, the build stops to protect your old `night-line.blend`. Move the `out/night-line` folder away and run it again. Night Shift also models its clerk and counter props. Each player keeps its own copy in a `models` folder of its build. Relay keeps two rigs in `out/relay-models`. Later builds reuse matching files without Blender.

### Offline builds and the Basis Universal cache

Default builds (`make check`, `make portable`, and starter `./dev` with `--textures fast`) perform no Basis Universal network fetch once Slang and `pnpm install --frozen-lockfile` are present. Note that configuring a brand-new build directory still fetches GLM (and `stb_truetype` when `RAYSYNAPSE_BUILD_TEXT=ON`) via CMake `FetchContent` unless `FETCHCONTENT_SOURCE_DIR_GLM` and `FETCHCONTENT_SOURCE_DIR_STB_TRUETYPE` point at local copies (that predates compressed textures). `make portable` also enables `RAYSYNAPSE_MATERIAL_JSON=ON` to build and test `RaySynapse::material-io` against pinned `nlohmann_json 3.12.0` (verified by SHA-256) unless `FETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON` points at a local copy; if `RAYSYNAPSE_OFFLINE=1` is set or that single download fails offline, configure succeeds with a status note and CTest reports `raysynapse-material-io-tests` as `Skipped` by name (`RAYSYNAPSE_MATERIAL_JSON` defaults to `OFF` in `raysynapse/` so `make check` and consumer builds stay GLM-only).

Compressed texture packaging (`--textures compressed` / `./dev package`) and KTX2 decoding (`KHR_texture_basisu`) use pinned **Basis Universal `v1_50_0_2`** files (Apache-2.0, ~3.98 MB total across 4 Wasm files, 14 C++ transcoder files and `LICENSE`, each verified by SHA-256) in one shared cache folder: `out/tools/basis-1.50.0.2/` (override with `RAYSYNAPSE_BASIS_DIR` or CMake `-DRAYSYNAPSE_BASIS_CACHE_DIR=...`).

- **Pre-fetch while online:** run `node raysynapse/assets/basis.mjs --fetch` (or `--fetch <dir>`). Both the Node.js Wasm tools and CMake (`-DRAYSYNAPSE_BASIS_TRANSCODER=ON`) read from that same folder.
- **When downloads happen:** `./dev package` populates the unified cache on first run if files are missing (and stops with the cache path and `--fetch` command if offline, never writing a mismatched package). A default starter `./dev` build keeps `RAYSYNAPSE_BASIS_TRANSCODER` off unless the cache already holds `transcoder/basisu_transcoder.cpp` or `--textures compressed` is requested; switching between `./dev` and `./dev package` in the same build folder updates `RAYSYNAPSE_BASIS_TRANSCODER` automatically and CMake fails configuration if `GAME_TEXTURES=compressed` is paired with `RAYSYNAPSE_BASIS_TRANSCODER=OFF`.
- **Offline tests:** when the cache is absent locally, Basis-dependent Node tests and the KTX2 checks inside `make portable` (`RAYSYNAPSE_TEST_GLTF=ON`) skip with a printed reason (`pre-fetch with: node raysynapse/assets/basis.mjs --fetch`). Under `CI`, missing cache files fail the test instead of skipping. Set `RAYSYNAPSE_OFFLINE=1` to forbid any Basis network fetch.
- **Hardware recipe tests:** the live Windows and Chromium WebGPU hardware recipe runs in `examples/starter/recipes.test.mjs` skip by name when `./dev doctor` reports a player not ready (no usable GPU or toolchain). Set `RAYSYNAPSE_REQUIRE_GPU=1` on GPU machines or CI runners to turn that skip into a hard failure.
- **Shader tests:** the tests that compile shaders skip without Slang, CMake, Ninja or a C++ compiler and name what is missing. Put them on the path, or set `SLANGC` to your Slang. Set `RAYSYNAPSE_REQUIRE_SLANG=1` to fail instead, as CI does on Windows.
- Run `node tools/run-tests.mjs examples/starter/recipes.test.mjs` to check the recipes as `make test` does. The portable checks, each compiler, each player and the loading test run in separate processes, one at a time. Each gets ten minutes by default. A player that builds and passes the first half of the recipes gets another ten minutes from that point for the rest, including the negative controls. A timeout stops that process tree and fails the run.

## Options

| Option | Effect |
| --- | --- |
| `--native` | Windows Direct3D 12 player. Default on Windows |
| `--web` | Build the WebGPU player and serve it on 127.0.0.1. Default elsewhere |
| `--port N` | Server port, default 8080. `0` picks a free port. Implies `--web` |
| `--no-build` | Skip make and launch the existing build |
| `--plain` | Drop the fire preset switches |
| `--dry-run` | Print each command and any missing tools without running anything |
| `--json` | Print the same plan as JSON. Implies `--dry-run` |
| `-- ARGS` | Native players receive ARGS unchanged and in order after the defaults. Web players turn `dense` or `particles=1024` into URL options. Native Relay takes none |

Builds always go to `out/`. dev passes `BUILD=out` to make. `GENERATOR` from the environment still selects the CMake generator.

A preview works before you install the tools and exits with 0. If the launch would fail, it warns you and lists what to install. In JSON `ok` means the plan is valid. `ready` is false when a missing tool blocks a step, and `missing` lists each `tool`, `label`, `detail` and `hint`. Blocked steps keep their command and have the status `blocked`. With an existing build to reuse, `ready` stays true and `notes` names the missing tools. `ready` does not promise that a build succeeds.

Exit status is 0 on success, 1 for a build or launch failure, 2 for a usage error, otherwise the player's own exit code. A Windows crash code such as `0xC0000005` is printed and returns 1.

## Recover from errors

- **Missing tools.** Without an existing build a launch stops and names each missing tool and how to get it. Add `--dry-run` to see the commands it would run. Run `./dev doctor` for the full report. On Windows install Visual Studio 2022 or newer with Desktop development with C++.
- **Build failed.** Fix the first compiler error above the message. If an older build exists, dev suggests `--no-build` to open it.
- **Port in use.** dev checks the port before starting the server. Rerun with `--port 8081` or `--port 0`.
- **Blender missing.** dev stops before the build when a pack is absent and no player exists. Install Blender or set `BLENDER`, then rerun.
- **Stale or partial pack.** The build script keeps your files and stops. Rename `out/night-line` or `out/relay-models` to preserve any edits, then rerun with Blender.
- **Missing make target.** Update the checkout and run `make help` to see the targets. An existing build still opens.
- **A project cannot fetch its renderer.** The commit in its `raysynapse.json` must exist in the repository it names. Push it, or pick another with `./dev upgrade`.
- **Wrong developer shell.** The default Developer Command Prompt targets x86. dev rejects it so it does not mix architectures. Use an ordinary terminal or the x64 shell.
- **Web page blank.** Use desktop Chromium with hardware WebGPU. Stop the server with Ctrl+C, rebuild and reload.

## Known limits

- Loading the Visual Studio tools adds about a second to each launch from an ordinary terminal.
- The menu needs a terminal of at least 40 × 12 characters. Without one, `make start` prints the list. Set `NO_COLOR` for plain text.
- `--no-build` and the toolchain fallback do not check whether the build is older than the source.
- dev checks that packs exist. The build scripts decide whether they match. Relay only searches for Blender 5.1 in Program Files, so set `BLENDER` for other versions.
- Make recipes call `node` from PATH even when `NODE` selects another executable for dev.
- `dev.cmd` may ask whether to terminate the batch job after Ctrl+C. Either answer stops the server.
- If PowerShell drops `--` before player arguments, quote it as `'--'`.
- On macOS and Linux `./dev` runs the web players. For native Linux, build the [Vulkan example](../examples/vulkan/README.md#desktop) with CMake. `./dev` needs the executable bit, or run `sh ./dev`.
- The web server serves only the player folder on 127.0.0.1. It is not meant for remote access.
