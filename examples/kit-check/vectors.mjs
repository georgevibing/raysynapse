// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const names = ['rigid', 'walk', 'crowd', 'stream', 'material'];
const width = 960, height = 540, limit = .25;
const address = (x, y) => 4 * (width * y + x);

export async function capture(serve, player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
    await open(page, '?vectors');
    console.log('vectors', JSON.stringify(await page.evaluate(() => window.ready)));
    for (const [step, name] of names.entries()) {
      for (let frame = 0; frame < 4; ++frame) {
        const { json, png } = await page.evaluate(([s, f]) => window.vectorFrame(s, f), [step, frame]);
        const stem = join(out, name + '-' + frame);
        writeFileSync(stem + '.json', json);
        writeFileSync(stem + '.png', Buffer.from(png, 'base64'));
      }
    }
    assert.deepEqual(await page.evaluate(() => window.errors), []);
  } finally { await close(); }
}

// Finish::debug 2 encodes previous offset in pixels. The two 8-bit
// components introduce at most sqrt(2)*16/255 px Euclidean error.
function decode(data, i) {
  assert(data[i] > 0 && data[i] < 255 && data[i + 1] > 0 && data[i + 1] < 255,
    'velocity sample missing or outside the diagnostic range');
  return [(data[i] / 255 - .5) * 32, (data[i + 1] / 255 - .5) * 32];
}

// Debug 2 shows uncovered pixels as black. A covered pixel's own motion
// can saturate after a seek. That vector goes back one frame too far.
function requireCoverage(data, u, v) {
  assert(u >= 0 && v >= 0 && u < width && v < height, 'reprojection left the previous image');
  const i = address(Math.floor(u), Math.floor(v));
  assert(data[i] || data[i + 1] || data[i + 2], 'reprojection landed on the previous sky');
}

export function check(out) {
  const report = {};
  for (const name of names) {
    const result = { maximum: 0, zero: 0, reversed: 0, samples: 0, moving: 0 };
    const actors = new Set();
    let previous;
    for (let frame = 0; frame < 4; ++frame) {
      const stem = join(out, name + '-' + frame);
      // The rigid pan has constant velocity. Its frame-one projection grid
      // remains valid on every later frame.
      const projection = name === 'rigid' && frame > 1 ? join(out, 'rigid-1') : stem;
      const points = JSON.parse(readFileSync(projection + '.json'));
      const image = PNG.sync.read(readFileSync(stem + '.png'));
      assert.deepEqual([image.width, image.height], [width, height]);
      const { data } = image;
      if (name === 'stream' && frame >= 2) {
        // History debug 4. The left draw moves continuously. The right
        // draw changed pages on frame 2 and must warm again on frame 3.
        const dropped = (x, y) => {
          const i = address(x, y);
          assert(data[i] > 0, 'history check landed on the sky');
          return data[i] > 180 && data[i + 1] < 70 && data[i + 2] < 80;
        };
        for (let y = 250; y < 290; ++y) {
          assert(!dropped(280, y), 'stream edit reset an unrelated draw');
          assert.equal(dropped(680, y), frame === 2, 'same-depth swap was reused or did not recover');
        }
        continue;
      }
      if (frame) {
        assert(points.length > 100, name + ' lacks an interior projection');
        for (const [x, y, px, py] of points) {
          const [dx, dy] = decode(data, address(x, y));
          // Verify that the observed vector lands on the previous object.
          const u = x + .5, v = y + .5;
          requireCoverage(previous, px, py);
          requireCoverage(previous, u + dx, v + dy);
          const error = (factor) => Math.hypot(u + factor * dx - px, v + factor * dy - py);
          const distance = error(1);
          if (distance > result.maximum) {
            result.maximum = distance;
            result.worst = { frame, x, y, px, py, dx, dy };
          }
          result.zero = Math.max(result.zero, error(0));
          result.reversed = Math.max(result.reversed, error(-1));
          ++result.samples;
          if (error(0) > limit) {
            ++result.moving;
            actors.add(Math.floor(x / (width / 4)));
          }
        }
      }
      previous = data;
    }
    console.log(name, JSON.stringify(result));
    if (name === 'crowd') assert.equal(actors.size, 4, 'four independently moving actors');
    assert(result.moving > 100 && result.zero > limit && result.reversed > limit, name + ' missed controls');
    report[name] = result;
  }
  writeFileSync(join(out, 'vectors.json'), JSON.stringify(report, null, 2));
  for (const [name, result] of Object.entries(report))
    assert(result.maximum <= limit, name + ' exceeds 0.25 px at ' + JSON.stringify(result.worst));
}
