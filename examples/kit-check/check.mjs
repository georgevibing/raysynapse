// SPDX-License-Identifier: MIT
// Compare kit-check frames. With --web, capture them from a served player first.
//   node check.mjs <capture directory>
//   node check.mjs --web <player folder> <new directory>
// Automatic exposure and HDR output, against the CPU references in
// engine/device/output-tests.cpp. --agree compares two backends' readings.
//   node check.mjs --exposure <capture directory from kit-check --exposure>
//   node check.mjs --exposure --web <player folder> <new directory>
//   node check.mjs --agree <exposure directory> <exposure directory>
// --web needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';

const FRAMES = ['whole', 'half', 'gone', 'hidden', 'stock', 'toon', 'text', 'late', 'flood', 'after', 'feed', 'device'];
const PANEL = [10, 10, 440, 310]; // Opaque HUD panel that holds the multilingual text.

async function serve(player) {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => done(port));
    });
  });
  const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../website/serve.mjs'), String(port), player]);
  const browser = await chromium.launch({
    channel: 'chromium',
    args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
      ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])],
  });
  const open = async (page, query) => {
    for (let tries = 0; ; ++tries) {
      try {
        await page.goto(`http://127.0.0.1:${port}/${query}`);
        return;
      } catch (error) {
        if (tries === 20) throw error;
        await new Promise((done) => setTimeout(done, 100));
      }
    }
  };
  return { browser, open, close: async () => { await browser.close(); server.kill(); } };
}

async function capture(player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    for (const mode of ['sun', 'pages']) {
      const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
      await open(page, mode === 'pages' ? '?pages' : '');
      console.log(mode, JSON.stringify(await page.evaluate(() => window.ready)));
      for (const [i, name] of FRAMES.entries()) {
        await page.evaluate((frame) => window.draw(frame), i);
        writeFileSync(join(out, `${mode}-${name}.png`), await page.locator('#view').screenshot());
      }
      await page.close();
    }
  } finally {
    await close();
  }
}

async function captureExposure(player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
    await open(page, '?exposure');
    console.log('exposure', JSON.stringify(await page.evaluate(() => window.ready)));
    const steps = [];
    const count = await page.evaluate(() => window.exposureSteps());
    for (let i = 0; i < count; ++i) {
      const step = await page.evaluate((s) => window.exposureStep(s), i);
      writeFileSync(join(out, `${step.name}.png`), await page.locator('#view').screenshot());
      steps.push(step);
    }
    writeFileSync(join(out, 'exposure.json'), JSON.stringify({ steps }));
  } finally {
    await close();
  }
}

// CPU references, as in engine/device/output-tests.cpp and shaders/display.slang.
const srgb = (x) => (x <= 0.0031308 ? 12.92 * x : 1.055 * x ** (1 / 2.4) - 0.055);
const reinhard = (x) => x / (1 + x);
const lift = (s, headroom) => s * (1 + (headroom - 1) * Math.min(Math.max(s, 0), 1) ** 3);
const code = (x) => Math.round(255 * Math.min(Math.max(x, 0), 1));

function readPfm(path) {
  const bytes = readFileSync(path);
  let at = 0;
  const line = () => {
    const end = bytes.indexOf(10, at);
    const text = bytes.subarray(at, end).toString('latin1');
    at = end + 1;
    return text;
  };
  assert.equal(line(), 'PF');
  const [width, height] = line().split(' ').map(Number);
  assert(Number(line()) < 0, 'little-endian float map');
  const data = new Float32Array(bytes.buffer.slice(bytes.byteOffset + at, bytes.byteOffset + at + width * height * 12));
  return { width, height, at: (x, y) => [0, 1, 2].map((c) => data[((height - 1 - y) * width + x) * 3 + c]) };
}

