// SPDX-License-Identifier: MIT
// Play the District's scripted walk and check what it shows and what it reports.
//   node check.mjs <player folder> <new folder for the frames>          Windows, D3D12
//   node check.mjs --web <player folder> <new folder for the frames>    Chromium, WebGPU
// --web needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';

const web = process.argv[2] === '--web';
const [player, out] = process.argv.slice(web ? 3 : 2).map((path) => resolve(path));
assert(player && out, 'Usage: node check.mjs [--web] <player folder> <new folder for the frames>');
mkdirSync(out);

const WIDTH = 1280, HEIGHT = 720, LAP = 900, LAPS = 5, SETTLED = 2, COMPARE = 500;
const POSED = [150, 215, 430, COMPARE];
// The monitor as the HUD shows it in the corner, and the screen over the street at frame 150.
const INSET = { x: WIDTH - 16 - 288, y: 48, w: 288, h: 162 };
const SCREEN = { x: 520, y: 50, w: 240, h: 130 };
// The line of text that says where the robots are posed.
const STATUS = { x: 0, y: 70, w: WIDTH, h: 44 };
// The back of the player's robot. The camera follows it, so it stays there.
const BODY = { x: 610, y: 510, w: 60, h: 60 };
// GPU and CPU posing compute the same vertices with different arithmetic. A pixel counts as
// different past one colour level, and a triangle edge may land one pixel over in a few places.
// Medium draws the scene at 67% a side, so there one scene pixel covers 2.25 pixels of the frame.
const POSING_LEVELS = 1, POSING_PIXELS = POSED.map((frame) => (frame === 215 ? 18 : 8));

let browser, port, server;
async function open() {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => done(port));
    });
  });
  server = spawn(process.execPath, [resolve(import.meta.dirname, '../../website/serve.mjs'), String(port), player]);
  browser = await chromium.launch({
    channel: 'chromium',
    headless: !process.env.DISTRICT_HEADED,
    args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
      ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])],
  });
}

// Play `frames` scripted frames. Returns the lines the level printed, and saves the last frame.
// `paced` plays in a window at the display's rate, as a player sees it.
async function play(frames, { options = '', capture, paced = false, vsync = true } = {}) {
  if (!web) {
    const args = paced ? ['--tour', String(frames), ...(vsync ? [] : ['--no-vsync'])] : ['--smoke', String(frames)];
    if (capture) args.push('--capture', join(out, capture));
    const run = spawnSync(join(player, 'district.exe'), args, { env: { ...process.env, DISTRICT: options }, encoding: 'utf8' });
    assert.equal(run.status, 0, `district.exe ${args.join(' ')} failed\n${run.stdout}${run.stderr}`);
    return run.stdout.split(/\r?\n/);
  }
  const page = await browser.newPage({ viewport: { width: WIDTH, height: HEIGHT }, deviceScaleFactor: 1 });
  const lines = [];
  page.on('console', (message) => lines.push(message.text()));
  page.on('pageerror', (error) => lines.push(`page error ${error.message}`));
  for (let tries = 0; ; ++tries) {
    try {
      await page.goto(`http://127.0.0.1:${port}/?smoke=${frames}&quality=high&district=${options}`);
      break;
    } catch (error) {
      if (tries === 20) throw error;
      await new Promise((done) => setTimeout(done, 100));
    }
  }
  await page.waitForFunction(() => ['done', 'failed'].includes(window.game?.state), null, { timeout: 60000 + frames * 100 });
  const state = await page.evaluate(() => window.game);
  assert.equal(state.state, 'done', `The page stopped. ${state.error}\n${lines.join('\n')}`);
  if (capture) writeFileSync(join(out, capture), await page.locator('#view').screenshot());
  await page.close();
  const errors = lines.filter((line) => /error|uncaptured/i.test(line));
  assert.deepEqual(errors, [], 'The browser reported errors');
  return lines;
}

