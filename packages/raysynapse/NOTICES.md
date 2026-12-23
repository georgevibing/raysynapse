# Notices

RaySynapse is under the [MIT license](https://github.com/georgevibing/raysynapse/blob/main/LICENSE). The files in `dist/` also hold parts of the projects below. Their licences are in `licenses/`.

| Where | What it holds |
| --- | --- |
| `raysynapse.wasm`, `raysynapse.js` | GLM, Emscripten, Emdawnwebgpu, musl, libc++, libc++abi, compiler-rt, libunwind and LLVM libc |
| `gltf.js`, `gltf-worker.js` | glTF Transform, property-graph, ktx-parse, meshoptimizer, mikktspace, pngjs, fflate, buffer, base64-js, ieee754, the USD file parser of three.js and the script of the Draco decoder |
| `codecs/draco_decoder.wasm` | Draco |
| `codecs/scene.wasm` | ufbx, and parts of the Emscripten runtime |
| `codecs/sky.wasm` | OpenEXR, which contains libdeflate, and parts of the Emscripten runtime |
| `codecs/basis_transcoder.wasm`, `gltf.js` | Basis Universal, which contains Zstandard |

The shaders were compiled from the RaySynapse sources with Slang.
