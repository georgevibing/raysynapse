// SPDX-License-Identifier: MIT
// Puts the download of one world together again. shrink.mjs made it.
export const SIGN = 0x52535745; // RSWE
export const PIECE = 1 << 18;   // Bytes that were rearranged together.

// How a piece was rearranged: bytes at the same place in records of so many bytes lie side by side.
// The fifth way first turned 32-bit numbers into steps from one to the next. The ways after it turned every byte into
// its step from the same byte of the record before: pixels of a sky, texels of its light, corners of a model.
export const WAYS = [1, 4, 16, 64, 4, 4, 8, 64];
export const STEPS = 4;

export function restore(bytes, way, out) {
  const stride = WAYS[way], whole = Math.floor(bytes.length / stride), used = whole * stride;
  if (stride === 1) return out.set(bytes);
  for (let s = 0, from = 0; s < stride; ++s)
    for (let to = s; to < used; to += stride) out[to] = bytes[from++];
  out.set(bytes.subarray(used), used);
  if (way > STEPS) for (let i = stride; i < out.length; ++i) out[i] += out[i - stride];
  if (way !== STEPS) return;
  const view = new DataView(out.buffer, out.byteOffset, out.byteLength);
  for (let i = 0, last = 0; i < used; i += 4) {
    const step = view.getUint32(i, true);
    last = last + (step >>> 1 ^ -(step & 1)) | 0;
    view.setInt32(i, last, true);
  }
}

export async function unpack(data) {
  const head = new DataView(data);
  if (data.byteLength < 12 || head.getUint32(0) !== SIGN) return data;
  const size = head.getUint32(4, true), count = Math.ceil(size / PIECE), ways = new Uint8Array(data, 8, count);
  const stream = new Response(new Uint8Array(data, 8 + count)).body.pipeThrough(new DecompressionStream('gzip'));
  const packed = new Uint8Array(await new Response(stream).arrayBuffer());
  if (packed.length !== size) throw new Error('The scene file is damaged. Reload the page.');
  const out = new Uint8Array(size);
  for (let i = 0; i < count; ++i) {
    const from = i * PIECE, to = Math.min(size, from + PIECE);
    restore(packed.subarray(from, to), ways[i], out.subarray(from, to));
  }
  return out.buffer;
}
