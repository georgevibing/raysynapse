// SPDX-License-Identifier: MIT
// Checks for volumetric fog (fog.hpp). kit-check --fog writes the shots and fog.json, which
// lists every check with its reference and limit. The limits were fixed before the first run.
// A check marked control runs on a shot made to fail it, and must fail.
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const W = 960, H = 540;
const images = new Map();
const image = (dir, shot) => {
  const key = join(dir, shot);
  if (!images.has(key)) {
    const png = PNG.sync.read(readFileSync(join(dir, `${shot}.png`)));
    if (png.width !== W || png.height !== H) throw Error(`${shot}: ${png.width}x${png.height}`);
    images.set(key, png.data);
  }
  return images.get(key);
};
// Measured shots hold the top 24 bits of a binary32 per pixel (Effects::measurement exposed).
const word = new DataView(new ArrayBuffer(4));
const decode = (img, x, y) => {
  const i = (y * W + x) * 4;
  word.setUint32(0, ((img[i] << 24) | (img[i + 1] << 16) | (img[i + 2] << 8)) >>> 0);
  return word.getFloat32(0);
};
const at = (img, [x, y]) => {
  let sum = 0;
  for (let dy = -1; dy <= 1; ++dy)
    for (let dx = -1; dx <= 1; ++dx) sum += decode(img, Math.round(x) + dx, Math.round(y) + dy);
  return sum / 9;
};
const row = (img, x, y) => (decode(img, x, y - 1) + decode(img, x, y) + decode(img, x, y + 1)) / 3;

// Largest mean difference in SDR codes over 8x8 blocks inside rows and columns. With c and d,
// the difference of a - c from b - d: what the fog adds, without the scene's own difference.
function blocks(a, b, rows, columns = [0, W], c = null, d = null) {
  let worst = 0;
  const [y0, y1] = rows.map(Math.round), [x0, x1] = columns.map(Math.round);
  for (let by = Math.max(0, y0); by + 8 <= Math.min(H, y1); by += 8)
    for (let bx = Math.max(0, x0); bx + 8 <= Math.min(W, x1); bx += 8)
      for (let ch = 0; ch < 3; ++ch) {
        let sum = 0;
        for (let y = by; y < by + 8; ++y)
          for (let x = bx; x < bx + 8; ++x) {
            const i = (y * W + x) * 4 + ch;
            sum += a[i] - b[i] - (c ? c[i] - d[i] : 0);
          }
        worst = Math.max(worst, Math.abs(sum / 64));
      }
  return worst;
}

// The largest 8x8 mean difference of a from b over the blocks where the twins without fog, c
// and d, differ by at most half a code in every channel: the fog's own figure away from the scene's.
function away(a, b, c, d) {
  let worst = 0, kept = 0, total = 0;
  for (let by = 0; by + 8 <= H; by += 8)
    for (let bx = 0; bx + 8 <= W; bx += 8) {
      const mean = (x, y) => {
        const m = [0, 0, 0];
        for (let yy = by; yy < by + 8; ++yy)
          for (let xx = bx; xx < bx + 8; ++xx)
            for (let ch = 0; ch < 3; ++ch) { const i = (yy * W + xx) * 4 + ch; m[ch] += (x[i] - y[i]) / 64; }
        return m;
      };
      ++total;
      if (Math.max(...mean(c, d).map(Math.abs)) > .5) continue;
      ++kept;
      worst = Math.max(worst, ...mean(a, b).map(Math.abs));
    }
  return { worst, share: kept / total };
}

// Standard deviation of each pixel channel over a series of SDR shots.
function deviations(dir, names) {
  const series = names.map((shot) => image(dir, shot));
  const n = series.length, stds = new Float64Array(W * H * 3);
  for (let p = 0; p < W * H; ++p)
    for (let ch = 0; ch < 3; ++ch) {
      let s = 0, s2 = 0;
      for (const img of series) { const v = img[p * 4 + ch]; s += v; s2 += v * v; }
      const mean = s / n;
      stds[p * 3 + ch] = Math.sqrt(Math.max(0, s2 / n - mean * mean));
    }
  return stds;
}

const quantile = (values, q) => {
  const sorted = Float64Array.from(values).sort();
  return sorted[Math.min(sorted.length - 1, Math.floor(q * sorted.length))];
};