function checkExposure(dir) {
  const { steps } = JSON.parse(readFileSync(join(dir, 'exposure.json'), 'utf8'));
  const step = Object.fromEntries(steps.map((s) => [s.name, s]));
  const png = (name) => PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
  const pixel = (image, x, y) => [0, 1, 2].map((c) => image.data[(y * image.width + x) * 4 + c]);
  const results = [];

  // 1. A full-view grey card at three luminances 6 EV apart converges to mid-grey.
  const grey = code(srgb(reinhard(1 / 9.6)));
  for (const name of ['card-low', 'card-mid', 'card-high']) {
    const image = png(name);
    let worst = 0;
    for (let y = 170; y < 370; y += 4)
      for (let x = 380; x < 580; x += 4) for (const c of pixel(image, x, y)) worst = Math.max(worst, Math.abs(c - grey));
    assert(worst <= 2, `${name}: card is ${worst} codes from mid-grey ${grey}`);
    results.push(`${name} EV100 ${step[name].final.ev100.toFixed(3)} within ${worst} codes of ${grey}`);
  }
  for (const [a, b] of [['card-low', 'card-mid'], ['card-mid', 'card-high']]) {
    const apart = step[b].final.metered - step[a].final.metered;
    assert(Math.abs(apart - 6) < 0.05, `${a} to ${b}: metered ${apart.toFixed(3)} EV apart`);
  }
  // 2. A small very bright emitter on a 95% black frame barely moves the card.
  const shift = step['spot-emitter'].final.ev100 - step.spot.final.ev100;
  assert(Math.abs(shift) <= 0.5, `emitter moves the card ${shift.toFixed(3)} EV`);
  results.push(`emitter shift ${shift.toFixed(3)} EV`);

  // 3. A 4 EV step follows the time constant at two frame rates without overshoot.
  for (const [name, hz] of [['step-30', 30], ['step-60', 60]]) {
    const all = step[name].readings.filter(Boolean);
    const change = steps[steps.indexOf(step[name]) - 1].final.frame + 10; // Last frame before the step
    const before = all.find((r) => r.frame === change)?.ev100 ?? step['card-mid'].final.ev100;
    const target = step[name].final.metered;
    const rate = 3; // Exposure::brighter default
    const tau = Math.round(hz / rate);
    // Readings arrive without waiting, so a frame may be skipped. Take the nearest one.
    const at = all.filter((r) => r.frame > change)
      .reduce((a, b) => (Math.abs(b.frame - change - tau) < Math.abs(a.frame - change - tau) ? b : a));
    assert(Math.abs(at.frame - change - tau) <= 2, `${name}: no reading near the time constant`);
    const covered = (at.ev100 - before) / (target - before);
    const expected = 1 - Math.exp((-rate * (at.frame - change)) / hz);
    assert(Math.abs(covered / expected - 1) <= 0.1, `${name}: covered ${covered.toFixed(3)} at the time constant`);
    const overshoot = Math.max(...all.map((r) => r.ev100)) - target;
    assert(overshoot <= 0.1, `${name}: overshoot ${overshoot.toFixed(3)} EV`);
    let worst = 0;
    for (const r of all.filter((r) => r.frame > change)) {
      const t = (r.frame - change) / hz;
      worst = Math.max(worst, Math.abs(r.ev100 - (target + (before - target) * Math.exp(-rate * t))));
    }
    results.push(`${name} covered ${(covered * 100).toFixed(1)}% for ${(expected * 100).toFixed(1)}% at frame ${at.frame - change}, overshoot ${overshoot.toFixed(3)} EV, ` +
      `largest error ${worst.toFixed(3)} EV over ${all.length} readings`);
  }

  // 4. Temporal history keeps up with adaptation.
  for (const [a, b] of [['temporal-auto', 'temporal-manual'], ['temporal-stepped', 'temporal-fresh']]) {
    const one = png(a), two = png(b);
    let worst = 0, total = 0;
    for (let i = 0; i < one.data.length; i += 4)
      for (let c = 0; c < 3; ++c) {
        const d = Math.abs(one.data[i + c] - two.data[i + c]);
        worst = Math.max(worst, d);
        total += d;
      }
    assert(worst <= 2, `${a} and ${b} differ by ${worst} codes`);
    results.push(`${a} matches ${b} within ${worst} codes (mean ${(total / (one.data.length * 0.75)).toFixed(4)})`);
  }

  // 5. HDR encoding: linear scRGB on D3D12, extended sRGB on a browser canvas.
  for (const [name, level] of [['hdr-dark', 0.25], ['hdr-mid', 1], ['hdr-bright', 16]]) {
    const { output, canvas } = step[name];
    assert(output.hdr, `${name}: HDR output was not used: ${output.reason}`);
    const headroom = output.peak / output.paperWhite;
    const display = lift(reinhard(level), headroom);
    if (canvas) {
      assert.equal(canvas.format, 'rgba16float', `${name}: canvas format`);
      assert.equal(canvas.toneMapping?.mode, 'extended', `${name}: canvas tone mapping`);
      // The screenshot is the browser's SDR rendition: encoded values clip at 1.
      const got = pixel(png(name), 480, 270);
      const want = code(srgb(display));
      assert(got.every((c) => Math.abs(c - want) <= 1), `${name}: canvas shows ${got} for ${want}`);
      results.push(`${name} canvas ${canvas.format} ${canvas.toneMapping.mode}, code ${got[0]} for ${want}`);
      // The HUD keeps its SDR codes on the extended canvas.
      const hud = pixel(png(name), 60, 50);
      assert(hud.every((c, i) => Math.abs(c - code([0.2, 0.6, 0.9][i])) <= 1), `${name}: HUD shows ${hud}`);
    } else {
      const scrgb = display * output.paperWhite / 80;
      const step = 2 ** (Math.floor(Math.log2(scrgb)) - 10); // One FP16 code at this value
      const got = readPfm(join(dir, `${name}.pfm`)).at(480, 270);
      assert(got.every((v) => Math.abs(v - scrgb) <= step), `${name}: scRGB ${got} for ${scrgb}`);
      const sdr = pixel(png(name), 480, 270);
      const want = code(srgb(Math.min(display, 1)));
      assert(sdr.every((c) => Math.abs(c - want) <= 1), `${name}: SDR rendition ${sdr} for ${want}`);
      results.push(`${name} scRGB ${got[0].toFixed(5)} for ${scrgb.toFixed(5)} (one code ${step.toFixed(5)})`);
      // The HUD composites at paper white: its sRGB codes decoded, times paperWhite / 80.
      const decode = (x) => (x <= 0.04045 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4);
      const hud = readPfm(join(dir, `${name}.pfm`)).at(60, 50);
      const colour = [0.2, 0.6, 0.9];
      assert(hud.every((v, i) => Math.abs(v / (decode(colour[i]) * output.paperWhite / 80) - 1) < 0.002),
        `${name}: HUD scRGB ${hud}`);
      const shown = pixel(png(name), 60, 50);
      assert(shown.every((c, i) => Math.abs(c - code(colour[i])) <= 1), `${name}: HUD rendition ${shown}`);
    }
  }
  for (const line of results) console.log(line);
  console.log('exposure: metering, emitter, adaptation, temporal and HDR checks passed');
  return step;
}

