// SPDX-License-Identifier: MIT
// Writes a Radiance picture with plain rows. In the repository its rows are packed in runs, and a download of
// packed rows is a third larger, because shrink.mjs cannot see the pixels in them.
//
//   node examples/worlds/flats/author/rows.mjs evening.hdr out/evening.hdr
import { readFileSync, writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

export function rows(bytes) {
  const size = /\n\n-Y (\d+) \+X (\d+)\n/.exec(bytes.subarray(0, 1024).toString('latin1'));
  if (!size) throw new Error('This is not a Radiance picture whose rows start at the top left');
  const [height, width] = [Number(size[1]), Number(size[2])], start = size.index + size[0].length, out = Buffer.alloc(start + width * height * 4);
  bytes.copy(out, 0, 0, start);
  for (let y = 0, at = start; y < height; ++y) {
    const row = start + y * width * 4;
    if (bytes[at] !== 2 || bytes[at + 1] !== 2 || bytes.readUInt16BE(at + 2) !== width) throw new Error(`Row ${y} is not packed in runs`);
    at += 4;
    for (let channel = 0; channel < 4; ++channel)
      for (let x = 0; x < width;) {
        const count = bytes[at++], same = count > 128, end = x + (same ? count - 128 : count);
        if (!count || end > width || at >= bytes.length) throw new Error(`Row ${y} is damaged`);
        for (; x < end; ++x) out[row + x * 4 + channel] = same ? bytes[at] : bytes[at++];
        if (same) ++at;
      }
    if (y === height - 1 && at !== bytes.length) throw new Error('There is more in the file than its rows');
  }
  return out;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [source, target] = process.argv.slice(2);
  if (!target) throw new Error('Usage: node rows.mjs packed.hdr plain.hdr');
  writeFileSync(target, rows(readFileSync(source)));
}
