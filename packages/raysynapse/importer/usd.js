// The USD reader is a script of its own, downloaded with the first USD file.
import { importCodec } from './codec.js';

export async function readUsd(bytes, options) {
  const { readUsd: read } = await importCodec('usd.js', () => new URL('./codecs/usd.js', import.meta.url));
  return read(bytes, options);
}
