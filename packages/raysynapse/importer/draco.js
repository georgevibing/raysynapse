// Only the decoder of draco3dgltf. Its two files download with the first model that needs them.
import { fetchCodec, importCodec } from './codec.js';

export default {
  async createDecoderModule() {
    const [{ default: create }, wasmBinary] = await Promise.all([
      importCodec('draco_decoder.js', () => new URL('./codecs/draco_decoder.js', import.meta.url)),
      fetchCodec('draco_decoder.wasm', () => new URL('./codecs/draco_decoder.wasm', import.meta.url)),
    ]);
    return create({ wasmBinary });
  },
};
