# Notices

RaySynapse is under the [MIT license](https://github.com/georgevibing/raysynapse/blob/main/LICENSE). The files in `dist/` also hold parts of the projects below. Their licences are in `licenses/`.

| Where | What it holds |
| --- | --- |
| `raysynapse.wasm`, `raysynapse.js` | GLM, Emscripten, Emdawnwebgpu, musl, libc++, libc++abi, compiler-rt, libunwind and LLVM libc |
| `raysynapse-sound.wasm`, `raysynapse-sound.js` | stb_vorbis, dr_mp3, a table made from the SADIE II database of the University of York, GLM, Emscripten, musl, libc++, libc++abi, compiler-rt, libunwind and LLVM libc |
| `raysynapse-navigation.wasm`, `raysynapse-navigation.js` | Recast Navigation in a changed form, GLM, Emscripten, musl, libc++, libc++abi, compiler-rt, libunwind and LLVM libc |
| `raysynapse-physics.wasm`, `raysynapse-physics.js` | Jolt Physics, GLM, Emscripten, musl, libc++, libc++abi, compiler-rt, libunwind and LLVM libc |
| `raysynapse-input`, `raysynapse-save`, `raysynapse-animation` and `raysynapse-particles`, each as `.wasm` and `.js` | GLM, Emscripten, musl, libc++, libc++abi, compiler-rt, libunwind and LLVM libc |
| `gltf.js`, `gltf-worker.js` | glTF Transform, property-graph, ktx-parse, meshoptimizer, mikktspace, pngjs and fflate |
| `codecs/tangents.wasm` | mikktspace |
| `codecs/usd.js` | The USD file parser of three.js |
| `codecs/draco_decoder.js`, `codecs/draco_decoder.wasm` | Draco |
| `codecs/scene.wasm` | ufbx, and parts of the Emscripten runtime |
| `codecs/sky.wasm` | OpenEXR, which contains libdeflate, and parts of the Emscripten runtime |
| `codecs/basis_transcoder.js`, `codecs/basis_transcoder.wasm` | Basis Universal, which contains Zstandard |

The shaders were compiled from the RaySynapse sources with Slang. The contact shadows follow Screen Space Shadows by Bend Studio.
