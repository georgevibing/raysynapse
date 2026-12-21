// SPDX-License-Identifier: MIT
// Checks for screen-space reflections (reflect.hpp). kit-check --reflections writes the shots and
// reflections.json, which lists every check with its reference and limit. The limits were fixed
// before the first run. A check marked control runs on a shot or reference made to fail it.
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

let W = 960, H = 540;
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
const code = (img, x, y, ch) => img[(y * W + x) * 4 + ch];

// Sub-pixel positions where a measured row first and last reaches half its peak.
function crossings(img, y) {
  const v = [];
  let peak = 0;
  for (let x = 0; x < W; ++x) { v.push(decode(img, x, y)); peak = Math.max(peak, v[x]); }
  let base = peak;
  for (const value of v) base = Math.min(base, value);
  const half = (base + peak) / 2; // Half way above the row's floor, which may reflect the sky.
  let left = null, right = null;
  for (let x = 1; x < W; ++x) {
    if (left === null && v[x - 1] < half && v[x] >= half) left = x - 1 + (half - v[x - 1]) / (v[x] - v[x - 1]);
    if (v[x - 1] >= half && v[x] < half) right = x - 1 + (v[x - 1] - half) / (v[x - 1] - v[x]);
  }
  return { peak, left, right };
}
// 10-90% width of the right edge of a measured row, outward from its peak. The row is the mean of
// five rows, and the peak is searched within 60 pixels of the centre (a rough reflection need not
// be brightest at the centre).
function edgeWidth(img, y, centre) {
  const row = (x) => { let s = 0; for (let k = -2; k <= 2; ++k) s += decode(img, x, y + k); return s / 5; };
  let peak = 0, from = Math.round(centre);
  for (let x = Math.round(centre) - 60; x <= Math.round(centre) + 60; ++x)
    if (row(x) > peak) { peak = row(x); from = x; }
  let x90 = null, x10 = null;
  for (let x = from; x < W && x10 === null; ++x) {
    const v = row(x) / peak;
    if (x90 === null && v < .9) x90 = x;
    if (v < .1) x10 = x;
  }
  return x10 === null || x90 === null ? Infinity : x10 - x90;
}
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
function blocks(a, b, rows) {
  let worst = 0;
  const [y0, y1] = rows.map(Math.round);
  for (let by = Math.max(0, y0); by + 8 <= Math.min(H, y1); by += 8)
    for (let bx = 0; bx + 8 <= W; bx += 8)
      for (let ch = 0; ch < 3; ++ch) {
        let sum = 0;
        for (let y = by; y < by + 8; ++y)
          for (let x = bx; x < bx + 8; ++x) { const i = (y * W + x) * 4 + ch; sum += a[i] - b[i]; }
        worst = Math.max(worst, Math.abs(sum / 64));
      }
  return worst;
}
// Pixels of one hue: the channel well above the others.
const dominant = (img, x, y, ch) => {
  const c = [0, 1, 2].map((k) => code(img, x, y, k));
  return c[ch] >= 32 && c[ch] > 1.3 * Math.max(...c.filter((_, k) => k !== ch));
};

