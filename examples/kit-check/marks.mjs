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
// For the soft holes, also chosen before their first run:
//  - every pixel shows the roof or what is behind it, within 2 codes. Nothing may be left empty;
//  - in each ring of the hole the share that is gone is that of cutaway.slang within 0.03;
//  - outside the hole nothing changes. With history a ring may miss its share by 0.06, and its pixels
//    may scatter around it by 0.12, where the dots of a single frame scatter by up to 0.5;
// Changed after that run: the grader mixed colours after the tone curve, and light mixes before it. A pane
// thins out evenly, so each of its pixels is compared, within 2 codes;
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
  // The formula of cutawayShare and cutawayAt, for a pixel of a roof that faces the camera.
  const { position, radius, softness, margin, roof, eye, forward, fov, height } = log.opening;
  const sub = (a, b) => a.map((v, k) => v - b[k]), dot = (a, b) => a.reduce((t, v, k) => t + v * b[k], 0);
  const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
  const unit = (a) => a.map((v) => v / Math.hypot(...a));
  const right = unit(cross(forward, [0, 1, 0])), up = cross(right, forward);
  const clamp = (v) => Math.min(1, Math.max(0, v));
  // Light mixes before the tone curve v / (1 + v) of toFinishedDisplay in display.slang, so take that back too.
  const light = (codes) => codes.map(decode).map((v) => v / (1 - Math.min(v, 0.999)));
  const seen = (colour) => colour.map((v) => encode(v / (1 + v))); // And forwards again.
  const share = (px, py, W, H, lens) => {
    let gap, off;
    if (lens) {
      const x = ((2 * px) / W - 1) * Math.tan(fov / 2) * (W / H), y = (1 - (2 * py) / H) * Math.tan(fov / 2);
      const ray = forward.map((v, k) => v + x * right[k] + y * up[k]), t = (roof - eye[2]) / ray[2];
      const to = ray.map((v) => v * t), sight = sub(position, eye), reach = Math.hypot(...sight), at = dot(to, sight) / reach;
      gap = reach - at;
      off = (Math.hypot(...sub(to, sight.map((v) => (v * at) / reach))) * reach) / at;
    } else {
      gap = roof - position[2];
      off = Math.hypot(((px - W / 2) * height) / H - position[0], ((H / 2 - py) * height) / H - position[1]);
    }
    if (!(gap > margin) || off >= radius) return 0;
    const edge = clamp((radius - off) / (radius * softness));
    return edge * edge * (3 - 2 * edge) * clamp((gap - margin) / Math.max(margin, 0.05));
  };
  for (const { shot, closed, gone, mode, lens } of log.holes) {
    const a = image(shot), b = image(closed), c = image(gone), { width: W, height: H } = a;
    const rings = Array.from({ length: 10 }, () => ({ count: 0, want: 0, got: 0, square: 0 }));
    let strange = 0, outside = 0, first = '';
    for (let y = 0; y < H; ++y)
      for (let x = 0; x < W; ++x) {
        const at = (y * W + x) * 4, want = share(x + 0.5, y + 0.5, W, H, lens);
        const [now, whole, behind] = [a, b, c].map((p) => [0, 1, 2].map((k) => p.data[at + k]));
        const far = (p, q) => Math.max(...p.map((v, k) => Math.abs(v - q[k])));
        const fromRoof = far(now, whole), fromBehind = far(now, behind);
        if (want === 0) {
          if (fromRoof > (mode === 'temporal' ? 6 : 2)) outside++;
          continue;
        }
        if (mode === 'dots' && Math.min(fromRoof, fromBehind) > 2 && !strange++) first = `${x},${y} is ${now}, roof ${whole}, behind ${behind}`;
        const under = light(whole), axis = sub(light(behind), under), length = dot(axis, axis);
        if (mode === 'even' && far(now, seen(under.map((v, k) => v + want * axis[k]))) > 2 && !strange++) first = `${x},${y} is ${now}, not ${want.toFixed(3)} of the way from ${whole} to ${behind}`;
        if (length < 0.002) continue; // Holes of the roof itself show the same in both.
        const got = dot(axis, sub(light(now), under)) / length;
        const ring = rings[Math.min(9, Math.floor(want * 10))];
        ring.count++; ring.want += want; ring.got += got; ring.square += (got - want) ** 2;
      }
    if (strange) failures.push(`${shot}: ${strange} pixels show neither the roof nor what is behind it in the right share, the first at ${first}`);
    if (outside > (mode === 'temporal' ? 40 : 0)) failures.push(`${shot}: ${outside} pixels outside the hole changed`);
    const most = mode === 'temporal' ? 0.06 : 0.03;
    const scatter = [];
    for (const [i, { count, want, got, square }] of rings.entries()) {
      if (count < 300) { failures.push(`${shot}: ring ${i} has only ${count} pixels`); continue; }
      if (Math.abs(want - got) / count > most) failures.push(`${shot}: ring ${i} is ${(got / count).toFixed(3)} open, not ${(want / count).toFixed(3)}`);
      scatter.push(Math.sqrt(square / count));
    }
    const worst = Math.max(...scatter);
    if (mode === 'temporal' && worst > 0.12) failures.push(`${shot}: its pixels scatter by ${worst.toFixed(3)}`);
    if (process.env.MARKS_LOG) console.log(shot, 'scatter', worst.toFixed(3), 'outside', outside);
  }
  assert.equal(failures.length, 0, `\n${failures.join('\n')}`);
  console.log(`marks: ${log.marks.length} outlines, ${log.shapes.length} shapes and ${log.holes.length} holes passed`);
}