function measure(dir, c) {
  switch (c.kind) {
    case 'value': {
      const got = at(image(dir, c.shot), c.px);
      const error = Math.abs(got / c.expected - 1);
      return { pass: error <= c.tolerance, text: `${got.toPrecision(5)} against ${c.expected.toPrecision(5)}, ` +
        `${(100 * error).toFixed(2)}% (limit ${100 * c.tolerance}%)`, number: error };
    }
    case 'ratio': {
      const img = image(dir, c.shot), beam = at(img, c.beam), beside = at(img, c.beside);
      const ratio = beam / Math.max(beside, 1e-30);
      return { pass: ratio >= c.minimum, text: `beam ${beam.toPrecision(4)}, beside ${beside.toPrecision(4)}, ` +
        `ratio ${ratio > 1e6 ? '>1e6' : ratio.toFixed(1)} (at least ${c.minimum})`, number: ratio };
    }
    case 'edge': {
      const img = image(dir, c.shot), y = Math.round(c.row);
      const from = Math.round(c.inside), to = Math.round(c.outside);
      const inside = row(img, from, y), outside = row(img, to, y);
      const span = inside - outside;
      if (!(span > 1e-3 * Math.max(inside, 1e-6)))
        return { pass: false, text: `no edge: ${inside.toPrecision(4)} inside, ${outside.toPrecision(4)} outside`, number: Infinity };
      let x90 = null, x10 = null;
      for (let x = from; x <= to; ++x) {
        const v = (row(img, x, y) - outside) / span;
        if (x90 === null && v < .9) x90 = x;
        if (x10 === null && v < .1) x10 = x;
      }
      const width = x10 - x90;
      return { pass: width <= c.maximum, text: `10-90% over ${width} px, ${(width / 8).toFixed(2)} froxels ` +
        `(at most ${c.maximum} px)`, number: width };
    }
    case 'crossing': { // Where the profile from inside to outside first falls below half.
      const img = image(dir, c.shot), y = Math.round(c.row);
      const from = Math.round(c.inside), to = Math.round(c.outside);
      const inside = row(img, from, y), outside = row(img, to, y);
      let x50 = null;
      for (let x = from; x <= to && x50 === null; ++x)
        if ((row(img, x, y) - outside) / (inside - outside) < .5) x50 = x;
      const off = x50 === null ? Infinity : Math.abs(x50 - c.at);
      return { pass: off <= c.within, text: `half way at x ${x50}, ${off} px from ${c.at.toFixed(1)} ` +
        `(at most ${c.within} px)`, number: off };
    }
    case 'most': { // A value at a pixel that must stay at or under a bound.
      const got = at(image(dir, c.shot), c.px);
      return { pass: got <= c.maximum, text: `${got.toPrecision(4)}, at most ${c.maximum.toPrecision(4)}` +
        (c.open ? `, ${(100 * got / c.open).toFixed(2)}% of the unshadowed ${c.open.toPrecision(4)}` : ''), number: got };
    }
    case 'same': {
      const a = image(dir, c.shot), b = image(dir, c.other);
      let differ = 0;
      for (let i = 0; i < a.length; ++i) differ += a[i] !== b[i];
      return { pass: differ === 0, text: `${differ} bytes differ from ${c.other}`, number: differ };
    }
    case 'stable': {
      let stds = deviations(dir, c.series);
      let where = '';
      if (c.mask) { // Only pixels where the mask series stays within half a code.
        const still = deviations(dir, c.mask);
        stds = stds.filter((_, i) => still[i] <= .5);
        where = `, ${(100 * stds.length / still.length).toFixed(1)}% of pixel channels where the scene alone is still`;
      }
      const mean = stds.reduce((a, b) => a + b, 0) / stds.length, p99 = quantile(stds, .99);
      let max = 0;
      for (const v of stds) max = Math.max(max, v);
      return { pass: c.report || p99 <= c.maximum, text: `${c.series.length} frames${where}: per-pixel std mean ` +
        `${mean.toFixed(3)}, 99th percentile ${p99.toFixed(3)}, max ${max.toFixed(2)} codes` +
        (c.report ? '' : ` (99th percentile at most ${c.maximum})`), number: p99 };
    }
    case 'share': {
      const worst = blocks(image(dir, c.shot), image(dir, c.other), c.rows, c.columns,
        image(dir, `${c.shot}-nofog`), image(dir, `${c.other}-nofog`));
      return { pass: true, text: `largest 8x8 mean difference of the fog's share from ${c.other} ` +
        `${worst.toFixed(2)} codes`, number: worst };
    }
    case 'away': {
      const r = away(image(dir, c.shot), image(dir, c.other), image(dir, `${c.shot}-nofog`), image(dir, `${c.other}-nofog`));
      return { pass: true, text: `largest 8x8 mean difference from ${c.other} ${r.worst.toFixed(2)} codes over the ` +
        `${(100 * r.share).toFixed(1)}% of blocks where the scene without fog is the same`, number: r.worst };
    }
    case 'blocks':
    case 'report': {
      const worst = blocks(image(dir, c.shot), image(dir, c.other), c.rows, c.columns);
      return { pass: c.kind === 'report' || worst <= c.maximum,
        text: `largest 8x8 mean difference from ${c.other} ${worst.toFixed(2)} codes` +
          (c.kind === 'report' ? '' : ` (at most ${c.maximum})`), number: worst };
    }
  }
  throw Error(`Unknown check ${c.kind}`);
}

