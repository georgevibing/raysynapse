# Third-Party Notices and Attribution Pointers

This file lists first-party copyright, third-party dependencies referenced by local CMake and package files, build-time tool outputs and generated assets. All versions, hashes and paths come from verified files in this repository.

This inventory is a technical reference only. It is not legal advice and does not state that redistribution of any third-party component, runtime library, compiled shader, WebAssembly output or user asset is cleared. Actual upstream license texts are not pasted here and must be inspected from fetched caches, local toolchains or exported runtime license bundles before redistributing.

## First-party code and generated assets

The optional [Meridian plate](examples/model-viewer/ASSETS.md#meridian-plate) uses original procedural geometry and a generated wave normal map. Its Blender script is included under MIT.

The three [world flights](examples/worlds/README.md), recordings in `website/media/`, synthesized score and sound effects, and model viewer capture are original project material under the repository license. Generated concept studies guided the composition. The live flights use code-generated geometry and colours. No external textures, models, audio samples or generated images are embedded in the three flights or their recordings.

### Night Shift and renderer examples

[Night Shift](examples/game/README.md) uses the station pack credited below. The clerk and Tally, express, concourse, platform, city, [bitmap lettering](examples/game/font.hpp) and surface patterns are original project art built from C++ under the project license. The [weather](examples/weather/), [detail](examples/lod/) and [skin comparison](examples/skin-probe/) examples use code or project fixtures.

The [clerk clips](examples/game/clerk-clips.hpp) were created on 18 December 2026 with original joint constraints, [NVIDIA Kimodo](https://github.com/nv-tlabs/kimodo) and [Kimodo-SOMA-RP-v1.2](https://huggingface.co/nvidia/Kimodo-SOMA-RP-v1.2), then fitted and baked in Blender 5.1. See the [recipe, versions, seeds and source hashes](examples/game/author/kimodo/README.md). Kimodo code is licensed under Apache-2.0 and the model under the [NVIDIA Open Model License](https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-open-model-license/). The example distributes our animation output and authoring scripts only. No weights, model code, motion library or third-party character assets are included.

These unedited Direct3D 12 captures from 18 December 2026 are project images under the same MIT license. Both use the Night Line pack with SHA-256 `985a05579f25cb1edf78786ea326991f849b5146e7320a6846f79f2be826d742`. Run `./dev game -- --smoke 196 --scale 1.5 --capture out/salute.png` at the default 1280 × 720 or change the frame count and filename below.

| Frame count | Image | SHA-256 |
|---|---|---|
| 196 | [Salute](examples/game/salute.png) | `e6365f081d503e1de853534e1b2f06ed5e57e0090750e8534cfd959d81030947` |
| 60 | [Counter](examples/game/counter.png) | `807b0380ce2be6b7ed2a740b1267ae5d4d47abb4d39e2cd99d355d8b7538c3b9` |

### Pocket Cosmos

The [orrery and capture](examples/model-viewer/ASSETS.md#pocket-cosmos) are original RaySynapse Contributors work under the [MIT license](LICENSE). All shapes and colours come from C++ in the example.

### The Last Coal

The [brazier, split wood, ash and stone](examples/last-coal/construction.md) are original procedural geometry. The example uses original shader code and renders the light and smoke at run time. The poster and recording in `website/media/` are captures of this example. The included [surface pack](examples/last-coal/surfaces/README.md) combines [Rock043S](https://ambientcg.com/a/Rock043S) and [Bark014](https://ambientcg.com/a/Bark014) by ambientCG (Lennart Demes), [CC0 1.0](https://docs.ambientcg.com/license/). See the [source manifest](examples/last-coal/surfaces/sources.json) for the original downloads and hashes. See [the design study](docs/last-coal-plan.md) for research references.

The [README fire screenshot](examples/last-coal/hearth.png) is an unedited WebGPU capture by RaySynapse Contributors, 18 December 2026, [MIT](LICENSE). The [grain and motion study](docs/progress.md#grain-and-motion) used Chromium on an RTX 4090. To reproduce the view, follow [the motion capture steps](examples/last-coal/review/README.md#compare-the-wood-and-flame) and select frame 70, tick 140, at 1672 × 941 with 4× MSAA. The original PNG has SHA-256 `f1c8544c64cad5a053892f83ae3a04e4937f253c025c5cb7059619a843947ea3`.

The four audio loops and the recording use [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) sources. Joseph Sardin recorded [Fireplace #4](https://bigsoundbank.com/fireplace-4-s2856.html), [Fireplace #2](https://bigsoundbank.com/fireplace-2-s0031.html) and [Wind in Tall Grass](https://bigsoundbank.com/wind-in-tall-grass-s0908.html). The score layers John Bartmann’s [C Beams](https://freemusicarchive.org/music/John_Bartmann/100-ambient-atmospheric-soundtracks-straylight-drones-collection/c-beams-master/) with Solar01’s [Ambient Guitar Atmosphere 2](https://freesound.org/people/Solar01/sounds/671836/). See the [audio register](examples/last-coal/audio/sources.json) for downloads, edits and checksums.

The site build uses [Slang 2026.24](https://github.com/shader-slang/slang/releases/tag/v2026.24) to compile the shaders to WGSL. The Linux x86-64 build archive is verified against SHA-256 `3fca796a0b71bee278f1cde48fd8fb4e3d18033dd62cd3e556a2661377dc5b47`. The compiler is a build tool. The site distributes the resulting shaders. See [Slang's licence](https://github.com/shader-slang/slang/blob/v2026.24/LICENSE).

### Relay

[Instrument and actions](examples/relay/instrument.py) by RaySynapse Contributors, 18 December 2026, [MIT](LICENSE). The script builds both telegraph keys, lettering, procedural colour and surface maps, Call and Reply motion and contact sockets. Blender 5.1 converts its built-in lettering to geometry. No external models, textures or font files are distributed. The editable Blender files, GLBs and compiled rigs are local outputs. See [build instructions](examples/relay/README.md#build-and-play).

### Night Line

[Blender source](examples/night-line/station.py) and [stage](examples/night-line/night-line.stage), 18 December 2026. Original RaySynapse Contributors work, [MIT](LICENSE). All architecture, railway lettering, furniture, luggage with brass hasps and leather grips, props and procedural colour and normal maps are built from the script. The camera take is authored in the stage file. The optional [folding sign](examples/night-line/counter.py) and [counter take](examples/night-line/counter.stage) are also original RaySynapse Contributors work, 18 December 2026, [MIT](LICENSE). The script generates the fittings, lettering, wood and lacquer colour and roughness maps and three actions. The GLB and compiled rig are local build outputs. Blender 5.1 converts its built-in text to mesh outlines. No separate font file ships. The [plate and motes](examples/model-viewer/scene-fx.hpp) are original procedural geometry and mipmapped images generated by the example. No external models, image sources or paid assets. The editable Blender file, GLB and pack are local build outputs. See [reproduction and limits](examples/night-line/README.md).

## Website components

- [Marked 18.4.2](https://github.com/markedjs/marked) (MIT) converts repository Markdown during the build.
- [Manrope](https://github.com/googlefonts/manrope) by the Manrope Project Authors and [IBM Plex Mono](https://github.com/IBM/plex) by IBM are served locally under the SIL Open Font License 1.1. Fontsource packages and checksums are pinned in the lockfile. The site includes both licenses alongside the font files.
- The hosted alpha ZIP includes its own license and notices. The flight WebAssembly build uses the same Emscripten 7.0.5 and GLM toolchain. See the [deployed license files](https://georgevibing.github.io/raysynapse/viewer/NOTICES.md).

## Source and fixtures

- RaySynapse source code, shaders and examples (`engine/`, `examples/first-frame/`, `examples/model-viewer/`) are licensed under [`LICENSE`](LICENSE) (`Copyright (c) 2026 georgevibing and contributors`).
- Generated scene and rig fixtures (`examples/model-viewer/model.mjs`, `engine/assets/studio.mjs` and `engine/animation/ribbon.mjs`) are original procedural scripts authored under [`LICENSE`](LICENSE).
- The model viewer bundles original procedural models. The source archive includes the credited CC0 inputs and derivatives described above. Local `.glb` or `.pack` files opened by a user retain their original author's license.

## Stock engine CMake and runtime components

The prebuilt browser archive (`raysynapse-0.1.0-alpha.3-web.zip`) includes a `licenses/` folder at its root containing runtime notices for GLM, Emscripten, Emdawnwebgpu and linked library runtimes.

| Component | Local reference | Pinned version or build flag | Attribution pointer |
|---|---|---|---|
| GLM | `engine/CMakeLists.txt` | `1.0.3` (`SHA256=3aa4347b8f13cba882df1c7b61a6ca910c75a875c56ec3d75d7dc9ae8eac34df`) | `licenses/` in the browser ZIP, `<build>/_deps/glm-src/copying.txt` or host `glm::glm` checkout |
| Emscripten and Emdawnwebgpu | `engine/device/webgpu/CMakeLists.txt` | `--use-port=emdawnwebgpu`, `-fexceptions` (plus `-msimd128` in `engine/animation/CMakeLists.txt`) | `licenses/` in the browser ZIP, `<emsdk>/upstream/emscripten/LICENSE` and local `emdawnwebgpu` port cache for `viewer.js`, `viewer.wasm` and `.data` outputs |
| Slang shader compiler (`slangc`) | `engine/device/compile.cmake` | External build tool emitting `.dxil` (SM 6.5) or `.wgsl` (`-DWEB=1`) | Installed Slang toolchain notices (and DXC / Windows SDK notices for DXIL). `slangc` itself is not bundled |
| Windows SDK and native C++ runtimes | `engine/device/d3d12/CMakeLists.txt` | Links `d3d12`, `dxgi`, `dxguid`, `windowscodecs`, `ole32` (plus `user32` for windowed players) | Host compiler runtime and Windows SDK redistributable terms |

## Optional CMake modules (default off)

- **nlohmann/json** (`ENGINE_BUILD_EDITOR=ON` in `engine/CMakeLists.txt` or `ENGINE_MATERIAL_JSON=ON` in `engine/materials/CMakeLists.txt`) pins `3.12.0` (`SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa`). Inspect `<build>/_deps/nlohmann_json-src/LICENSE.MIT` or your installed package.
- **NVIDIA Streamline interface headers** (`ENGINE_ENABLE_STREAMLINE=ON` on Windows in `engine/device/d3d12/upscale/streamline.cmake`) pins 11 interface headers and `license.txt` from `v2.14.16` by SHA-256 and copies the notice to `licenses/streamline.txt` under the build or runtime output directory. Without this option `engine::upscale` builds SDK-free. Proprietary Streamline, DLSS and NGX DLLs are never downloaded or included and remain governed by separate NVIDIA SDK terms.

## Optional offline Node packages

Core pack writing (`engine/assets/pack.mjs`), procedural fixtures and `examples/model-viewer` scripts (`model.mjs`, `serve.mjs`) use built-in Node.js modules only.

Offline glTF compilation (`engine/assets/compile.mjs`, `engine/animation/compile.mjs` and `-DENGINE_TEST_GLTF=ON`) is optional in a source checkout and is one workflow that needs `pnpm install --frozen-lockfile`. It uses packages pinned in `package.json` and `pnpm-lock.yaml`, namely `@gltf-transform/core`, `@gltf-transform/extensions` and `@gltf-transform/functions` (`4.5.1`), `meshoptimizer` (`1.0.1`), `mikktspace` (`1.1.1`) and `pngjs` (`7.0.0`). They run offline in Node.js and are not linked into C++ or WebAssembly binaries. Inspect `node_modules/` in a source checkout before bundling any JavaScript tooling.

The optional Basis Universal KTX2 transcoder (`engine/assets/textures.mjs`) is not included or downloaded and loads only when a user passes a local directory path on the command line.

## LGPL and GPL review notes (not legal advice)

- `engine/` is MIT licensed, and stock CMake C++ dependencies (`glm`, optional `nlohmann/json` and optional Streamline interface headers) use permissive upstream licenses rather than GPL or LGPL, subject to checking each fetched archive.
- Native binaries built with GCC or MinGW-w64 link `libstdc++` and `libgcc` (GPL-3.0 with the GCC Runtime Library Exception), and Linux binaries link `glibc` (LGPL-2.1). Static linking or shipping MinGW runtime DLLs carries runtime license obligations that distributors must review.
- Emscripten browser outputs embed permissive runtime code (LLVM/libc++, musl, Emscripten glue and Emdawnwebgpu) rather than GPL or LGPL by default, subject to auditing your installed `emsdk` version.
- Audit `pnpm-lock.yaml` and `node_modules/` in a source checkout before redistributing any JavaScript packages, and check compatibility separately before combining copyleft libraries with proprietary vendor DLLs or non-permissive user `.glb` assets.

### Night Line ticket

The original [print layout](examples/night-line/ticket-ink.mjs), [model and movement](examples/night-line/ticket.py) were authored for RaySynapse on 18 December 2026 under this repository's MIT licence. The generator uses the existing IBM Plex Mono and Manrope packages and credits above, both under [SIL OFL 1.1](https://openfontlicense.org/open-font-license-official-text/). It rasterizes the text into an ink atlas. No font files are embedded in the model. Chromium, Playwright and Blender 5.1 are local authoring tools. The generated images, Blender projects, GLBs, pose observations and runtime packs remain local.
