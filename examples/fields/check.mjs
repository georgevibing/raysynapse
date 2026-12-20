import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { once } from 'node:events';
import { createReadStream, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import { createRequire } from 'node:module';

const { chromium } = createRequire(import.meta.url)(process.env.VIEWER_PLAYWRIGHT || 'playwright');
const launch = () => chromium.launch({
  channel: 'chromium',
  headless: true,
  args: ['--enable-webgpu-developer-features'],
});
const save = (file, data) => writeFileSync(file, JSON.stringify(data, null, 2) + '\n');

const [native, web, output] = process.argv.slice(2);
if (!output) throw Error('node examples/fields/check.mjs NATIVE WEB NEW_OUTPUT');
mkdirSync(output);
const report = { captures: {}, comparisons: {} };
const mime = {
  html: 'text/html',
  mjs: 'text/javascript',
  js: 'text/javascript',
  wasm: 'application/wasm',
  data: 'application/octet-stream',
};
const server = createServer((req, res) => {
  const match =
    /^\/(probe|plume|tidal|exchange|histogram|prism)\/(index\.html|player\.mjs|fields\.(?:js|wasm|data))$/.exec(
      req.url,
    );
  if (!match) {
    res.writeHead(404).end();
    return;
  }
  res.setHeader('content-type', mime[match[2].split('.').pop()]);
  createReadStream(join(web, match[1], match[2]))
    .on('error', () => res.destroy())
    .pipe(res);
});
function compare(id, a, b) {
  assert.equal(a.length, 640 * 360 * 4);
  assert.equal(a.length, b.length);
  let peak = 0,
    sum = 0;
  for (let i = 0; i < a.length; i++)
    if (i % 4 !== 3) {
      const d = Math.abs(a[i] - b[i]);
      sum += d;
      peak = Math.max(peak, d);
    }
  const mae = sum / (640 * 360 * 3);
  report.comparisons[id] = { mae, peak };
  return { mae, peak };
}
function pixel(img, x, y) {
  const offset = 4 * (640 * y + x);
  return [...img.subarray(offset, offset + 3)];
}
function displayBytes(linear) {
  return linear.map((l) =>
    Math.round(255 * (l === 0 ? 0 : 1.055 * (l / (1 + l)) ** (1 / 2.4) - 0.055)),
  );
}
function expectRGB(image, x, y, linear) {
  const bytes = displayBytes(linear);
  const rgb = pixel(image, x, y);
  assert.ok(
    rgb.every((v, i) => Math.abs(v - bytes[i]) <= 1),
    JSON.stringify({ x, y, rgb, bytes }),
  );
}
function verifyPrism(images, k, samples, ticks) {
  const run = images.run[k];
  // Mip 1 of layer 1 averages the first two RGBA8 entries. Sampling exactly
  // on the repeating profile's seam averages the last and first RGBA16F texels.
  expectRGB(run, 12, 12, [24 / 255, 136 / 255, 224 / 255]);
  expectRGB(run, 36, 12, [0.5, 0.25, 0.375]);
  expectRGB(run, 60, 12, [0.125 + (0.75 * ((ticks - 1) % 120)) / 119, 0.25, 0.5]);
  expectRGB(images.recenter[k], 12, 12, [24 / 255, 136 / 255, 224 / 255]);
  expectRGB(images.initial[k], 60, 12, [0.125, 0.25, 0.5]);
  assert.deepEqual(pixel(run, 320, 180), pixel(images.off[k], 320, 180));
  assert.deepEqual(images.clear[k], images.off[k]);
  const edge = displayBytes([4, 0.125, 1]);
  let mixed = 0;
  for (let y = 90; y < 270; ++y)
    for (let x = 230; x < 410; ++x) {
      const p = pixel(run, x, y);
      if (edge.every((byte, i) => Math.abs(byte - p[i]) <= 1)) mixed++;
    }
  report.comparisons[`prism-${samples}-${k}-coverage`] = { mixed };
  assert.ok(samples === 4 ? mixed > 25 : mixed === 0, `Prism ${samples}× mixed pixels ${mixed}`);
}
async function check(browser, program) {
  const page = await browser.newPage({ viewport: { width: 640, height: 440 } });
  const errors = [];
  page.on('pageerror', (e) => errors.push(e.message));
  page.on('console', (m) => {
    if (m.type() === 'error') console.error(m.text().slice(0, 600));
  });
  await page.goto(`http://127.0.0.1:${server.address().port}/${program}/index.html`);
  await page.waitForFunction(() => ['idle', 'false'].includes(document.body.dataset.ready));
  assert.equal(
    await page.locator('body').getAttribute('data-ready'),
    'idle',
    await page.locator('output').innerText(),
  );
  for (const samples of [1, 4]) {
    const n =
      program === 'histogram' ? 13 : program === 'probe' ? 8 : program === 'exchange' ? 48 : 120;
    const images = {};
    for (const [ticks, mode] of [
      [1, 'run'],
      [n, 'run'],
      [n, 'off'],
      [n, 'pause'],
      [n, 'reset'],
      [n, 'resize'],
      [n, 'resume'],
      [n, 'clear'],
      ...(program === 'prism' ? [[8, 'recenter']] : []),
      ...(program === 'probe' ? [[n, 'snapshots']] : []),
      ...(program === 'exchange' ? [[n, 'fixed']] : []),
      ...(program === 'tidal'
        ? [
            [n, 'fixed'],
            [n, 'uncoupled'],
          ]
        : []),
    ]) {
      const id = [program, samples, mode, ticks].join('-');
      const file = join(output, `${id}-native.png`);
      const run = execFileSync(
        resolve(native, program, 'fields.exe'),
        [file, ticks, samples, mode, '--debug'],
        { encoding: 'utf8' },
      );
      assert.match(run, /RTX 4090/);
      const item = await page.evaluate(([t, s, m]) => window.run(t, s, m), [ticks, samples, mode]);
      console.log(id, JSON.stringify(item));
      report.captures[id] = { native: run.trim(), web: item };
      assert.match(JSON.stringify(item), /RTX 4090/);
      if (program === 'probe' && mode === 'snapshots') assert.equal(item.draws, 8);
      if (program === 'exchange') {
        assert.equal(item.result, run.trim().split('Exchange ').at(-1));
        if (!['off', 'clear'].includes(mode)) assert.equal(Number(item.result.split(',')[0]), 8195);
      }
      const img = await page.locator('#view').screenshot({ path: join(output, `${id}-web.png`) });
      assert.deepEqual(errors, []);
      const pair = [PNG.sync.read(readFileSync(file)).data, PNG.sync.read(img).data];
      const diff = compare(id, pair[0], pair[1]);
      assert.ok(diff.mae < 1, `${id} mismatch ${diff.mae}`);
      images[ticks === 1 ? 'initial' : mode] = pair;
    }
    for (const k of [0, 1]) {
      for (const name of ['pause', 'resize', 'resume', 'reset']) {
        const expected = images[name === 'reset' ? 'initial' : 'run'][k];
        const result = compare([program, samples, k, name].join('-'), images[name][k], expected);
        assert.equal(result.peak, 0, `${program} ${name}`);
      }
      assert.ok(
        compare([program, samples, k, 'off'].join('-'), images.run[k], images.off[k]).peak > 10,
      );
      assert.ok(
        compare([program, samples, k, 'initial'].join('-'), images.run[k], images.initial[k]).peak >
          10,
      );
      if (program === 'tidal') {
        for (const [mode, x, y] of [
          ['fixed', 470, 200],
          ['uncoupled', 185, 140],
        ]) {
          let sum = 0;
          for (let j = y; j < y + 60; j++)
            for (let i = x; i < x + 100; i++) {
              const a = pixel(images.run[k], i, j);
              const b = pixel(images[mode][k], i, j);
              for (let c = 0; c < 3; c++) sum += Math.abs(a[c] - b[c]);
            }
          const mae = sum / 18000;
          report.comparisons[[program, samples, k, mode].join('-')] = { mae };
          assert.ok(mae > 3, `${mode} missing interaction ${mae}`);
        }
      }
      if (program === 'exchange') {
        const response = compare(`exchange-${samples}-${k}-fixed`, images.run[k], images.fixed[k]);
        assert.ok(
          response.mae > 2,
          'The returning impulse should move the paddle and affect the stream',
        );
      }
      if (program === 'probe') {
        assert.deepEqual(images.snapshots[k], images.initial[k]);
        expectRGB(images.run[k], 12, 12, [0.04, 1, Math.exp(-1)]);
        expectRGB(images.run[k], 99, 55, [(n * 3) / 60, (n * 6) / 180, (3 * n * (n - 1)) / 600]);
        expectRGB(images.clear[k], 99, 55, [0, 0, 0]);
        assert.deepEqual(pixel(images.run[k], 320, 180), pixel(images.off[k], 320, 180));
      }
      if (program === 'prism') verifyPrism(images, k, samples, n);
    }
  }
  await page.close();
}
server.listen(0, '127.0.0.1');
await once(server, 'listening');
let browser;
try {
  browser = await launch();
  report.browser = browser.version();
  for (const program of ['prism', 'histogram', 'exchange', 'probe', 'tidal', 'plume'])
    await check(browser, program);
  report.ok = true;
} finally {
  save(join(output, 'results.json'), report);
  await browser?.close();
  server.close();
}
