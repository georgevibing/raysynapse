# Error codes

Generated from [`examples/starter/errors.mjs`](../examples/starter/errors.mjs). Every problem reported by `./dev check`, `./dev shot`, `./dev measure`, `./dev compare`, `./dev doctor`, `./dev build`, `./dev package`, `./dev serve`, `./dev upgrade`, `./dev new` and the model importer uses one of these stable codes.

In `--json` mode each entry in `problems` has the shape:

```json
{
  "code": "RS-IMPORT-CLIP-MISSING",
  "stage": "import",
  "message": "models/robot.glb has no clip named \"Walk\" for the action \"walk\".",
  "file": "/abs/path/to/models/robot.glb",
  "fix": "Fix the action name in Blender and export again, or change \"player.actions\" in game.json."
}
```

`file`, `line`, `column`, `stage` and `fix` are included whenever known. Output is bounded to at most 20 deduplicated problems (messages capped at 400 characters); any additional diagnostics are counted in `dropped` and written in full to the `log` file.

## CLI

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-CLI-OPTION` | An unrecognised flag or out-of-range option value was passed to ./dev. | Run ./dev help or ./dev list --json to see valid commands and flags. |
| `RS-CLI-TARGET` | Conflicting target flags (such as --windows with --web) were passed, or --windows was requested on a non-Windows host. | Choose one of --windows, --web or --all (use --web on macOS and Linux). |
| `RS-CLI-ARGUMENT` | A command did not receive a required argument (such as a folder for new, two PNGs for compare, or --input for shot). | Supply the required arguments shown by ./dev help. |
| `RS-CLI-BUSY` | A second ./dev check, ./dev shot or ./dev build started while another run holds the project lock in out/.dev-check.lock. | Wait for the running command to finish or stop its PID, then rerun. |
| `RS-CLI-INTERRUPTED` | The command received SIGINT, SIGTERM or Ctrl-Break, stopped its child processes and browser, released the project lock, and exited with code 130. | Rerun the command when ready. |
| `RS-DOCS-NOT-FOUND` | The topic passed to ./dev docs did not match any offline API module, recipe or symbol, or .raysynapse/api is missing. | Run ./dev docs to list available modules and recipes, or ./dev upgrade to refresh .raysynapse/api. |
| `RS-INTERNAL` | An unhandled exception (such as a filesystem permission or path conflict error) occurred while executing the command. | Inspect the message and log file on disk, fix the path or permissions issue, and rerun. |

## Setup

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-SETUP-CONFIG` | raysynapse.json is absent, contains invalid JSON, or omits renderer.repository / renderer.revision. | Run from the game folder and restore a valid raysynapse.json with title and renderer fields. |
| `RS-SETUP-LOCAL-MISSING` | raysynapse.local.json points to a folder that does not contain examples/starter/run.mjs. | Update "renderer" in raysynapse.local.json or delete that file to use the pinned revision. |
| `RS-SETUP-PIN-INVALID` | renderer.revision is not a full 40-character commit hash, or the named branch/tag was not found in the repository. | Run ./dev upgrade <commit-branch-or-tag> with a revision that exists in renderer.repository. |
| `RS-SETUP-PIN-FETCH` | git fetch or GitHub archive download failed, or the revision does not contain the starter tools. | Check network access, verify renderer.repository, and ensure the pinned commit has been pushed. |
| `RS-SETUP-NODE` | Node.js is older than version 24. | Install Node.js 24 LTS or newer from https://nodejs.org/. |
| `RS-SETUP-GIT` | git is not on PATH when needed to restore or upgrade the pinned renderer. | Install git from https://git-scm.com/ and reopen your terminal. |
| `RS-SETUP-VS` | Visual Studio 2022+ with Desktop development with C++ was not detected, or vcvars64.bat failed to configure the x64 environment. | Install Visual Studio 2022 or newer with Desktop development with C++ from https://visualstudio.microsoft.com/downloads/ or pass --web. |
| `RS-SETUP-CMAKE` | cmake is neither on PATH nor bundled in an installed Visual Studio. | Install CMake 3.28+ (`winget install Kitware.CMake` on Windows, `brew install cmake` on macOS, or your Linux package manager). |
| `RS-SETUP-NINJA` | ninja is neither on PATH nor bundled in an installed Visual Studio. | Install Ninja (`winget install Ninja-build.Ninja` on Windows, `brew install ninja` on macOS, or your Linux package manager). |
| `RS-SETUP-EMSCRIPTEN` | EMSDK is unset and no emsdk installation was found on PATH, beside the checkout, in out/tools/emsdk or in the home directory. | Clone https://github.com/emscripten-core/emsdk, `cd emsdk`, run `emsdk install 7.0.5` and `emsdk activate 7.0.5`, and set `EMSDK` to that folder. |
| `RS-SETUP-SLANG` | SLANGC points to a missing file, slangc could not be downloaded or unpacked, or its SHA-256 did not match. | Check SLANGC and network access, or download Slang 2026.24 from https://github.com/shader-slang/slang/releases/tag/v2026.24. |
| `RS-SETUP-IMPORTER` | Installing @gltf-transform/core and pngjs in the renderer folder failed. | Run pnpm install --frozen-lockfile in the renderer folder (install pnpm with npm install --global pnpm). |
| `RS-SETUP-BROWSER` | Playwright could not be loaded or its Chromium executable is not installed for headless WebGPU checks. | Run: npm --prefix out/tools/playwright install --no-save playwright-core@1.66.0; npx --prefix out/tools/playwright playwright-core install chromium (or set PLAYWRIGHT_PATH to an existing playwright-core directory). |
| `RS-SETUP-PORT` | Another process is already listening on 127.0.0.1 at the chosen port. | Pass --port 0 to pick a free port automatically, or stop the other server. |
| `RS-SETUP-PROJECT-DIR` | The target folder is inside the RaySynapse checkout, already contains files, or uses forbidden shell characters. | Choose a new or empty folder outside the RaySynapse checkout without quotes, $, ; or %. |