function measure(dir, c) {
  switch (c.kind) {
    case 'value': {
      const got = at(image(dir, c.shot), c.px);
      const error = Math.abs(got / c.expected - 1);
      return { pass: error <= c.tolerance, text: `${got.toPrecision(5)} against ${c.expected.toPrecision(5)}, ` +
        `${(100 * error).toFixed(2)}% (limit ${100 * c.tolerance}%)`, number: error };
    }
    case 'most': {
      const got = at(image(dir, c.shot), c.px);
      return { pass: got <= c.maximum, text: `${got.toPrecision(5)}, at most ${c.maximum.toPrecision(5)}`, number: got };
    }
    case 'edges': {
      const a = image(dir, c.shot), b = image(dir, c.other);
      let worst = 0, rows = 0, missing = 0;
      for (let y = Math.ceil(Math.min(...c.rows)); y <= Math.floor(Math.max(...c.rows)); ++y) {
        const r = crossings(b, y), s = crossings(a, y);
        if (r.left === null || r.right === null) continue;
        ++rows;
        if (s.left === null || s.right === null) { ++missing; worst = Infinity; continue; }
        worst = Math.max(worst, Math.abs(s.left - r.left), Math.abs(s.right - r.right));
      }
      return { pass: rows > 20 && worst <= c.maximum, text: `${rows} rows, largest edge offset ` +
        `${worst.toFixed(2)} px${missing ? `, ${missing} rows without a reflection` : ''} (at most ${c.maximum})`,
        number: worst };
    }
    case 'widen': {
      const img = image(dir, c.shot);
      const near = edgeWidth(img, Math.round(c.near), c.centre), far = edgeWidth(img, Math.round(c.far), c.centre);
      // A perfectly sharp edge in both rows has zero widening.
      return { pass: Number.isFinite(far) && far > 0 && far >= c.factor * near, text: `edge 10-90% over ${near} px near contact, ${far} px far ` +
        `(far at least ${c.factor} times near)`, number: far / near };
    }
    case 'stable': {
      let stds = deviations(dir, c.series);
      const still = deviations(dir, c.mask);
      const [x0, x1] = c.columns.map(Math.round), [y0, y1] = c.rows.map(Math.round);
      const kept = [];
      for (let y = y0; y < y1; ++y)
        for (let x = x0; x < x1; ++x)
          for (let ch = 0; ch < 3; ++ch) {
            const i = (y * W + x) * 3 + ch;
            if (still[i] <= .5) kept.push(stds[i]);
          }
      const p99 = quantile(kept, .99);
      let max = 0;
      for (const v of kept) max = Math.max(max, v);
      return { pass: p99 <= c.maximum, text: `${c.series.length} frames over ${kept.length} pixel channels: ` +
        `per-pixel std 99th percentile ${p99.toFixed(3)}, max ${max.toFixed(2)} codes (at most ${c.maximum})`,
        number: p99 };
    }
    case 'steps': { // Along rows: neighbouring columns of each band's mean.
      const img = image(dir, c.shot);
      let worst = 0;
      for (const [y0, y1] of c.bands) {
        let last = null;
        for (let x = c.columns[0]; x < c.columns[1]; ++x) {
          const mean = [0, 1, 2].map((ch) => {
            let s = 0;
            for (let y = y0; y < y1; ++y) s += code(img, x, y, ch);
            return s / (y1 - y0);
          });
          if (last) worst = Math.max(worst, ...mean.map((m, ch) => Math.abs(m - last[ch])));
          last = mean;
        }
      }
      return { pass: worst <= c.maximum, text: `largest step between neighbouring columns ${worst.toFixed(2)} codes ` +
        `(at most ${c.maximum})`, number: worst };
    }
    case 'vsteps': { // Down columns: neighbouring rows of each band's mean.
      const img = image(dir, c.shot);
      let worst = 0;
      for (const [x0, x1] of c.bands) {
        let last = null;
        for (let y = c.rows[0]; y < c.rows[1]; ++y) {
          const mean = [0, 1, 2].map((ch) => {
            let s = 0;
            for (let x = x0; x < x1; ++x) s += code(img, x, y, ch);
            return s / (x1 - x0);
          });
          if (last) worst = Math.max(worst, ...mean.map((m, ch) => Math.abs(m - last[ch])));
          last = mean;
        }
      }
      return { pass: worst <= c.maximum, text: `largest step between neighbouring rows ${worst.toFixed(2)} codes ` +
        `(at most ${c.maximum})`, number: worst };
    }
    case 'single': { // One maximum across the reflection's width.
      const img = image(dir, c.shot);
      let worst = 0;
      for (const y of c.rows.map(Math.round)) {
        const x0 = Math.round(c.centre) - c.reach, x1 = Math.round(c.centre) + c.reach;
        const p = [];
        for (let x = x0; x <= x1; ++x) { let s = 0; for (let k = -2; k <= 2; ++k) s += code(img, x, y + k, 0); p.push(s / 5); }
        let at = 0;
        p.forEach((v, i) => { if (v > p[at]) at = i; });
        for (const dir of [-1, 1]) {
          let low = p[at];
          for (let i = at; i >= 0 && i < p.length; i += dir) { low = Math.min(low, p[i]); worst = Math.max(worst, (p[i] - low) / Math.max(1, p[at])); }
        }
      }
      return { pass: worst <= c.maximum, text: `largest rise after a fall, walking out from the peak, ` +
        `${(100 * worst).toFixed(1)}% of the peak (at most ${100 * c.maximum}%)`, number: worst };
    }
    case 'leak': { // Blue inside the analytic reflection of a red-dominant object.
      const a = image(dir, c.shot), b = image(dir, c.other);
      const x0 = Math.max(0, Math.round(c.columns[0])), x1 = Math.min(W, Math.round(c.columns[1]));
      let area = 0, leak = 0;
      for (let y = c.shrink; y < H - c.shrink; ++y)
        for (let x = x0 + c.shrink; x < x1 - c.shrink; ++x) {
          let inside = true;
          for (let dy = -c.shrink; dy <= c.shrink && inside; ++dy)
            for (let dx = -c.shrink; dx <= c.shrink && inside; ++dx) inside = dominant(b, x + dx, y + dy, 0);
          if (!inside) continue;
          ++area;
          if (dominant(a, x, y, 2)) ++leak;
        }
      const share = leak / Math.max(1, area);
      return { pass: area > 50 && share <= c.maximum, text: `${leak} blue pixels inside the ${area} of the block's ` +
        `analytic reflection, ${(100 * share).toFixed(2)}% (at most ${100 * c.maximum}%)`, number: share };
    }
    case 'trail': { // Green outside the exact ball, against the analytic ball's own trail.
      const a = image(dir, c.shot), b = image(dir, c.other), e = image(dir, c.exact);
      const count = (img) => {
        let n = 0;
        for (let y = Math.round(c.rows[0]); y < Math.round(c.rows[1]); ++y)
          for (let x = 0; x < W; ++x) if (dominant(img, x, y, 1) && !dominant(e, x, y, 1)) ++n;
        return n;
      };
      const trail = count(a), own = count(b), limit = c.factor * own + c.strip;
      return { pass: trail <= limit, text: `trail ${trail} px outside the exact ball; the analytic ball's own ` +
        `${own} px, limit ${c.factor} x ${own} + ${c.strip.toFixed(0)} = ${limit.toFixed(0)} px`, number: trail };
    }
    case 'pixels': {
      const a = image(dir, c.shot), b = image(dir, c.other);
      let worst = 0;
      for (let y = Math.round(c.rows[0]); y < Math.round(c.rows[1]); ++y)
        for (let x = 0; x < W; ++x)
          for (let ch = 0; ch < 3; ++ch) worst = Math.max(worst, Math.abs(code(a, x, y, ch) - code(b, x, y, ch)));
      return { pass: worst <= c.maximum, text: `largest pixel difference ${worst} codes (at most ${c.maximum})`,
        number: worst };
    }
    case 'smear': {
      const a = image(dir, c.shot), b = image(dir, c.other);
      const y0 = Math.max(0, Math.round(c.rows[0])), y1 = Math.min(H, Math.round(c.rows[1]));
      const mask = new Uint8Array(W * H);
      let area = 0;
      for (let y = y0; y < y1; ++y)
        for (let x = 0; x < W; ++x)
          if (dominant(b, x, y, 0)) {
            ++area;
            for (let dy = -c.grow; dy <= c.grow; ++dy)
              for (let dx = -c.grow; dx <= c.grow; ++dx) {
                const xx = x + dx, yy = y + dy;
                if (xx >= 0 && xx < W && yy >= 0 && yy < H) mask[yy * W + xx] = 1;
              }
          }
      let outside = 0;
      for (let y = y0; y < y1; ++y)
        for (let x = 0; x < W; ++x) if (!mask[y * W + x] && dominant(a, x, y, 0)) ++outside;
      const share = outside / Math.max(1, area);
      return { pass: area > 50 && share <= c.maximum, text: `${outside} red pixels outside the ${area} of the ` +
        `analytic reflection, ${(100 * share).toFixed(2)}% (at most ${100 * c.maximum}%)`, number: share };
    }
    case 'blocks': {
      const worst = blocks(image(dir, c.shot), image(dir, c.other), c.rows);
      return { pass: worst <= c.maximum, text: `largest 8x8 mean difference from ${c.other} ${worst.toFixed(2)} ` +
        `codes (at most ${c.maximum})`, number: worst };
    }
    case 'lag': {
      const a = image(dir, c.shot), b = image(dir, c.other);
      const centroid = (img) => {
        let sx = 0, n = 0;
        for (let y = Math.round(c.rows[0]); y < Math.round(c.rows[1]); ++y)
          for (let x = 0; x < W; ++x) if (dominant(img, x, y, 1)) { sx += x; ++n; }
        return { x: sx / Math.max(1, n), n };
      };
      const s = centroid(a), r = centroid(b);
      // The trail: reflection pixels behind the analytic image, and their brightest code.
      let trail = 0, brightest = 0;
      for (let y = Math.round(c.rows[0]); y < Math.round(c.rows[1]); ++y)
        for (let x = 0; x < W; ++x)
          if (dominant(a, x, y, 1) && !dominant(b, x, y, 1)) { ++trail; brightest = Math.max(brightest, code(a, x, y, 1)); }
      const lag = r.x - s.x;
      return { pass: s.n > 50 && Math.abs(lag) <= c.maximum, text: `reflection centre ${lag.toFixed(2)} px behind ` +
        `the image (a frame is ${c.step.toFixed(2)} px, at most ${c.maximum.toFixed(2)}), trail ${trail} px, ` +
        `brightest ${brightest} codes`, number: lag };
    }
    case 'same': {
      const a = image(dir, c.shot), b = image(dir, c.other);
      let differ = 0;
      for (let i = 0; i < a.length; ++i) differ += a[i] !== b[i];
      return { pass: differ === 0, text: `${differ} bytes differ from ${c.other}`, number: differ };
    }
    case 'ratio': {
      const got = at(image(dir, c.shot), c.px), truth = at(image(dir, c.other), c.px) * c.weight;
      return { pass: true, text: `reflection ${got.toPrecision(4)} against the true path ${truth.toPrecision(4)}, ` +
        `${(100 * (got / truth - 1)).toFixed(1)}%`, number: got / truth - 1, report: true };
    }
  }
  throw Error(`Unknown check ${c.kind}`);
}