// Refused combinations, in the order fog.hpp tries them. Each message names both settings.
const REFUSALS = [['Quality::fogTile', 'Quality::atmosphere'], ['Quality::fogTile', 'Quality::alternateRaster'],
  ['Quality::fogTile', 'Quality::photometric'], ['Effects::fog', 'Quality::fogTile'],
  ['Effects::fog', 'Lighting::fogDensity']];

// The frozen limits are independent of the records. The two camera paths and
// backends have different source images. A missing measurement must not pass.
export function parkedFog(check, number, games, web) {
  const values = {
    stability: [1, games ? 1.8330302779822467 : web ? 1.485942358019793 : 1.4844461077838085],
    pan: [2, games ? 19.546875 : 16.546875],
    target: [2, games ? 13.46875 : 14.0625],
    resize: [2, games ? 14.78125 : 15.375],
  };
  if (!Object.hasOwn(values, check)) return null;
  const [limit, record] = values[check];
  if (!Number.isFinite(number) || number < 0) throw Error('Invalid fog measurement for ' + check);
  const status = number <= limit ? 'passes' : number > record ? 'REGRESSED' :
    number < record ? 'improved, still parked' : 'at its record';
  return { record, limit, status };
}

export function check(dir, backend) {
  const log = JSON.parse(readFileSync(join(dir, 'fog.json'), 'utf8'));
  const failures = [], results = [], parked = new Map();
  const web = (backend ?? log.backend) === 'webgpu';
  console.log(`fog: ${log.games ? 'games mode, Effects::center moving 1 mm a frame' : 'still Effects::center'}`);
  for (const c of log.checks) {
    const r = measure(dir, c);
    const ok = c.control ? !r.pass : r.pass;
    const report = c.report || ['report', 'share', 'away'].includes(c.kind);
    const label = `${c.check}${c.control ? ' control' : ''}${report ? ' (report)' : ''} ${c.shot ?? ''}`.trim();
    console.log(`${ok ? 'ok  ' : 'FAIL'} ${label}: ${r.text}${c.control ? (r.pass ? ' — control passed' : ' — fails as it must') : ''}`);
    results.push({ check: c.check, shot: c.shot, control: !!c.control, pass: r.pass, ok, number: r.number, text: r.text });
    const row = !c.control && !report && parkedFog(c.check, r.number, log.games, web);
    if (row) {
      if (c.maximum !== row.limit || parked.has(c.check)) throw Error('Changed or duplicate fog gate ' + c.check);
      parked.set(c.check, { ...row, number: r.number });
      Object.assign(results.at(-1), row);
    } else if (!ok) failures.push(label);
  }
  REFUSALS.forEach((names, i) => {
    const message = log.refusals[i] ?? '(none)';
    const ok = names.every((name) => message.includes(name));
    console.log(`${ok ? 'ok  ' : 'FAIL'} refusal: ${message}`);
    if (!ok) failures.push(`refusal ${names.join(' + ')}`);
  });
  writeFileSync(join(dir, 'fog-results.json'), JSON.stringify(results, null, 1));
  let regressed = 0, missed = 0;
  console.log('fog: parked checks (' + (web ? 'WebGPU' : 'D3D12') + ')');
  for (const name of ['stability', 'pan', 'target', 'resize']) {
    const row = parked.get(name);
    if (!row) throw Error('Missing fog check ' + name);
    console.log(`  ${name}: ${row.number} codes, recorded ${row.record}, frozen limit ${row.limit}, ${row.status}`);
    if (row.status === 'REGRESSED') ++regressed;
    if (row.number > row.limit) ++missed;
  }
  if (failures.length || regressed)
    throw Error(`fog: ${failures.length} new failures, ${regressed} parked checks above their record\n${failures.join('\n')}`);
  if (missed) throw Error(`fog: no new failures, ${missed} parked checks still fail their frozen limits`);
  console.log(`fog: ${results.length} checks and ${REFUSALS.length} refusals passed`);
}

// Draw every shot in one page and keep the canvas of each.
export async function capture(serve, player, out, games = false) {
  const { mkdirSync } = await import('node:fs');
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: W, height: H }, deviceScaleFactor: 1 });
    await open(page, games ? '?fog&games' : '?fog');
    console.log('fog', JSON.stringify(await page.evaluate(() => window.ready)));
    const shots = JSON.parse(await page.evaluate(() => window.fogLog())).shots;
    for (const [i, name] of shots.entries()) {
      await page.evaluate((shot) => window.draw(shot), i);
      writeFileSync(join(out, `${name}.png`), await page.locator('#view').screenshot());
    }
    const log = JSON.parse(await page.evaluate(() => window.fogLog()));
    writeFileSync(join(out, 'fog.json'), JSON.stringify({ ...log, backend: 'webgpu' }));
  } finally {
    await close();
  }
}
