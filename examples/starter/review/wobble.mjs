// SPDX-License-Identifier: MIT
// Checks that the starter's wobble keeps the robot closed. Run it against a new starter project:
//   node examples/starter/review/wobble.mjs <project> <new output folder> [--web]
// It builds and captures scripted frame 280, where the wobble has run for 40 frames, four times:
//   shipped  shaders/wobble.slang as it is
//   still    the same shader with no push, the shape the wobble starts from
//   hidden   the same shader discarding every pixel, which leaves the scene without the robot
//   torn     the push along the vertex normal, which opens the seams of hard edges
// Each pixel of the robot in a moved frame needs a colour from the still frame within the
// wobble's reach on screen. A gap shows a colour the still robot has nowhere near: the ground
// or the inside of a wheel. Shipped must have at most 20 such pixels and torn more than 20.
// The project's shader is restored afterwards. --web needs Playwright: set STARTER_PLAYWRIGHT.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { PNG } from 'pngjs';
import { serveFolder } from '../package.mjs';

const { positionals: [project, output], values: { web } } = parseArgs({ allowPositionals: true, options: { web: { type: 'boolean' } } });
if (!project || !output)
  throw Error('Run node examples/starter/review/wobble.mjs <project> <new output folder> [--web]');
const FRAME = 280, RADIUS = 8, TOLERANCE = 60, LIMIT = 20; // Pixels, codes, pixels.
const file = join(project, 'shaders', 'wobble.slang');
const shipped = readFileSync(file, 'utf8');
const change = (from, to) => {
  assert(shipped.includes(from), `shaders/wobble.slang no longer has ${from}`);
  return shipped.replace(from, to);
};
const variants = {
  shipped,
  still: change('float h = i.parameters.x *', 'float h = 0 * i.parameters.x *'),
  hidden: change('inout MaterialSurface s) {}', 'inout MaterialSurface s) { discard; }'),
  torn: change('v.position = p + float3(q.x, 0, q.y) * h;', 'v.position = p + i.normal * h;'),
};
mkdirSync(output);

async function capture(name) {
  const built = spawnSync(process.execPath, ['dev.mjs', 'build', ...(web ? ['--web'] : [])], { cwd: project, encoding: 'utf8' });
  assert.equal(built.status, 0, `${name}: build failed\n${built.stdout}${built.stderr}`);
  const png = resolve(output, `${name}.png`);
  if (!web) {
    const player = join(project, 'out', 'windows', 'player', 'playtest.exe');
    const run = spawnSync(player, ['--smoke', String(FRAME), '--capture', png, '--quality', 'high'], { encoding: 'utf8' });
    assert.equal(run.status, 0, `${name}: ${run.stdout}${run.stderr}`);
    return png;
  }
  const playwright = createRequire(import.meta.url)(process.env.STARTER_PLAYWRIGHT || 'playwright');
  const browser = await playwright.chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu'] });
  const server = await serveFolder(join(project, 'out', 'web', 'player'), 'play', 0);
  try {
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 }, deviceScaleFactor: 1 });
    const errors = [];
    page.on('console', (message) => message.type() === 'error' && errors.push(message.text()));
    page.on('pageerror', (error) => errors.push(error.message));
    await page.goto(`http://127.0.0.1:${server.address().port}/play/?smoke=${FRAME}&quality=high`);
    await page.waitForFunction(() => ['failed', 'done'].includes(window.game?.state), null, { timeout: 120000 });
    const game = await page.evaluate(() => ({ state: window.game.state, error: window.game.error }));
    assert.equal(game.state, 'done', `${name}: ${game.error} ${errors.join('\n')}`);
    assert.deepEqual(errors, [], name);
    await page.locator('canvas').first().screenshot({ path: png });
    return png;
  } finally {
    await browser.close();
    server.close();
  }
}

const shots = {};
try {
  for (const [name, text] of Object.entries(variants)) {
    writeFileSync(file, text);
    shots[name] = PNG.sync.read(readFileSync(await capture(name)));
  }
} finally {
  writeFileSync(file, shipped);
}

const { still, hidden } = shots, width = still.width, height = still.height;
const at = (image, i) => image.data.subarray(i * 4, i * 4 + 3);
const differ = (p, q) => Math.max(Math.abs(p[0] - q[0]), Math.abs(p[1] - q[1]), Math.abs(p[2] - q[2]));
// Pixels in a moved frame the still robot cannot explain. Red in the map, the robot grey.
function gaps(name) {
  const moved = shots[name], map = new PNG({ width, height });
  assert.equal(moved.width, width, name);
  let count = 0;
  for (let y = RADIUS; y < height - RADIUS; ++y)
    for (let x = RADIUS; x < width - RADIUS; ++x) {
      const i = y * width + x, p = at(moved, i);
      const robot = differ(at(still, i), at(hidden, i)) > 30 || differ(p, at(hidden, i)) > 30;
      let best = robot ? 255 : 0;
      for (let dy = -RADIUS; dy <= RADIUS && best > TOLERANCE; ++dy)
        for (let dx = -RADIUS; dx <= RADIUS; ++dx) best = Math.min(best, differ(p, at(still, i + dy * width + dx)));
      const gap = best > TOLERANCE;
      count += gap;
      map.data.set(gap ? [255, 0, 0, 255] : robot ? [60, 60, 60, 255] : [0, 0, 0, 255], i * 4);
    }
  writeFileSync(join(output, `gaps-${name}.png`), PNG.sync.write(map));
  return count;
}
const robot = [...Array(width * height).keys()].filter((i) => differ(at(still, i), at(hidden, i)) > 30).length;
const result = { backend: web ? 'webgpu' : 'd3d12', robot, shipped: gaps('shipped'), torn: gaps('torn') };
console.log(JSON.stringify(result));
assert(robot > 10000, `The robot covers ${robot} pixels. Is the camera on it at frame ${FRAME}?`);
assert(result.torn > LIMIT, `The torn control shows ${result.torn} gap pixels, so this check cannot see a tear`);
assert(result.shipped <= LIMIT, `The shipped wobble opens ${result.shipped} gap pixels. See ${join(output, 'gaps-shipped.png')}`);
console.log(`wobble keeps the robot closed on ${result.backend}`);
