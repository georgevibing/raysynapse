// SPDX-License-Identifier: MIT
// Baked light drawn by kit-check --baked (baked.hpp), against the values its baked.json lists.
// Body shade (--shade, shade.hpp, shade.json) uses the same shots and readings, and blended panes
// (--panes, panes.hpp, panes.json) the same pairs of equal pictures. A sky picture (--sky, sky.hpp,
// sky.json) uses both.
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const W = 960, H = 540;
// Measured shots hold the top 24 bits of a binary32 per pixel (Effects::measurement exposed).
const word = new DataView(new ArrayBuffer(4));
export const sample = (img, [x, y]) => {
  let sum = 0;
  for (let dy = -1; dy <= 1; ++dy)
    for (let dx = -1; dx <= 1; ++dx) {
      const i = ((Math.floor(y) + dy) * W + Math.floor(x) + dx) * 4;
      word.setUint32(0, ((img[i] << 24) | (img[i + 1] << 16) | (img[i + 2] << 8)) >>> 0);
      sum += word.getFloat32(0);
    }
  return sum / 9;
};

export async function capture(serve, player, out, kind = 'baked') {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: W, height: H }, deviceScaleFactor: 1 });
    await open(page, `?${kind}`);
    console.log(kind, JSON.stringify(await page.evaluate(() => window.ready)));
    const { shots } = JSON.parse(await page.evaluate(() => window.shotLog()));
    for (const [i, name] of shots.entries()) {
      await page.evaluate((shot) => window.draw(shot), i);
      writeFileSync(join(out, `${name}.png`), await page.locator('#view').screenshot());
    }
    writeFileSync(join(out, `${kind}.json`), await page.evaluate(() => window.shotLog()));
  } finally {
    await close();
  }
}

// Single readings at the edge of a shadow may stray by chance. Together they must not lean to either side.
export function checkEdges(dir, kind) {
  const log = JSON.parse(readFileSync(join(dir, `${kind}.json`), 'utf8')), images = {}, errors = {};
  const image = (name) => images[name] ??= PNG.sync.read(readFileSync(join(dir, `${name}.png`))).data;
  for (const r of log.reads)
    if (r.note === 'edge of a shadow') (errors[r.shot] ??= []).push(sample(image(r.shot), r.at) / sample(image(r.of), r.at) - r.value);
  for (const [shot, list] of Object.entries(errors)) {
    const mean = list.reduce((sum, e) => sum + e, 0) / list.length;
    console.log(`${shot}: ${list.length} readings at edges, ${(100 * mean).toFixed(2)}% of the light too much on average`);
    assert(Math.abs(mean) <= 0.02, `${shot}: the edges of shadows are ${mean > 0 ? 'too light' : 'too dark'}`);
  }
}

// A smaller picture of the same shape has as many lit pixels in proportion.
export function check(dir, kind = 'baked', [width, height] = [W, H]) {
  const log = JSON.parse(readFileSync(join(dir, `${kind}.json`), 'utf8'));
  const images = new Map();
  const image = (name, lines = height) => {
    if (!images.has(name)) {
      const png = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
      assert.deepEqual([png.width, png.height], [lines * width / height, lines]);
      images.set(name, png.data);
    }
    return images.get(name);
  };
  const failures = [];
  for (const [a, b, most, edges = 0, { lines, turned } = {}] of log.equal) {
    // `edges` channels may stray further: the smoothed edges of a picture that was copied before it was finished.
    // A `turned` picture was drawn upside down, from its last pixel to its first.
    const [x, y] = [image(a, lines), image(b, lines)];
    let worst = 0, lit = 0, strays = 0;
    for (let i = 0; i < x.length; ++i) {
      const off = Math.abs(x[i] - y[turned ? y.length - 4 - i + 2 * (i % 4) : i]);
      worst = Math.max(worst, off);
      if (off > most) ++strays;
      if (i % 4 === 1 && x[i] > 40) ++lit;
    }
    assert(lit * W * H > 50000 * (x.length / 4), `${a}: only ${lit} lit pixels`);
    if (strays > edges) failures.push(`${a} and ${b} differ by ${worst} codes, ${strays} channels by more than ${most}`);
  }
  for (const r of log.reads) {
    // A reference is another shot at the same place, one of its patches, or a sum of shares.
    let scale = 1;
    if (r.of) {
      scale = r.of.split('+').reduce((sum, term) => {
        const [name, factor = '1'] = term.split('*').reverse();
        const [shot, patch] = name.split('@');
        const at = patch === undefined ? r.at : r.shot === 'mirror' ? log.reads.find((q) => q.shot === 'mirror').at
          : log.patches[patch];
        return sum + Number(factor) * sample(image(shot), at);
      }, 0);
      assert(scale > 0.01, `${r.shot}: dark reference ${r.of}`);
    }
    const got = sample(image(r.shot), r.at), want = r.value * scale;
    const error = Math.abs(got - want) / (r.value ? want : 1);
    if (!(error <= r.tolerance))
      failures.push(`${r.shot}: ${r.note} reads ${got.toFixed(4)}, expected ${want.toFixed(4)} within ${r.tolerance}`);
  }
  for (const r of log.refusals)
    if (!r.message.includes(r.expected)) failures.push(`${r.case}: expected "${r.expected}", got "${r.message}"`);
  if (kind !== 'panes' && kind !== 'sky' && kind !== 'behind' && kind !== 'kept') assert(log.refusals.length >= 6, 'refusals missing');
  assert.equal(failures.length, 0, `\n${failures.join('\n')}`);
  console.log(`${kind}: ${log.reads.length} readings, ${log.equal.length} equal pairs and ${log.refusals.length} refusals passed`);
}
