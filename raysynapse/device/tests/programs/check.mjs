// SPDX-License-Identifier: MIT
// Runs raysynapse-program-tests on one API and compares its pictures, then runs it with its files left alone, which has to fail.
//   node check.mjs --api <d3d12|vulkan> --program <raysynapse-program-tests.exe> --out <new folder>
//   node check.mjs --api webgpu --program <folder of the page> --out <new folder>
//   node check.mjs --self-test
// Needs pngjs, and Playwright for a browser. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cpSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { dirname, extname, join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { PNG } from 'pngjs';

const width = 288, height = 192, program = 'physical-scene-ps';
export const steps = ['stock', 'hosted', 'surface', 'vertex', 'resolve', 'returned', 'toggled', 'cut', 'kept', 'missing', 'restored',
  'damaged', 'repaired', 'direct', 'before', 'during', 'swapped', 'back'];
const refused = ['missing', 'damaged'];

// Pixels with another colour, and their columns.
function differences(a, b) {
  let count = 0, left = width, right = -1;
  for (let i = 0; i < a.length; i += 4)
    if (a[i] !== b[i] || a[i + 1] !== b[i + 1] || a[i + 2] !== b[i + 2]) {
      const x = i / 4 % width;
      ++count, left = Math.min(left, x), right = Math.max(right, x);
    }
  return { count, left, right };
}
// `results` has a picture or the reason of a refusal for each step. Returns what to print.
export function grade(results) {
  assert.deepEqual(Object.keys(results), steps, 'Missing steps');
  const text = [];
  for (const name of refused) {
    assert(results[name].refused, `The ${name} program was not refused`);
    assert(results[name].refused.includes(program), `The refusal does not name ${program}: ${results[name].refused}`);
    text.push(`Refused the ${name} program by name: ${results[name].refused.replace(/\s+/g, ' ').slice(0, 200)}`);
  }
  for (const [name, { rgba, refused: why }] of Object.entries(results))
    if (!refused.includes(name)) {
      assert(rgba, `No picture for ${name}: ${why}`);
      assert.equal(rgba.length, width * height * 4, `Wrong size of ${name}`);
      assert(new Set(new Uint32Array(Uint8Array.from(rgba).buffer)).size > 3, `The picture of ${name} is empty`);
    }
  const equal = (a, b, why) => {
    const { count } = differences(results[a].rgba, results[b].rgba);
    assert.equal(count, 0, `${count} pixels of ${a} and ${b} differ`);
    text.push(`${a} equals ${b}: ${why}`);
  };
  const apart = (a, b, least = 800) => {
    const found = differences(results[a].rgba, results[b].rgba);
    assert(found.count >= least, `Only ${found.count} pixels of ${a} and ${b} differ`);
    text.push(`${a} changes ${found.count} pixels of ${b}`);
    return found;
  };
  equal('hosted', 'stock', 'programs of the game wait without an effect');
  apart('surface', 'stock');
  apart('vertex', 'stock');
  apart('vertex', 'surface');
  assert(apart('resolve', 'stock').left === width / 2, 'The resolve of the game did not keep to its half');
  equal('returned', 'stock', 'the stock programs draw again');
  equal('toggled', 'cut', 'the history starts again where the resolve of the game is turned on and off');
  apart('kept', 'cut', 1); // Otherwise the last frame would not show its history, and the line above would say nothing.
  equal('restored', 'stock', 'the missing program is back');
  equal('repaired', 'stock', 'the damaged program left nothing behind');
  equal('before', 'surface', 'the same program in a new game');
  equal('during', 'before', 'a running game keeps its programs while the files change');
  apart('direct', 'before');
  equal('swapped', 'direct', 'the first picture after the exchange shows the new program');
  equal('back', 'before', 'the first program again');
  return text;
}

function native(exe, out, control) {
  const shaders = join(out, 'shaders'), pictures = join(out, 'pictures');
  cpSync(join(dirname(resolve(exe)), 'shaders'), shaders, { recursive: true });
  // The driver's results stay on disk between the starts, where an old one could come back.
  const env = { ...process.env, RAYSYNAPSE_PSO_CACHE: resolve(out, 'cache') };
  mkdirSync(env.RAYSYNAPSE_PSO_CACHE);
  const run = spawnSync(resolve(exe), [shaders, pictures, ...control ? ['control'] : []], { encoding: 'utf8', timeout: 60_000, env, windowsHide: true });
  writeFileSync(join(out, 'program.log'), run.stdout + run.stderr);
  rmSync(shaders, { recursive: true });
  rmSync(env.RAYSYNAPSE_PSO_CACHE, { recursive: true });
  assert.equal(run.status, 0, `The program ended with ${run.status ?? run.signal}: ${run.stderr.slice(-600)}`);
  const why = Object.fromEntries([...run.stdout.matchAll(/^Refused (\w+): (.+)$/gm)].map(([, name, text]) => [name, text]));
  return { adapter: run.stdout.match(/^Adapter (.+)$/m)?.[1].trim(), results: Object.fromEntries(steps.map(name => {
    const file = join(pictures, name + '.png');
    return [name, existsSync(file) ? { rgba: PNG.sync.read(readFileSync(file)).data } : { refused: why[name] }];
  })) };
}