// The same eight-pixel square follows the virtual lamp even after the real one
// leaves the camera. The analytical ball is an independent signal control.
// For a decision about geometry, supply matched D3D12 ray captures as well.
export function crossingChecks(dir, log, reference, prefix = '') {
  const { crossing, roomPx, width, height } = log;
  if (crossing.length !== 41 || crossing.some((c, i) => c.shot !== `crossing-${i}` || c.outside !== (i >= 22)))
    throw Error('Expected the complete 41-tick lamp crossing, fully outside from tick 22');
  W = width;
  H = height;
  const mean = (source, shot, [x, y], weights) => {
    // Integer Rec. 709 coefficients keep an exactly two-code grey difference on the passing boundary.
    const cx = Math.round(x), cy = Math.round(y);
    if (!(cx >= 4 && cx <= W - 4 && cy >= 4 && cy <= H - 4)) throw Error(`Invalid ${shot} patch (${x},${y})`);
    const img = image(source, shot);
    let sum = 0;
    for (let j = cy - 4; j < cy + 4; j++)
      for (let i = cx - 4; i < cx + 4; i++)
        for (let k = 0; k < 3; k++) sum += weights[k] * code(img, i, j, k);
    return sum / (64 * (weights === luma ? 10000 : 1));
  };
  const green = [-.5, 1, -.5], luma = [2126, 7152, 722];
  const end = crossing.at(-1).px;
  const exact = mean(dir, 'crossing-exact', end, green);
  const empty = mean(dir, 'crossing-empty', end, green);
  const open = mean(dir, 'room-open', roomPx, luma);
  const dark = mean(dir, 'room-dark', roomPx, luma);
  const baked = mean(dir, 'crossing-baked', end, green);
  const samples = crossing.map(({ shot, px, outside }) => ({
    shot, px, outside, signal: mean(dir, prefix + shot, px, green),
    reference: reference ? mean(reference, shot, px, green) : null,
  }));
  const outside = samples.filter(s => s.outside);
  const steps = samples.slice(1).map((s, i) => Math.abs(s.signal - samples[i].signal));
  const step = Math.max(...steps);
  const min = Math.min(...outside.map(s => s.signal));
  const room = reference ? mean(reference, 'room-dark', roomPx, luma) : null;
  const error = reference ? Math.max(...outside.map(s => Math.abs(s.signal / s.reference - 1))) : null;
  const controls = exact > 32 && Math.abs(empty) <= 2 && open >= 32;
  if (reference && (room > 16 || open - room < 32 || outside.some(s => s.reference <= 32)))
    throw Error('Inconclusive reference. Check the lit lamp, occluding wall and matched camera.');
  const result = { exact, empty, open, dark, baked, min, step, worstTick: steps.indexOf(step) + 1,
    room, error, controls, samples };
  writeFileSync(join(dir, prefix + 'crossing-results.json'), JSON.stringify(result, null, 1));
  const rows = [
    { check: 'crossing-controls', pass: controls, text: `ball ${exact}, empty ${empty}, open ${open}` },
    { check: 'crossing-step', pass: step <= 4, number: step, text: `${step} codes to tick ${result.worstTick} (limit 4)` },
    { check: 'crossing-baked', pass: true, number: baked, text: `static lamp ${baked} codes`, report: true },
  ];
  if (reference) rows.push(
    { check: 'crossing-outside', pass: outside.every(s => Math.abs(s.signal - s.reference) * 10 <= s.reference), number: error, text: `peak signal error ${100 * error}% (limit 10%)` },
    { check: 'room-dark', pass: dark <= room + 2, number: dark - room, text: `${dark - room} codes over reference (limit 2)` },
  );
  else console.log(`Lamp minimum ${min}, wall brightness ${dark}. Set KIT_CHECK_REFLECTION_REFERENCE to compare rays.`);
  return prefix ? rows.filter(r => ['crossing-step', 'crossing-outside'].includes(r.check))
    .map(r => ({ ...r, check: prefix + r.check })) : rows;
}

