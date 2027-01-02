// SPDX-License-Identifier: MIT
// Detects image formats by their first bytes, and decodes TGA and BMP, which neither the decoder for Node nor every
// browser reads.

const KINDS = [
  ['image/png', [0x89, 0x50, 0x4e, 0x47]], ['image/jpeg', [0xff, 0xd8, 0xff]], ['image/ktx2', [0xab, 0x4b, 0x54, 0x58, 0x20, 0x32]],
  ['image/bmp', [0x42, 0x4d]], ['image/vnd.adobe.photoshop', [0x38, 0x42, 0x50, 0x53]], ['image/vnd-ms.dds', [0x44, 0x44, 0x53, 0x20]],
  ['image/tiff', [0x49, 0x49, 0x2a, 0]], ['image/tiff', [0x4d, 0x4d, 0, 0x2a]], ['image/gif', [0x47, 0x49, 0x46, 0x38]], ['image/x-exr', [0x76, 0x2f, 0x31, 0x01]],
];
export function pictureType(bytes, name = '') {
  const starts = (mark, at = 0) => mark.every((byte, i) => bytes[at + i] === byte);
  const text = (at) => String.fromCharCode(...bytes.subarray(at, at + 4));
  if (text(0) === 'RIFF' && text(8) === 'WEBP') return 'image/webp';
  if (text(4) === 'ftyp' && ['avif', 'avis'].includes(text(8))) return 'image/avif';
  const known = KINDS.find(([, mark]) => starts(mark));
  if (known) return known[0];
  // TGA has no signature, so the header fields are validated instead.
  const depth = bytes[16];
  if (bytes.length > 18 && bytes[1] <= 1 && [1, 2, 3, 9, 10, 11].includes(bytes[2]) && [8, 15, 16, 24, 32].includes(depth) && (/\.tga$/i.test(name) || !name)) return 'image/x-tga';
  return null;
}

const damaged = () => Error('The picture is damaged');
function sized(width, height, bytes) {
  // Run-length encoding: one byte of a file holds at most 128 pixels.
  if (!width || !height || width > 16384 || height > 16384 || width * height > bytes.length * 128) throw damaged();
  return new Uint8Array(width * height * 4);
}

export function readTga(bytes) {
  if (bytes.length < 18) throw damaged();
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const kind = bytes[2] & 7, packed = bytes[2] > 8, width = view.getUint16(12, true), height = view.getUint16(14, true), depth = bytes[16], flags = bytes[17];
  const size = Math.ceil(depth / 8), out = sized(width, height, bytes), count = width * height;
  const first = view.getUint16(3, true), colours = view.getUint16(5, true), entry = Math.ceil(bytes[7] / 8);
  let at = 18 + bytes[0];
  const palette = at;
  if (bytes[1]) at += colours * entry;
  const alpha = (flags & 15) > 0;
  const colour = (from, bits, to) => {
    if (from + Math.ceil(bits / 8) > bytes.length) throw damaged();
    if (bits === 8) return out.fill(bytes[from], to, to + 3).fill(255, to + 3, to + 4);
    if (bits < 24) {
      const word = view.getUint16(from, true);
      for (let c = 0; c < 3; ++c) out[to + c] = Math.round((((word >> (10 - 5 * c)) & 31) * 255) / 31);
      return (out[to + 3] = alpha && bits === 16 ? (word >> 15) * 255 : 255);
    }
    out[to] = bytes[from + 2];
    out[to + 1] = bytes[from + 1];
    out[to + 2] = bytes[from];
    return (out[to + 3] = bits === 32 && alpha ? bytes[from + 3] : 255);
  };
  let left = 0, repeat = false;
  for (let i = 0; i < count; ++i) {
    if (packed && !left) {
      const head = bytes[at++];
      if (head === undefined) throw damaged();
      repeat = head > 127;
      left = (head & 127) + 1;
    }
    const x = i % width, y = (i / width) | 0;
    const to = ((flags & 32 ? y : height - 1 - y) * width + (flags & 16 ? width - 1 - x : x)) * 4;
    if (kind === 1) colour(palette + ((size === 2 ? view.getUint16(at, true) : bytes[at]) - first) * entry, bytes[7], to);
    else colour(at, depth, to);
    if (!packed) at += size;
    else if (!--left || !repeat) at += size;
  }
  return { width, height, data: out };
}

export function readBmp(bytes) {
  if (bytes.length < 54) throw damaged();
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const start = view.getUint32(10, true), header = view.getUint32(14, true), width = view.getInt32(18, true), high = view.getInt32(22, true);
  const depth = view.getUint16(28, true), packing = view.getUint32(30, true), height = Math.abs(high);
  if (![8, 24, 32].includes(depth) || ![0, 3].includes(packing)) throw Error('Only BMP pictures with 8, 24 or 32 bits and no compression are read');
  const row = Math.ceil((width * depth) / 32) * 4, out = sized(width, height, bytes);
  if (start + row * height > bytes.length) throw damaged();
  for (let y = 0; y < height; ++y)
    for (let x = 0; x < width; ++x) {
      let from = start + (high > 0 ? height - 1 - y : y) * row + (x * depth) / 8;
      if (depth === 8) from = 14 + header + bytes[from] * 4;
      const to = (y * width + x) * 4;
      out[to] = bytes[from + 2];
      out[to + 1] = bytes[from + 1];
      out[to + 2] = bytes[from];
      out[to + 3] = depth === 32 && packing === 3 ? bytes[from + 3] : 255;
    }
  return { width, height, data: out };
}