async function web(folder, out, control) {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const types = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm' };
  const files = new Map(['index.html', 'raysynapse-program-tests.js', 'raysynapse-program-tests.wasm', 'raysynapse-program-tests.data']
    .map(name => ['/' + name, readFileSync(join(folder, name))]));
  const server = createServer((request, response) => {
    const name = request.url === '/' ? '/index.html' : request.url, body = files.get(name);
    response.writeHead(body ? 200 : 404, { 'Content-Type': types[extname(name)] ?? 'application/octet-stream' }).end(body);
  });
  await new Promise(done => server.listen(0, '127.0.0.1', done));
  const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-webgpu-developer-features', '--enable-unsafe-webgpu', '--force-high-performance-gpu', ...process.platform === 'win32' ? ['--use-angle=d3d11'] : []] });
  try {
    const page = await browser.newPage();
    await page.goto(`http://127.0.0.1:${server.address().port}/`);
    const adapter = await page.evaluate(() => window.ready), results = {}, log = ['Adapter ' + JSON.stringify(adapter)];
    for (const name of steps) {
      const { rgba, ...rest } = await page.evaluate(([name, control]) => window.step(name, control), [name, control]);
      results[name] = { ...rest, ...rgba && { rgba: Buffer.from(rgba, 'base64') } };
      log.push(`${rgba ? 'Drew' : 'Refused'} ${name} ${JSON.stringify(rest)}`);
      if (rgba) {
        const png = new PNG({ width, height });
        png.data = results[name].rgba;
        mkdirSync(join(out, 'pictures'), { recursive: true });
        writeFileSync(join(out, 'pictures', name + '.png'), PNG.sync.write(png));
      }
    }
    writeFileSync(join(out, 'program.log'), log.join('\n') + '\n');
    return { adapter: adapter.description, results };
  } finally {
    await browser.close();
    server.close();
  }
}

// Pictures that pass, drawn here.
function example() {
  const paint = colour => {
    const data = Buffer.alloc(width * height * 4, 255);
    for (let i = 0; i < width * height; ++i) for (let c = 0; c < 3; ++c) data[4 * i + c] = colour(i % width, Math.floor(i / width))[c];
    return data;
  };
  const stock = paint((x, y) => [x % 200, y, 40]);
  const inside = x => x > 40 && x < 90;
  const surface = paint((x, y) => inside(x) ? [9, 200, 9] : [x % 200, y, 40]), other = paint((x, y) => inside(x) ? [9, 9, 200] : [x % 200, y, 40]);
  const pictures = { surface, before: surface, during: surface, back: surface, direct: other, swapped: other, kept: other,
    vertex: paint((x, y) => inside(x - 9) ? [70, 9, 9] : [x % 200, y, 40]), resolve: paint((x, y) => x < width / 2 ? [x % 200, y, 40] : [40, y, x % 200 + 1]) };
  return Object.fromEntries(steps.map(name => [name, refused.includes(name) ? { refused: `Missing ${program}.wgsl` } : { rgba: pictures[name] ?? stock }]));
}
function selfTest() {
  assert.equal(grade(example()).length, 17);
  const code = { ...example(), damaged: { refused: 'Create pipeline failed (HRESULT 0x80070057)' } };
  assert.throws(() => grade(code), /does not name/);
  const wrong = [
    [r => { r.missing = r.stock; }, /missing program was not refused/],
    [r => { r.damaged = { refused: 'Out of memory' }; }, /does not name/],
    [r => { r.swapped = r.before; }, /swapped and direct differ/],
    [r => { r.repaired = r.surface; }, /repaired and stock differ/],
    [r => { r.returned = r.resolve; }, /returned and stock differ/],
    [r => { r.toggled = r.resolve; }, /toggled and cut differ/],
    [r => { r.kept = r.cut; }, /Only 0 pixels of kept/],
    [r => { r.vertex = r.stock; }, /Only 0 pixels of vertex/],
    [r => { r.back = { refused: 'Lost' }; }, /No picture for back/],
    [r => { delete r.back; }, /Missing steps/],
  ];
  for (const [change, reason] of wrong) {
    const results = example();
    change(results);
    assert.throws(() => grade(results), reason);
  }
  console.log('Passed synthetic program pictures and refusals');
}

const { values } = parseArgs({ options: { api: { type: 'string' }, program: { type: 'string' }, out: { type: 'string' }, 'self-test': { type: 'boolean' } } });
if (values['self-test']) selfTest();
else {
  const { api, program: from, out } = values;
  if (!['d3d12', 'vulkan', 'webgpu'].includes(api) || !from || !out) throw Error('Usage: node check.mjs --api <d3d12|vulkan|webgpu> --program <program or page folder> --out <new folder>');
  const run = api === 'webgpu' ? web : native;
  for (const part of ['checked', 'control']) mkdirSync(join(out, part), { recursive: true });
  const { adapter, results } = await run(from, join(out, 'checked'), false);
  assert(adapter, 'The adapter has no name');
  console.log(`Adapter ${adapter}`);
  for (const line of grade(results)) console.log(line);
  for (const [name, { rgba }] of Object.entries(results)) if (rgba) console.log(`Picture ${name} ${createHash('sha256').update(rgba).digest('hex')}`);
  const left = await run(from, join(out, 'control'), true);
  let found = '';
  try { grade(left.results); } catch (error) { found = error.message; }
  assert.match(found, /^The missing program was not refused/, 'The run without a changed file failed for another reason, or passed');
  console.log(`Control rejected: ${found}`);
  console.log(`Passed program overrides, refusals and exchanges on ${api}`);
}
