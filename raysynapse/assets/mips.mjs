import assert from 'node:assert/strict';
import { checksum } from './cluster-pack.mjs';

// Streamed images. The file with the model keeps their last mip levels, at most TAIL texels wide. The larger ones are
// in the .pages file beside it, each contiguous. The MIPS chunk of a SCENE002 pack or a LEVEL001 file holds their
// positions, version 1:
//   uint32 images, and for each of them
//     uint32 image                    its number in the file, from low to high
//     uint32 width, height, levels    of the whole image
//     uint32 away                     how many of its first levels are in the other file
//     uint32 kinds                    1, or 2 when the same levels follow once more as BC7 blocks
//     kinds x away x (uint32[2], uint32, uint32), the word of that file where the level starts, its words and its checksum
// Universal blocks (UASTC) fit every device, but the conversion for a desktop GPU takes 10 ms for each MiB. Images with
// those therefore also have BC7. A player reads one of the two.
// The chunk is required, because a reader without it would draw only the last levels.
// raysynapse/render/mips.hpp reads it.
export const MIPS_TAG = 'MIPS', MIPS_VERSION = 1, TAIL = 128, LEAST = 512;

// Number of levels of an image that go to the .pages file. A small image stays whole. Every level that can become the
// first of a GPU texture needs block-aligned sides.
export function levelsAway({ width, height, mips }) {
  if (Math.max(width, height) < LEAST) return 0;
  let away = 0;
  while (away + 1 < mips.length && Math.max(width >> away, height >> away) > TAIL &&
    (width >> (away + 1)) % 4 === 0 && (height >> (away + 1)) % 4 === 0 && (height >> (away + 1)) > 0 && (width >> (away + 1)) > 0) ++away;
  return away;
}
// Moves the first levels of an image to a PagesFile. Returns the remaining image and its record for the chunk, or null
// for an image that stays whole.
export function streamImage(image, pages) {
  const away = levelsAway(image);
  if (!away) return null;
  const move = (mips) => mips.map((mip) => {
    assert.equal(mip.byteLength % 4, 0, 'The size of a mip level must be a multiple of 4 bytes');
    const words = new Uint32Array(mip.byteLength / 4);
    new Uint8Array(words.buffer).set(new Uint8Array(mip.buffer, mip.byteOffset, mip.byteLength));
    const level = { at: pages.first, words: words.length, sum: checksum(words) };
    pages.add([words]);
    return level;
  });
  const { bc7, ...tail } = image;
  assert(!bc7 || bc7.length === away, 'BC7 data must cover every mip level that moves to the .pages file');
  return {
    tail: { ...tail, width: image.width >> away, height: image.height >> away, mips: image.mips.slice(away) },
    record: { width: image.width, height: image.height, levels: image.mips.length, away, kinds: [move(image.mips.slice(0, away)), ...(bc7 ? [move(bc7)] : [])] },
  };
}
// The chunk for these records, each with the number of its image. Null for none.
export function mipSection(records) {
  if (!records.length) return null;
  const words = [records.length];
  for (const { image, width, height, levels, away, kinds } of records) {
    words.push(image, width, height, levels, away, kinds.length);
    for (const { at, words: size, sum } of kinds.flat()) words.push(at % 2 ** 32, Math.floor(at / 2 ** 32), size, sum);
  }
  return { tag: MIPS_TAG, version: MIPS_VERSION, flags: 1, bytes: new Uint8Array(Uint32Array.from(words).buffer) };
}
