# Third-Party Notices and Attribution Pointers

This file lists first-party copyright, third-party dependencies referenced by local CMake and package files, build-time tool outputs and generated assets. All versions, hashes and paths come from verified files in this repository.

This inventory is a technical reference only. It is not legal advice and does not state that redistribution of any third-party component, runtime library, compiled shader, WebAssembly output or user asset is cleared. Actual upstream license texts are not pasted here and must be inspected from fetched caches, local toolchains or exported runtime license bundles before redistributing.

## First-party code and generated assets

The three [world flights](examples/worlds/README.md), recordings in `website/media/`, synthesized score and sound effects, and model viewer capture are original project material under the repository license. Generated concept studies guided the composition. The live flights use code-generated geometry and colours. No external textures, models, audio samples or generated images are embedded in the three flights or their recordings.

## Website components

- [Marked 18.4.2](https://github.com/markedjs/marked) (MIT) converts repository Markdown during the build.
- [Manrope](https://github.com/googlefonts/manrope) by the Manrope Project Authors and [IBM Plex Mono](https://github.com/IBM/plex) by IBM are served locally under the SIL Open Font License 1.1. Fontsource packages and checksums are pinned in the lockfile. The site includes both licenses alongside the font files.
- The hosted alpha ZIP includes its own license and notices. The flight WebAssembly build uses the same Emscripten 7.0.5 and GLM toolchain. See the [deployed license files](https://georgevibing.github.io/raysynapse/viewer/NOTICES.md).

## Source and fixtures

- RaySynapse source code, shaders and examples (`engine/`, `examples/first-frame/`, `examples/model-viewer/`) are licensed under [`LICENSE`](LICENSE) (`Copyright (c) 2026 georgevibing and contributors`).
- Generated scene and rig fixtures (`examples/model-viewer/model.mjs`, `engine/assets/studio.mjs` and `engine/animation/ribbon.mjs`) are original procedural scripts authored under [`LICENSE`](LICENSE).
- No external third-party textures, scans or pre-authored models ship in this preview. Local `.glb` or `.pack` files opened by a user retain their original author's license.

## Stock engine CMake and runtime components

The prebuilt browser archive (`raysynapse-0.1.0-alpha.2-web.zip`) includes a `licenses/` folder at its root containing runtime notices for GLM, Emscripten, Emdawnwebgpu and linked library runtimes.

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

Offline glTF compilation (`engine/assets/compile.mjs`, `engine/animation/compile.mjs` and `-DENGINE_TEST_GLTF=ON`) is optional in a source checkout and is the only workflow that needs `pnpm install --frozen-lockfile`. It uses packages pinned in `package.json` and `pnpm-lock.yaml`, namely `@gltf-transform/core`, `@gltf-transform/extensions` and `@gltf-transform/functions` (`4.5.1`), `meshoptimizer` (`1.0.1`), `mikktspace` (`1.1.1`) and `pngjs` (`7.0.0`). They run offline in Node.js and are not linked into C++ or WebAssembly binaries. Inspect `node_modules/` in a source checkout before bundling any JavaScript tooling.

The optional Basis Universal KTX2 transcoder (`engine/assets/textures.mjs`) is not included or downloaded and loads only when a user passes a local directory path on the command line.

## LGPL and GPL review notes (not legal advice)

- `engine/` is MIT licensed, and stock CMake C++ dependencies (`glm`, optional `nlohmann/json` and optional Streamline interface headers) use permissive upstream licenses rather than GPL or LGPL, subject to checking each fetched archive.
- Native binaries built with GCC or MinGW-w64 link `libstdc++` and `libgcc` (GPL-3.0 with the GCC Runtime Library Exception), and Linux binaries link `glibc` (LGPL-2.1). Static linking or shipping MinGW runtime DLLs carries runtime license obligations that distributors must review.
- Emscripten browser outputs embed permissive runtime code (LLVM/libc++, musl, Emscripten glue and Emdawnwebgpu) rather than GPL or LGPL by default, subject to auditing your installed `emsdk` version.
- Audit `pnpm-lock.yaml` and `node_modules/` in a source checkout before redistributing any JavaScript packages, and check compatibility separately before combining copyleft libraries with proprietary vendor DLLs or non-permissive user `.glb` assets.
