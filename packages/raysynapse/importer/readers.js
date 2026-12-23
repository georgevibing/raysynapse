// The compiled readers of packages/readers, downloaded when a file needs them.
import { fetchCodec } from './codec.js';

const files = {
  'scene.wasm': () => new URL('./codecs/scene.wasm', import.meta.url),
  'sky.wasm': () => new URL('./codecs/sky.wasm', import.meta.url),
};
export const wasm = (name) => fetchCodec(name, files[name]);
