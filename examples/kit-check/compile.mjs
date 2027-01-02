// SPDX-License-Identifier: MIT
// Whether the graphics driver of this computer takes the camera programs of a build. It compiles and draws nothing.
//   node compile.mjs <folder with .wgsl files> [<word>...]
//     each program that has the air of the open sky, whole and in the shorter versions that games ask for most. Words choose
//     programs by their names, such as lobes. The whole kit check takes 14 minutes on an M5
// A driver can refuse a program that every other one takes. Apple's compiler did, for a shader with lobes under a sky. So run
// this on a real Mac before a release. GitHub has none with a graphics card, and only the driver knows the answer.
// Needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:http';
import { join } from 'node:path';

const [folder, ...words] = process.argv.slice(2);
if (!folder || !existsSync(folder)) throw Error('Name the folder with the .wgsl files of a build, such as out/kit-web/kit-check-shaders');
const require = createRequire(import.meta.url), { chromium } = require(process.env.PLAYWRIGHT_PATH || 'playwright');

const PART = {};
for (const [, name, value] of readFileSync(new URL('../../raysynapse/device/shaders/constants.slang', import.meta.url), 'utf8').matchAll(/PART_(\w+)\s*=\s*(\d+)u/g))
  PART[name] = Number(value);
const parts = (...names) => names.reduce((sum, name) => sum | (PART[name] ?? (() => { throw Error(`constants.slang has no PART_${name}`); })()), 0);
// The part of the bodies, 32, is a constant of its own.
const ALL = 4095 & ~32 | parts('CUTAWAYS', 'CONTACT', 'CONTACT_LAMPS'), clear = parts('AIR', 'EFFECTS'), usual = clear | PART.DETAIL;
const lamps = parts('LAMP_PAGES', 'LAMP_LISTS', 'CONTACT', 'CONTACT_LAMPS');
const versions = [
  ['the whole program, sky and weather', ALL | parts('AIR', 'WEATHER'), 1], ['the whole program, sky', ALL | PART.AIR, 1],
  ['clear air', clear, 0], ['a game', usual, 0], ['with weather', usual | PART.WEATHER, 0], ['with lightning', usual | parts('WEATHER', 'FLASH'), 0],
  ['with lamps', usual | lamps, 0], ['a parallel camera', usual | PART.RARE, 0],
  ['with weather, lamps, coats and cutaways', usual | lamps | parts('WEATHER', 'COATS', 'CUTAWAYS'), 0],
];

const texts = new Map(readdirSync(folder).filter((name) => name.endsWith('.wgsl')).map((name) => [name.slice(0, -5), readFileSync(join(folder, name), 'utf8')]));
const programs = [...texts].filter(([name, text]) => name.endsWith('-ps') && /@id\(14\)/.test(text) && /airPath/.test(text) && words.every((word) => name.includes(word)));
if (!programs.length) throw Error('No camera program with the air of the sky is there');
const vertices = (name) => ['scene-vs', 'page-vs', 'pages-scene-vs'].map((vertex) => texts.get((name.startsWith('baked-') ? 'baked-' : '') + vertex)).filter(Boolean);

const server = createServer((_, answer) => { answer.setHeader('content-type', 'text/html'); answer.end('<!doctype html>'); }).listen(0, '127.0.0.1');
await new Promise((done) => server.on('listening', done));

