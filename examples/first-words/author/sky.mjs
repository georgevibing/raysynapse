// SPDX-License-Identifier: MIT
// The sky of Salt Flats at half the resolution, 5 MB instead of 19. Behind the character it is out of focus.
//
//   node examples/first-words/author/sky.mjs examples/worlds/flats/evening.hdr out/evening.hdr
import { readFileSync, writeFileSync } from 'node:fs';
import { rows } from '../../worlds/flats/author/rows.mjs';

const [from, to] = process.argv.slice(2), whole = rows(readFileSync(from));
const [text, , high, wide] = /^[\s\S]*?\n\n(-Y (\d+) \+X (\d+)\n)/.exec(whole.subarray(0, 1024).toString('latin1'));
const width = Number(wide), height = Number(high), at = (x, y) => text.length + (y * width + x) * 4;
const out = Buffer.alloc((width / 2) * (height / 2) * 4);
for (let y = 0; y < height; y += 2)
  for (let x = 0; x < width; x += 2) {
    // Three numbers share the power of two in the fourth. The mean is taken of the light itself.
    const mean = [0, 0, 0];
    for (const p of [at(x, y), at(x + 1, y), at(x, y + 1), at(x + 1, y + 1)])
      if (whole[p + 3]) for (let c = 0; c < 3; ++c) mean[c] += (whole[p + c] + 0.5) * 2 ** (whole[p + 3] - 136) / 4;
    const most = Math.max(...mean), to = (y / 2 * (width / 2) + x / 2) * 4;
    if (most < 1e-32) continue;
    const power = Math.floor(Math.log2(most)) + 1;
    for (let c = 0; c < 3; ++c) out[to + c] = Math.min(255, Math.floor(mean[c] * 2 ** (8 - power)));
    out[to + 3] = power + 128;
  }
writeFileSync(to, Buffer.concat([Buffer.from(text.replace(/-Y \d+ \+X \d+/, `-Y ${height / 2} +X ${width / 2}`), 'latin1'), out]));
