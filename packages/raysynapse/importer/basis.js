// raysynapse/assets/basis.mjs with the pinned transcoder of the package instead of a download to disk.
export { BASIS, encodeMipTwice, encodeUastcMip, inspectKtx2Header } from '../../../raysynapse/assets/basis.mjs';
import { fetchCodec, importCodec } from './codec.js';

let made;
export function ensureBasisTranscoder() {
  made ??= (async () => {
    const [{ default: create }, wasmBinary] = await Promise.all([
      importCodec('basis_transcoder.js', () => new URL('./codecs/basis_transcoder.js', import.meta.url)),
      fetchCodec('basis_transcoder.wasm', () => new URL('./codecs/basis_transcoder.wasm', import.meta.url)),
    ]);
    const basis = await create({ wasmBinary, print() {}, printErr() {} });
    basis.initializeBasis();
    return basis;
  })().catch((error) => {
    made = undefined;
    if (error instanceof EvalError || /unsafe-eval|Content Security Policy/i.test(error?.message))
      throw Error('KTX2 textures need script-src \'unsafe-eval\' in the content security policy of this page. Export PNG, JPEG or WebP instead');
    throw error;
  });
  return made;
}
export const ensureBasisEncoder = () => { throw Error('Textures are compressed ahead of time, with node raysynapse/animation/model.mjs'); };
