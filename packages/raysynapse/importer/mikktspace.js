// mikktspace is built for Node or for one kind of bundler. Its module is a download of its own here,
// because only a model with a normal map and no tangents needs it.
import * as glue from 'mikktspace/dist/module/mikktspace_module_bg.js';
import { fetchCodec } from './codec.js';
import { set } from './mikktspace-wasm.js';

let started = null, ready = false;
export const tangents = {
  missed: false, // The engine asked before start() was done.
  start() {
    return (started ??= fetchCodec('tangents.wasm', () => new URL('./codecs/tangents.wasm', import.meta.url))
      .then((bytes) => WebAssembly.instantiate(bytes, { './mikktspace_module_bg.js': glue }))
      .then(({ instance }) => { set(instance.exports); ready = true; })
      .catch((error) => { started = null; throw error; }));
  },
};
export function generateTangents(...lists) {
  if (ready) return glue.generateTangents(...lists);
  tangents.missed = true;
  throw Error('The tangent generator has not loaded yet');
}
