// engine/assets/basis.mjs with the pinned transcoder of the package instead of a download to disk.
export { BASIS, encodeUastcMip, inspectKtx2Header } from '../../../engine/assets/basis.mjs';
import create from 'basis_transcoder';
import { fetchCodec } from './codec.js';

let made;
export function ensureBasisTranscoder() {
  made ??= (async () => {
    const wasmBinary = await fetchCodec('basis_transcoder.wasm', () => new URL('./codecs/basis_transcoder.wasm', import.meta.url));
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
export const ensureBasisEncoder = () => { throw Error('Textures are compressed ahead of time, with node engine/animation/model.mjs'); };