function agree(a, b) {
  const one = JSON.parse(readFileSync(join(a, 'exposure.json'), 'utf8')).steps;
  const two = JSON.parse(readFileSync(join(b, 'exposure.json'), 'utf8')).steps;
  let worst = 0;
  for (const [i, s] of one.entries()) {
    if (!s.final || s.name.startsWith('hdr')) continue;
    assert.equal(s.name, two[i].name);
    const d = Math.abs(s.final.ev100 - two[i].final.ev100);
    assert(d <= 0.05, `${s.name}: backends differ by ${d.toFixed(4)} EV`);
    worst = Math.max(worst, d);
  }
  console.log(`backends agree within ${worst.toFixed(4)} EV`);
}

function check(dir) {
  for (const mode of ['sun', 'pages']) {
    const image = Object.fromEntries(FRAMES.map((name) => {
      const png = PNG.sync.read(readFileSync(join(dir, `${mode}-${name}.png`)));
      assert.deepEqual([png.width, png.height], [960, 540]);
      return [name, png.data];
    }));
    // Pixels that differ inside a rectangle, the whole image by default.
    const differ = (a, b, [x0, y0, x1, y1] = [0, 0, 960, 540]) => {
      let count = 0;
      for (let y = y0; y < y1; ++y)
        for (let x = x0; x < x1; ++x) {
          const at = (y * 960 + x) * 4;
          if ([0, 1, 2].some((c) => image[a][at + c] !== image[b][at + c])) ++count;
        }
      return count;
    };
    const same = (a, b, box) => assert.equal(differ(a, b, box), 0, `${mode}: ${a} and ${b} differ`);
    same('whole', 'stock'); // An inactive host shader is the stock surface.
    same('gone', 'hidden'); // Nothing left behind in the view or in any shadow.
    assert(differ('half', 'whole') > 5000 && differ('half', 'gone') > 2000, `${mode}: dissolve`);
    assert(differ('toon', 'stock') > 10000, `${mode}: toon`);
    for (const other of ['late', 'after', 'feed', 'device']) same('text', other, PANEL);
    let lit = 0;
    for (let y = 20; y < 240; ++y)
      for (let x = 24; x < 300; ++x) if (image.text[(y * 960 + x) * 4] > 128) ++lit;
    assert(lit > 3000 && lit < 20000, `${mode}: ${lit} text pixels`);
    console.log(`${mode}: dissolve, toon and text passed (${lit} text pixels)`);
  }
}

const args = process.argv.slice(2);
if (args[0] === '--exposure' && args[1] === '--web' && args.length === 4) {
  await captureExposure(args[2], args[3]);
  checkExposure(args[3]);
} else if (args[0] === '--exposure' && args.length === 2) checkExposure(args[1]);
else if (args[0] === '--agree' && args.length === 3) agree(args[1], args[2]);
else if (args[0] === '--web' && args.length === 3) {
  await capture(args[1], args[2]);
  check(args[2]);
} else if (args.length === 1 && !args[0].startsWith('-')) check(args[0]);
else throw Error('Usage: node check.mjs <capture directory> | --web <player folder> <new directory> | --exposure [--web <player folder>] <directory> | --agree <directory> <directory>');