async function open() {
  const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', ...(process.platform === 'darwin' ? ['--use-angle=metal'] : [])] });
  const page = await browser.newPage();
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  const card = await page.evaluate(async () => {
    const adapter = await navigator.gpu?.requestAdapter({ powerPreference: 'high-performance' });
    if (adapter?.info.isFallbackAdapter !== false) return '';
    const most = {};
    for (const name in adapter.limits) if (typeof adapter.limits[name] === 'number' && !/subgroup/i.test(name)) most[name] = adapter.limits[name];
    const features = ['float32-filterable', 'float32-blendable', 'rg11b10ufloat-renderable', 'primitive-index', 'shader-f16'].filter((name) => adapter.features.has(name));
    window.gpu = await adapter.requestDevice({ requiredLimits: most, requiredFeatures: features });
    return `${adapter.info.vendor} ${adapter.info.architecture}`;
  });
  if (!card) { await browser.close(); throw Error('This computer has no graphics card for WebGPU'); }
  return { browser, page, card };
}
// Resolves with '' when the driver takes it, and with the reason otherwise.
const compile = (page, [name, , set, bodies]) => page.evaluate(async ({ pixel, vertices, set, bodies, salt }) => {
  // One number of its own, so that no cache answers for the compiler.
  const own = (text) => gpu.createShaderModule({ code: `${text}\nconst salt_of_this_run : f32 = ${salt}.0f;\n`.replace(/65504\.0f/, `${65504 - (salt % 997) / 1000}f`) });
  const entry = (text, stage) => new RegExp(`@${stage}[^]*?fn (\\w+)`).exec(text)[1], constants = { 14: set };
  if (/@id\(13\)/.test(pixel)) constants[13] = bodies;
  // What it writes. Without a target the compiler would leave out everything that leads to it.
  const result = /@fragment[^]*?\)\s*->\s*(\w+)/.exec(pixel)?.[1], targets = [];
  for (const [, at] of (new RegExp(`struct ${result}\\s*\\{([^}]*)\\}`).exec(pixel)?.[1] ?? '').matchAll(/@location\((\d+)\)/g)) targets[at] = { format: 'rgba16float' };
  if (!targets.length) return 'this check does not see what the program writes';
  const kinds = { 'vec4<f32>': 'float32x4', 'vec3<f32>': 'float32x3', 'vec2<f32>': 'float32x2', f32: 'float32', u32: 'uint32', 'vec4<u32>': 'uint32x4', 'vec2<u32>': 'uint32x2' };
  let why = 'no vertex shader is there';
  for (const vertex of vertices) {
    const attributes = [...(/struct vertexInput[^{]*\{([^}]*)\}/.exec(vertex)?.[1] ?? '').matchAll(/@location\((\d+)\)\s*\w+\s*:\s*(vec\d<\w+>|\w+)/g)]
      .map(([, at, type], i) => ({ shaderLocation: Number(at), offset: 16 * i, format: kinds[type] }));
    try {
      await gpu.createRenderPipelineAsync({
        layout: 'auto', vertex: { module: own(vertex), entryPoint: entry(vertex, 'vertex'), buffers: [{ arrayStride: 16 * attributes.length, attributes }] },
        fragment: { module: own(pixel), entryPoint: entry(pixel, 'fragment'), constants, targets },
        depthStencil: { format: 'depth32float', depthWriteEnabled: true, depthCompare: 'less-equal' },
      });
      return '';
    } catch (error) {
      why = `${error.reason ?? 'error'}: ${String(error.message).split('\n')[0].slice(0, 400)}`;
      if (error.reason !== 'validation') break; // That one is the driver's. Otherwise this vertex shader may not fit.
    }
  }
  return why;
}, { pixel: texts.get(name), vertices: vertices(name), set, bodies, salt: Math.floor(Math.random() * 1e6) + 1 });
const within = (promise, seconds) => { let guard; return Promise.race([promise, new Promise((done) => { guard = setTimeout(() => done(`no answer in ${seconds} seconds`), seconds * 1000); })]).finally(() => clearTimeout(guard)); };

const begin = Date.now(), jobs = programs.flatMap(([name]) => versions.map(([what, set, bodies]) => [name, what, set, bodies])), again = [];
let card = '';
try {
  // Some hundred compiles in one browser hold its memory, so a new one comes now and then. Three at once keep the computer usable.
  for (let from = 0; from < jobs.length; from += 90) {
    const { browser, page, card: found } = await open();
    card = found;
    try {
      const queue = jobs.slice(from, from + 90);
      await Promise.all([0, 1, 2].map(async () => { for (let job; (job = queue.shift());) if (await within(compile(page, job), 60)) again.push(job); }));
    } finally { await browser.close(); }
  }
  // A compiler that stops takes those beside it along. Each gets a second try alone.
  const refused = [];
  for (const job of again) {
    const { browser, page } = await open();
    try { const why = await within(compile(page, job), 60); if (why) refused.push([job, why]); } finally { await browser.close(); }
  }
  for (const [name, list] of Object.entries(Object.groupBy(refused, ([[name]]) => name)))
    console.log(`REFUSED ${name}: ${list.map(([[, what, set]]) => `${what} (${set})`).join(', ')}. ${list[0][1]}`);
  console.log(`${card}: ${refused.length ? `${refused.length} of ${jobs.length} programs refused` : `takes all ${jobs.length} programs`}, ${Math.round((Date.now() - begin) / 1000)} s`);
  process.exitCode = refused.length ? 1 : 0;
} finally { server.close(); }