const image = (name) => PNG.sync.read(readFileSync(join(out, name)));
const inside = (box, x, y) => x >= box.x && x < box.x + box.w && y >= box.y && y < box.y + box.h;
// Pixels where two frames differ by more than `levels`, counted where `where` says.
function differing(a, b, where = () => true, levels = 0) {
  const first = image(a), second = image(b);
  assert.deepEqual([first.width, first.height, second.width, second.height], [WIDTH, HEIGHT, WIDTH, HEIGHT], `${a} and ${b} must be ${WIDTH}x${HEIGHT}`);
  let count = 0;
  for (let y = 0; y < HEIGHT; ++y)
    for (let x = 0; x < WIDTH; ++x) {
      if (!where(x, y)) continue;
      const at = (y * WIDTH + x) * 4;
      if ([0, 1, 2].some((c) => Math.abs(first.data[at + c] - second.data[at + c]) > levels)) ++count;
    }
  return count;
}
// How many different colours a part of a frame holds. A blank screen has one.
function colours(name, box) {
  const picture = image(name), seen = new Set();
  for (let y = box.y; y < box.y + box.h; ++y)
    for (let x = box.x; x < box.x + box.w; ++x) {
      const at = (y * WIDTH + x) * 4;
      seen.add((picture.data[at] << 16) | (picture.data[at + 1] << 8) | picture.data[at + 2]);
    }
  return seen.size;
}
// The mean difference between two frames inside a box, in colour levels.
function change(a, b, box) {
  const first = image(a), second = image(b);
  let sum = 0;
  for (let y = box.y; y < box.y + box.h; ++y)
    for (let x = box.x; x < box.x + box.w; ++x) {
      const at = (y * WIDTH + x) * 4;
      sum += Math.max(...[0, 1, 2].map((c) => Math.abs(first.data[at + c] - second.data[at + c])));
    }
  return sum / (box.w * box.h);
}
const fields = (line) => Object.fromEntries([...line.matchAll(/(\w+)=([^\s,]+)/g)].map(([, key, value]) => [key, Number.isNaN(Number(value)) ? value : Number(value)]));
const find = (lines, start) => lines.filter((line) => line.startsWith(start));