## Import

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-IMPORT-GAME-MISSING` | The project root does not contain game.json. | Create game.json describing player.model and player.actions (see game.schema.json). |
| `RS-IMPORT-GAME-JSON` | JSON.parse failed on game.json due to a syntax error. | Fix the JSON syntax error in game.json and validate against game.schema.json. |
| `RS-IMPORT-GAME-KEY` | An object in game.json contains a property name that the importer does not accept. | Remove or rename the offending key; check game.schema.json for allowed keys. |
| `RS-IMPORT-GAME-VALUE` | A setting in game.json has the wrong type, wrong array length, invalid filename, or out-of-range number. | Adjust the value to match the type and range in game.schema.json. |
| `RS-IMPORT-MODEL-MISSING` | player.model, scene.objects or materials references a file that does not exist in models/ (matching is case-sensitive). | Add the file to models/ or update the filename in game.json to match an existing file. |
| `RS-IMPORT-MODEL-INVALID` | The file in models/ is not a .glb, .gltf, .vrm, .fbx, .obj, .stl, .ply or .usdz model, is truncated, has mirrored/singular transforms, non-triangle primitives, unsupported KTX2 formats, or mismatched texture mappings. | Re-export the model from Blender as a clean glTF Binary (.glb) with applied transforms and triangle meshes. |
| `RS-LEVEL-INVALID` | A .glb in levels/ is damaged, requires an unknown extension, holds a skinned mesh, a spot light with an invalid cone, more than 4096 point and spot lights, or refers to a mesh, light or camera it does not have. The message names the object. | Fix the named object in Blender and export again with the settings in docs/levels.md. A running game keeps the last level that worked. |
| `RS-LEVEL-MISSING` | "level" in game.json names a .glb file that does not exist in levels/ (matching is case-sensitive). | Export the level into levels/ or change "level" in game.json to one of the files there. |
| `RS-IMPORT-CLIP-MISSING` | player.actions references a clip name that does not exist in the player GLB (or the model has no playable animation). | Rename the action in Blender and re-export, or update player.actions in game.json to one of the clips listed in the message. |
| `RS-IMPORT-ACTION-MISSING` | CMakeLists.txt lists an action in GAME_ACTIONS that is absent or mistyped in player.actions of game.json. | Add or rename the action under player.actions in game.json, or update GAME_ACTIONS in CMakeLists.txt together with main.cpp. |
| `RS-IMPORT-MATERIAL-MISSING` | materials in game.json overrides a material name that does not exist in that GLB (matching is case-sensitive). | Use one of the model's material names listed in the error message. |
| `RS-IMPORT-PUBLISH` | A source file changed mid-import, an output path collided with a directory, or GAME_ACTIONS contained an invalid identifier. | Fix the reported path conflict or GAME_ACTIONS entry and rerun ./dev build. |

## Build

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-BUILD-CONFIGURE` | cmake -S ... -B ... exited with a nonzero status. | Inspect the first CMake error in CMakeLists.txt, or rerun with --clean if tools or folders moved. |
| `RS-BUILD-CPP` | The C++ compiler (MSVC or Emscripten/Clang) reported an error compiling a source or header file. | Fix the C++ error at the reported file and line, then rerun ./dev check --json. |
| `RS-BUILD-SHADER` | slangc rejected a .slang file under shaders/. | Fix the Slang syntax or type error at the reported shader file and line, then rerun ./dev check --json. |
| `RS-BUILD-LINK` | The linker reported unresolved symbols, duplicate definitions, or missing libraries. | Fix the missing or conflicting symbol definition and check target_link_libraries in CMakeLists.txt. |
| `RS-BUILD-BASIS-CACHE` | Compressed texture packing (./dev package or GAME_TEXTURES=compressed) requires the pinned Basis Universal Wasm and C++ transcoder cache. | Run "node raysynapse/assets/basis.mjs --fetch" while online, or set RAYSYNAPSE_BASIS_DIR to a populated Basis cache folder. |
| `RS-BUILD-FAILED` | The build command exited with a nonzero status without a more specific compiler or importer diagnostic. | Read the build log file, fix the first error, and rerun (add --clean if stale build files remain). |

