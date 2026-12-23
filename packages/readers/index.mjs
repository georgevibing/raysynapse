// SPDX-License-Identifier: MIT
// The compiled readers as two functions. build.mjs makes the .wasm files from scene.cpp and sky.c.
//   readScene(bytes, { materials, linear })   FBX or OBJ as { json, bin }, see scene.cpp
//   readUsd(bytes, { name, read })            USD as { json, bin }, see usd.mjs
//   readSky(bytes)                            OpenEXR as { width, height, data }, linear RGB floats
import { wasm } from './wasm.mjs';

export { readUsd } from './usd.mjs';

const compiled = new Map();
// Files are read from memory, so the calls for files on a disk always fail.
const none = () => 52;
const imports = {
  env: { emscripten_notify_memory_growth() {}, __syscall_renameat: none, __syscall_unlinkat: none },
  wasi_snapshot_preview1: { fd_close: none, fd_pread: none, fd_write: none, fd_seek: none, proc_exit() { throw Error('The reader stopped'); } },
};

// Every file gets its own instance, so its memory is free again afterwards.
async function open(name) {
  if (!compiled.has(name)) compiled.set(name, wasm(name).then((bytes) => WebAssembly.compile(bytes)));
  const module = await compiled.get(name).catch((error) => {
    compiled.delete(name);
    throw error;
  });
  const { exports } = await WebAssembly.instantiate(module, imports);
  exports._initialize();
  const heap = (at, size) => new Uint8Array(exports.memory.buffer, at, size);
  return {
    ...exports,
    put(bytes) {
      const at = exports.take(bytes.length || 1) >>> 0;
      if (!at) throw Error('The file needs more memory than there is');
      heap(at, bytes.length).set(bytes);
      return at;
    },
    answerBytes: (which) => heap(exports.answer(which) >>> 0, exports.answerSize(which)).slice(),
    answerText: (which) => new TextDecoder().decode(heap(exports.answer(which) >>> 0, exports.answerSize(which)).slice()),
  };
}

export async function readScene(bytes, { materials = new Uint8Array(), linear = false } = {}) {
  const reader = await open('scene.wasm');
  if (reader.convert(reader.put(bytes), bytes.length, reader.put(materials), materials.length, Number(linear))) throw Error(reader.answerText(2));
  return { json: JSON.parse(reader.answerText(0)), bin: reader.answerBytes(1) };
}

export async function readSky(bytes) {
  const reader = await open('sky.wasm');
  if (reader.convert(reader.put(bytes), bytes.length)) throw Error(reader.answerText(1));
  const data = new Float32Array(reader.answerBytes(0).buffer);
  // Light has no negative or endless amounts. The largest half float stands for the sun.
  for (let i = 0; i < data.length; ++i) if (!(data[i] >= 0 && data[i] <= 65504)) data[i] = data[i] > 65504 ? 65504 : 0;
  return { width: reader.pictureWidth(), height: reader.pictureHeight(), data };
}