if (web) await open();
try {
  // 1. Frames. Each run starts the level again and stops at the frame it saves. Fixed exposure,
  // so the comparisons see posing and views, not adaptation.
  // High at 150 and 500, medium at 215 and low at 430.
  for (const frame of [89, 95, ...POSED]) await play(frame + 1, { options: 'manual', capture: `${frame}.png` });
  for (const frame of POSED) await play(frame + 1, { options: 'cpu,manual', capture: `${frame}-cpu.png` });
  await play(COMPARE + 1, { options: 'main,manual', capture: 'main.png' });
  await play(COMPARE + 1, { options: 'monitor,manual', capture: 'monitor.png' });

  const clothes = change('89.png', '95.png', BODY);
  assert(clothes > 25, `Other clothes changed the robot by only ${clothes.toFixed(1)} levels`);
  assert(colours('150.png', INSET) > 500 && colours('150.png', SCREEN) > 500, 'The monitor is blank');
  assert(differing('95.png', '150.png', (x, y) => inside(INSET, x, y)) > 1000, 'The monitor did not change between frames');
  // Two views in one frame use one pose of every character. Each view drawn alone must match.
  const alone = [differing(`${COMPARE}.png`, 'main.png', (x, y) => !inside(INSET, x, y)),
    differing(`${COMPARE}.png`, 'monitor.png', (x, y) => inside(INSET, x, y))];
  assert.deepEqual(alone, [0, 0], 'A view drawn with the other differs from the same view drawn alone');
  assert(differing('main.png', 'monitor.png', (x, y) => inside(INSET, x, y)) > 1000, 'The single views were not single');
  // Shadows and motion with GPU posing must match CPU posing, which sends finished vertices.
  const posing = POSED.map((frame) => differing(`${frame}.png`, `${frame}-cpu.png`, (x, y) => !inside(STATUS, x, y), POSING_LEVELS));
  assert(posing.every((pixels, i) => pixels <= POSING_PIXELS[i]), `GPU and CPU posing differ in ${posing} pixels of four frames`);
  console.log(`frames passed: clothes changed the robot by ${clothes.toFixed(0)} levels, each view alone matches, ` +
    `GPU and CPU posing differ in ${posing.join(', ')} pixels of ${WIDTH * HEIGHT}`);

  // Both wet views report their actual technique at startup and when the quality changes.
  const wet = find(await play(216, { options: 'manual,dusk,lamp,wet', capture: 'wet.png' }), 'district reflections').map(fields);
  for (const [frame, views] of [[0, [['feed', 0], ['high', 1]]], [202, [['feed', 0], ['medium', 1]]]])
    assert.deepEqual(wet.filter(v => v.frame === frame).map(v => [v.view, v.target]), views);
  for (const view of wet) {
    assert(['planar', 'screen'].includes(view.technique), JSON.stringify(view));
    assert.equal(view.plane, view.technique === 'planar' ? 0 : -1, JSON.stringify(view));
    assert.equal(view.probe, 0, 'This street has no local probe');
  }
  console.log('district wet views', wet);

  // 2. Automatic exposure through the passing cloud: frames 600 to 719 are 4 EV darker.
  const readings = find(await play(801, { capture: 'sun-adapted.png' }), 'district exposure').map(fields);
  for (const [frame, name] of [[604, 'cloud-falls'], [719, 'cloud-adapted'], [724, 'sun-returns']])
    await play(frame + 1, { capture: `${name}.png` });
  const at = (frame) => readings.find((r) => r.frame === frame);
  const opened = at(600).ev100 - at(720).ev100, closed = at(780).ev100 - at(720).ev100;
  assert(opened > 2.5, `The exposure opened ${opened.toFixed(2)} EV under the cloud`);
  // ev100 includes District's +0.7 EV compensation; metered does not.
  assert(closed > 2.5 && Math.abs(at(780).ev100 + 0.7 - at(780).metered) < 0.5, `The exposure closed ${closed.toFixed(2)} EV after it`);
  const mean = (name) => {
    const image = PNG.sync.read(readFileSync(join(out, name)));
    let sum = 0;
    for (let i = 0; i < image.data.length; i += 4) sum += image.data[i] + image.data[i + 1] + image.data[i + 2];
    return sum / (image.data.length * 0.75);
  };
  const levels = Object.fromEntries(['cloud-falls', 'cloud-adapted', 'sun-returns', 'sun-adapted'].map((n) => [n, mean(`${n}.png`).toFixed(1)]));
  assert(+levels['cloud-adapted'] > +levels['cloud-falls'] && +levels['sun-returns'] > +levels['sun-adapted'],
    `Adaptation did not show: mean levels ${JSON.stringify(levels)}`);
  console.log(`exposure passed: opened ${opened.toFixed(2)} EV under the cloud and closed ${closed.toFixed(2)} EV after it, ` +
    `mean levels ${JSON.stringify(levels)}`);

  // 3. Laps at the display's rate.
  const laps = await play(LAP * LAPS, { paced: true });
  const setup = find(laps, 'district posing=')[0];
  assert.equal(setup, `district posing=gpu loading=${web ? 'steps' : 'worker'}`, 'The level did not run as intended');
  const events = find(laps, 'district frame=');
  const count = (text) => events.filter((line) => line.includes(text)).length;
  assert(count('loaded block') > 40 && count('dropped block') > 10, 'Blocks did not stream');
  assert.equal(find(laps, 'district Block').length, 0, 'A block failed to load');
  assert.deepEqual([count('changed clothes'), count('quality to medium'), count('quality to low'), count('quality to high'), count('of the crowd left'),
    count('of the crowd changed')], [3 * LAPS, LAPS, LAPS, LAPS, LAPS, LAPS], 'The script did not play');
  // Frames over 33 ms. The first six frames are the start of the renderer, not a change in play.
  const slow = find(laps, 'district slow').filter((line) => fields(line).frame >= 6);
  for (const line of find(laps, 'district slow')) console.log(' ', line);
  const unexplained = slow.filter((line) => /why=$/.test(line.trim()));
  assert.deepEqual(unexplained, [], 'A frame over 33 ms has no cause');
  const memory = find(laps, 'district lap=').map(fields);
  assert.equal(memory.length, LAPS);
  for (const line of memory) console.log(' ', JSON.stringify(line));
  // The first laps find the level's largest moment. After them nothing may grow.
  for (const lap of memory.slice(SETTLED + 1))
    for (const key of ['reserved', 'skinning', 'views', 'scene'])
      assert(lap[key] <= memory[SETTLED][key], `${key} grew after lap ${SETTLED}: ${lap[key]} MiB from ${memory[SETTLED][key]} MiB`);
  assert(memory.at(-1).process <= memory[SETTLED].process * 1.05, 'Process memory climbs from lap to lap');
  console.log(`laps passed: ${LAPS} laps, ${slow.length} frames over 33 ms after the start, storage settled at ` +
    `${memory.at(-1).reserved + memory.at(-1).skinning + memory.at(-1).views} MiB`);

  // 4. A crowd posed on the GPU and on the CPU, and a city loaded at once or a block a frame.
  for (const options of ['', 'cpu']) {
    const lines = await play(560, { options, paced: true, vsync: false });
    console.log(' ', find(lines, 'district crowd')[0], `slow=${find(lines, 'district slow').length}`);
  }
  for (const options of ['', 'burst'])
    console.log(' ', options || 'one block a frame', find(await play(40, { options, paced: true, vsync: false }), 'district start')[0]);
} finally {
  await browser?.close();
  server?.kill();
}