## Run

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-RUN-START` | The native executable or browser page failed during startup or Game construction before drawing frame 1. | Inspect the startup error message and verify built shaders, content files and graphics adapter. |
| `RS-RUN-EXCEPTION` | The game threw a C++ std::exception or an unhandled browser page error during update() or draw(). | Fix the exception reported in message and rerun ./dev check --json. |
| `RS-RUN-D3D12-DEBUG` | The D3D12 debug layer emitted a warning or error while running the Windows player with --debug. | Inspect the D3D12 message ID and description; fix the invalid resource state, shader binding or draw call. |
| `RS-RUN-WEBGPU-UNAVAILABLE` | navigator.gpu is unavailable, the page is not in a secure context, no adapter was returned, or requestDevice() failed. | Use desktop Chromium or Edge with hardware WebGPU enabled (graphics acceleration on, updated driver). Browser rendering is WebGPU-only. |
| `RS-RUN-WEBGPU-ERROR` | The WebGPU device emitted an uncapturederror event or lost the graphics device during execution. | Inspect the WebGPU validation message, fix the shader/binding/pipeline issue, and rerun ./dev check --web --json. |
| `RS-RUN-SOFTWARE-ADAPTER` | Chromium's software WebGPU adapter (SwiftShader) on a machine without a GPU lost the graphics device after a few frames (known limitation tracked in docs/roadmap.md#parked-issues). | Known limitation (docs/roadmap.md#parked-issues, Linux software WebGPU). Without a GPU you can still build both players (./dev build), compile shaders, run ./dev doctor, ./dev docs and Node tests; run ./dev check and ./dev shot on a machine with a hardware GPU. |
| `RS-RUN-TIMEOUT` | A build or player run did not finish within the configured timeout (for example due to an infinite loop in update()). | Check for an infinite loop or stall in update()/draw(), or raise --timeout for a first build or a long script. |
| `RS-RUN-CRASH` | The player process exited with a nonzero code or signal without producing its expected report or frame. | Run the player directly or under a debugger to inspect the crash. |

## Measure

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-MEASURE-SLOWER` | Played in turns, this build took longer than the one given to --against, by more than --tolerance. | Look at against.parts for what takes longer, or open trace.json of a run in Perfetto. If the change is wanted, keep this build with --keep. |
| `RS-MEASURE-BUDGET` | In every run, one frame in twenty kept the processor or the graphics card busy for longer than --budget. | Look at trace.json of a run in Perfetto, lower the quality or raise the budget. |
| `RS-MEASURE-KEPT` | The name given to --against was never kept with --keep for this player, or out/ was deleted. | Build the version to compare with and run ./dev measure --keep NAME there. |

## Shot

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-SHOT-SCRIPT-READ` | The file passed to --input does not exist or the script text is not valid JSON. | Pass a valid JSON file path or inline JSON array/object to --input. |
| `RS-SHOT-SCRIPT-INVALID` | A script step has an unknown action, invalid key name, negative/non-finite duration, out-of-range stick/size, or an invalid/duplicate name of a shot or recording. | Use valid steps (hold, press, wait, stick, look/pointer, shot, record) and key names from host/game.hpp (see docs/agents.md). |
| `RS-SHOT-NO-OUTPUT` | A player finished without writing one of the PNG or JSON state files requested by the script. | Check the log file and ensure the player rendered at least one frame and the output directory is writable. |

## Compare

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-COMPARE-READ` | One of the image paths passed to ./dev compare does not exist, is not a valid PNG, or uses an unsupported interlaced format. | Pass two existing non-interlaced PNG files (convert to 8-bit RGBA PNG if needed). |
| `RS-COMPARE-SIZE` | The two PNG files passed to ./dev compare do not have the same width and height. | Capture both images at the same resolution (--size WxH or matching viewport) before comparing. |
| `RS-COMPARE-DIFF` | The percentage of pixels exceeding --threshold was greater than --max-percent. | Inspect the diff image (--out diff.png) and state JSON to verify whether the visual change was intended. |

## Package

| Code | Cause | Fix |
| --- | --- | --- |
| `RS-PACKAGE-DLL` | The built Windows executable imports a DLL that is not guaranteed to exist on Windows 10/11. | Keep static MSVC runtime (CMAKE_MSVC_RUNTIME_LIBRARY) in CMakeLists.txt and bundle any third-party DLL beside the executable. |
| `RS-PACKAGE-MISSING` | dist/web or a file referenced by index.html / host.js (such as game.data or game.wasm) is missing. | Run ./dev build (add --clean if files stay missing) and rerun ./dev package. |
| `RS-PACKAGE-PATH` | index.html or host.js references a /rooted URL or nested directory instead of a sibling file beside index.html. | Use relative paths to files placed directly beside index.html so the build works from any subfolder. |
| `RS-PACKAGE-DEST` | dist/windows or dist/web is a file/link, or a .previous folder exists from an interrupted run. | Inspect and recover or move the conflicting path in dist/ before running ./dev package again. |
