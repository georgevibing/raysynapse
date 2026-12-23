// Only the decoder of draco3dgltf, with its .wasm file beside this script.
import createDecoder from 'draco3dgltf/draco_decoder_gltf_nodejs.js';
import { fetchCodec } from './codec.js';

export default {
  createDecoderModule: async () => createDecoder({ wasmBinary: await fetchCodec('draco_decoder.wasm', () => new URL('./codecs/draco_decoder.wasm', import.meta.url)) }),
};
