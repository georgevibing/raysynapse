// SPDX-License-Identifier: MIT
// check.mjs --marks: the outlines of kit-check --marks (marks.hpp). baked.mjs reads its light layers.
// Limits chosen before the first run, in 8-bit codes and pixels:
//  - a pixel at least 0.75 inside a line has its colour within 2 codes, and one 0.75 outside keeps the
//    picture without the outline within 2 (6 after temporal reconstruction);
// Changed after the first run, which showed two wrong expectations and no wrong picture: a shape with one
// sample covers whole pixels, so its margin is 1.25, and an HDR window on
// Direct3D 12 blends in linear light, as its HUD does. A browser blends in display values there too.
//  - a line is as wide as asked within 0.3 pixels, averaged along each straight side;
//  - part of a card behind another one has the hidden line and fill, up to 3 pixels from the border;
//  - the fill of a moved, cut or lobed shape covers the pixels the shape covers, but for its rim.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const COLOURS = { line: [255, 127.5, 25.5], hidden: [25.5, 153, 255], other: [229.5, 229.5, 229.5], yellow: [255, 255, 0] };

const decode = (c) => (c / 255 <= 0.04045 ? c / 255 / 12.92 : ((c / 255 + 0.055) / 1.055) ** 2.4);
const encode = (v) => 255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * v ** (1 / 2.4) - 0.055);

export function checkMarks(dir) {
  const log = JSON.parse(readFileSync(join(dir, 'marks.json'), 'utf8'));
  const image = (name) => PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
  const failures = [];
  // Signed distance to a rectangle: below zero inside. Corners are round.
  const distance = ([x0, y0, x1, y1], x, y) => {
    const dx = Math.max(x0 - x, x - x1), dy = Math.max(y0 - y, y - y1);
    return dx > 0 && dy > 0 ? Math.hypot(dx, dy) : Math.max(dx, dy);
  };
  for (const { shot, plain, width, two } of log.marks) {
    const a = image(shot), b = image(plain), { width: W, height: H } = a;
    const most = /native|scale67|output|hdr/.test(shot) ? 6 : 2;
    const margin = shot.startsWith('mark-one') ? 1.25 : 0.75;
    const mix = (v, w, share) => (log.linear && shot === 'mark-hdr' ? encode(decode(v) * (1 - share) + decode(w) * share) : v * (1 - share) + w * share);
    const top = log.cover[1]; // The cover hides the hero below this row.
    let wrong = 0, first = '', seen = 0;
    for (let y = 0; y < H; ++y)
      for (let x = 0; x < W; ++x) {
        const at = (y * W + x) * 4, px = x + 0.5, py = y + 0.5;
        const hero = distance(log.hero, px, py), other = two ? distance(log.other, px, py) : 1e9;
        const near = Math.min(hero, other), before = [0, 1, 2].map((k) => b.data[at + k]);
        if (Math.abs(near) < margin || Math.abs(near - width) < margin) continue; // Edges of a line.
        if (near === hero && near < width && Math.abs(py - top) < 3) continue; // Between seen and hidden.
        let want = before;
        if (near > 0 && near < width) want = near === other ? COLOURS.other : py < top ? COLOURS.line : COLOURS.hidden;
        else if (near < 0 && near === other) want = before.map((v, k) => mix(v, COLOURS.yellow[k], 0.25));
        else if (near < 0 && py > top) want = before.map((v, k) => mix(v, COLOURS.hidden[k], 0.5));
        if (want !== before) ++seen;
        const error = Math.max(...want.map((v, k) => Math.abs(v - a.data[at + k])));
        if (error > most && !wrong++) first = `${x},${y} is ${[...a.data.subarray(at, at + 3)]}, expected ${want.map(Math.round)}`;
      }
    if (wrong) failures.push(`${shot}: ${wrong} pixels, the first at ${first}`);
    assert(seen > 2000, `${shot}: only ${seen} outlined pixels`);
    // Across the straight sides: how much of the line's colour each row or column holds.
    const share = (from, step, count, colour) => {
      let sum = 0;
      for (let i = 0; i < count; ++i) {
        const [x, y] = [from[0] + step[0] * i, from[1] + step[1] * i], at = (y * W + x) * 4;
        const axis = [0, 1, 2].map((k) => colour[k] - b.data[at + k]);
        const along = axis.reduce((t, v, k) => t + v * (a.data[at + k] - b.data[at + k]), 0) / axis.reduce((t, v) => t + v * v, 0);
        sum += along;
      }
      return sum;
    };
    const [x0, y0, x1] = log.hero.map(Math.floor), reach = Math.ceil(width) + 3;
    for (const [side, from, step] of [
      ['left', (i) => [x0 - reach, y0 + 10 + i], [1, 0]], ['right', (i) => [x1 + reach, y0 + 10 + i], [-1, 0]],
      ['top', (i) => [x0 + 10 + i, y0 - reach], [0, 1]]]) {
      let sum = 0;
      for (let i = 0; i < 40; ++i) sum += share(from(i), step, reach + 3, COLOURS.line);
      if (Math.abs(sum / 40 - width) > 0.3) failures.push(`${shot}: the ${side} line is ${(sum / 40).toFixed(2)} pixels wide, not ${width}`);
    }
  }
  for (const [shape, fill] of log.shapes) {
    const a = image(shape), b = image(fill), { width: W, height: H } = a;
    const solid = (x, y) => a.data[(y * W + x) * 4 + 1] > 100;
    let missed = 0, covered = 0;
    for (let y = 1; y < H - 1; ++y)
      for (let x = 1; x < W - 1; ++x) {
        const at = (y * W + x) * 4, want = solid(x, y);
        const got = b.data[at] > 128 && b.data[at + 1] < 128;
        covered += want;
        if (want === got) continue;
        let rim = false;
        for (let j = -1; j <= 1; ++j) for (let i = -1; i <= 1; ++i) rim ||= solid(x + i, y + j) !== want;
        missed += !rim;
      }
    assert(covered > 10000, `${shape}: covers only ${covered} pixels`);
    if (missed) failures.push(`${shape}: the fill misses or adds ${missed} pixels`);
  }
  assert.equal(failures.length, 0, `\n${failures.join('\n')}`);
  console.log(`marks: ${log.marks.length} outlines and ${log.shapes.length} shapes passed`);
}
