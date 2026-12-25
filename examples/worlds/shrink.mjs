// SPDX-License-Identifier: MIT
// Packs the download of one world after the browser build. unpack.mjs is the other half.
// Models hold records of 64 bytes for each corner, maps hold blocks of 16. gzip finds more in them
// when the same bytes of neighbouring records lie side by side, so each piece is tried in a few ways.
//   node shrink.mjs world.data
import { readFileSync, writeFileSync } from 'node:fs';
import { constants, gzipSync } from 'node:zlib';
import { pathToFileURL } from 'node:url';
import { PIECE, SIGN, STEPS, WAYS } from './unpack.mjs';

function rearrange(bytes, way) {
  const stride = WAYS[way], used = Math.floor(bytes.length / stride) * stride;
  if (stride === 1) return bytes;
  let source = bytes;
  if (way > STEPS) {
    source = Buffer.from(bytes);
    for (let i = stride; i < bytes.length; ++i) source[i] = bytes[i] - bytes[i - stride];
  }
  if (way === STEPS) {
    source = Buffer.from(bytes);
    for (let i = 0, last = 0; i < used; i += 4) {
      const next = bytes.readInt32LE(i), step = next - last | 0;
      source.writeUInt32LE((step << 1 ^ step >> 31) >>> 0, i);
      last = next;
    }
  }
  const out = Buffer.alloc(bytes.length);
  for (let s = 0, to = 0; s < stride; ++s)
    for (let from = s; from < used; from += stride) out[to++] = source[from];
  source.copy(out, used, used);
  return out;
}

export function shrink(source) {
  const ways = [], pieces = [];
  for (let from = 0; from < source.length; from += PIECE) {
    const piece = source.subarray(from, from + PIECE);
    let best = { size: Infinity };
    WAYS.forEach((_, way) => {
      const bytes = rearrange(piece, way), size = gzipSync(bytes, { level: 4 }).length;
      if (size < best.size * (way ? .995 : 1)) best = { size, way, bytes };
    });
    ways.push(best.way), pieces.push(best.bytes);
  }
  const head = Buffer.alloc(8);
  head.writeUInt32BE(SIGN, 0);
  head.writeUInt32LE(source.length, 4);
  return Buffer.concat([head, Buffer.from(ways), gzipSync(Buffer.concat(pieces), { level: constants.Z_BEST_COMPRESSION })]);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const file = process.argv[2], source = readFileSync(file);
  if (source.length < 4 || source.readUInt32BE(0) !== SIGN) {
    const made = shrink(source);
    writeFileSync(file, made);
    console.log(`${file}: ${(source.length / 1e6).toFixed(1)} MB in ${(made.length / 1e6).toFixed(1)} MB`);
  }
}