// Refused combinations and settings, in the order reflect.hpp tries them. Each names its settings.
const REFUSALS = [['Quality::screenReflections', 'Quality::photometric'],
  ['Quality::screenReflections', 'Quality::alternateRaster'], ['Quality::screenReflections', 'Tracing::raster'],
  ['Effects::reflections'], ['ScreenReflections::maxDistance']];

export function check(dir) {
  const log = JSON.parse(readFileSync(join(dir, 'reflections.json'), 'utf8'));
  W = log.width;
  H = log.height;
  const failures = [], results = [];
  const paired = log.shots.includes('plane-mirror');
  const more = [];
  if (paired) {
    for (const c of log.checks) {
      // The reference and intentionally false cases stay independent. A plane
      // does not use a hit thickness, screen margin or previous source.
      if (c.check === 'rough-noise' && !c.control)
        more.push({ ...c, check: 'plane-noise', series: c.series.map(s => 'plane-' + s) });
      if (c.shot && !c.check.startsWith('plane-') && !c.shot.startsWith('plane-') && log.shots.includes('plane-' + c.shot))
        more.push({ ...c, check: 'plane-' + c.check, shot: 'plane-' + c.shot });
    }
  }
  for (const c of [...log.checks, ...more]) {
    const r = measure(dir, c);
    const ok = c.report ? true : c.control ? !r.pass : r.pass;
    const label = `${c.check}${c.control ? ' control' : ''}${r.report || c.report ? ' (report)' : ''} ${c.shot ?? ''}`.trim();
    console.log(`${ok ? 'ok  ' : 'FAIL'} ${label}: ${r.text}${c.control ? (r.pass ? ' — control passed' : ' — fails as it must') : ''}`);
    results.push({ check: c.check, shot: c.shot, control: !!c.control, pass: r.pass, ok, number: r.number, text: r.text });
    if (!ok) failures.push(label);
  }
  if (log.crossing) {
    const reference = process.env.KIT_CHECK_REFLECTION_REFERENCE;
    const checks = crossingChecks(dir, log, reference);
    if (paired) checks.push(...crossingChecks(dir, log, reference, 'plane-'));
    for (const r of checks) {
      console.log(`${r.pass ? 'ok  ' : 'FAIL'} ${r.check}: ${r.text}`);
      results.push({ ...r, control: false, ok: r.pass });
      if (!r.pass) failures.push(r.check);
    }
  }
  REFUSALS.forEach((names, i) => {
    const message = log.refusals[i] ?? '(none)';
    const ok = names.every((name) => message.includes(name));
    console.log(`${ok ? 'ok  ' : 'FAIL'} refusal: ${message}`);
    if (!ok) failures.push(`refusal ${names.join(' + ')}`);
  });
  writeFileSync(join(dir, 'reflections-results.json'), JSON.stringify(results, null, 1));
  if (failures.length) throw Error(`reflections: ${failures.length} failed: ${failures.join(', ')}`);
  console.log(`reflections: ${results.length} checks and ${REFUSALS.length} refusals passed`);
}

// Draw every shot in one page and keep the canvas of each.
export async function capture(serve, player, out) {
  const { mkdirSync } = await import('node:fs');
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: W, height: H }, deviceScaleFactor: 1 });
    await open(page, '?reflections');
    console.log('reflections', JSON.stringify(await page.evaluate(() => window.ready)));
    const shots = JSON.parse(await page.evaluate(() => window.reflectionLog())).shots;
    for (const [i, name] of shots.entries()) {
      await page.evaluate((shot) => window.draw(shot), i);
      writeFileSync(join(out, `${name}.png`), await page.locator('#view').screenshot());
    }
    writeFileSync(join(out, 'reflections.json'), await page.evaluate(() => window.reflectionLog()));
    const adapter = await page.evaluate(async () => {
      const info = (await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' })).info;
      return `${info.vendor} ${info.architecture} ${info.description}`.trim();
    });
    const errors = await page.evaluate(() => window.errors);
    console.log(`reflections: ${shots.length} shots on ${adapter}, ${errors.length} WebGPU errors`);
    if (errors.length) throw Error(`reflections: WebGPU errors: ${errors.slice(0, 5).join(' | ')}`);
  } finally {
    await close();
  }
}
