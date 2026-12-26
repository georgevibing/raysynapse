// Closing a pipeline in a browser gives its card memory back at once, not when the browser collects its garbage.
//   node memory.mjs <player folder>
// Each page draws two shots in turn, ten times. Every shot opens a new pipeline in place of the last one. The buffers and
// textures that live after the first turn must be all that live after any other. Then the two start without a pause, so
// that a pipeline closes while its results are still on their way. The browser must not report an error.
// Needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { resolve } from 'node:path';

const PAGES = ['focus', 'fog', 'panes', 'baked', 'clusters', 'culling'], TIMES = 10;
const [player] = process.argv.slice(2);
if (!player) throw Error('Usage: node memory.mjs <player folder>');

// Counts what every device of the page makes, in bytes, and takes off what the program destroys. What the browser collects
// by itself stays in the sum: the point is that the program does not leave it to that. Small buffers that bring results
// back are counted apart. A pipeline makes another one when all of its own are still on their way, so how many there are
// depends on how fast the browser answers. And one that is on its way when its pipeline closes goes a moment later. So
// their number differs a little from turn to turn, and it only must not grow.
const count = () => {
  const book = (window.memory = { live: 0, made: 0, things: 0, readbacks: 0 }), sizes = new WeakMap(), back = new WeakSet();
  const texel = (format) => /^bc|^etc|^eac|^astc/.test(format) ? 1 : ((/^[rgba]+/.exec(format)?.[0].length ?? 1) * (Number(/\d+/.exec(format)?.[0]) || 32)) / 8;
  const area = ({ size, format, mipLevelCount = 1, sampleCount = 1 }) => {
    const [w, h = 1, d = 1] = Symbol.iterator in size ? [...size] : [size.width, size.height, size.depthOrArrayLayers];
    let sum = 0;
    for (let level = 0; level < mipLevelCount; ++level) sum += Math.max(1, w >> level) * Math.max(1, h >> level) * d;
    return sum * texel(format) * sampleCount;
  };
  for (const [make, type, bytes] of [['createBuffer', GPUBuffer, (desc) => desc.size], ['createTexture', GPUTexture, area]]) {
    const create = GPUDevice.prototype[make], { destroy } = type.prototype;
    GPUDevice.prototype[make] = function (desc) {
      const thing = create.call(this, desc), size = bytes(desc), reads = make === 'createBuffer' && desc.usage & GPUBufferUsage.MAP_READ;
      book.made += size;
      if (reads) sizes.set(thing, 0), ++book.readbacks;
      else sizes.set(thing, size), book.live += size, ++book.things;
      if (reads) back.add(thing);
      return thing;
    };
    type.prototype.destroy = function () {
      if (back.delete(this)) --book.readbacks;
      else if (sizes.has(this)) book.live -= sizes.get(this), --book.things;
      sizes.delete(this);
      return destroy.call(this);
    };
  }
};

const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
const port = await new Promise((done) => {
  const probe = createServer().listen(0, '127.0.0.1', () => { const { port } = probe.address(); probe.close(() => done(port)); });
});
const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../website/serve.mjs'), String(port), player]);
const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu', ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])] });
const MB = (bytes) => (bytes / 1048576).toFixed(1), failed = [];
try {
  for (const name of PAGES) {
    const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
    await page.addInitScript(count);
    for (let tries = 0; ; ++tries) try { await page.goto(`http://127.0.0.1:${port}/?${name}`); break; } catch (error) {
      if (tries === 20) throw error;
      await new Promise((done) => setTimeout(done, 100));
    }
    await page.evaluate(() => window.ready);
    // Some shots share a pipeline. Take the first that opens another one, and after which shot 0 does so too.
    const other = await page.evaluate(async () => {
      const opens = async (shot) => {
        const { made } = window.memory;
        await window.draw(shot);
        return window.memory.made > made + 1e6;
      };
      await window.draw(0);
      for (let shot = 0; shot < 40; ++shot) if (await opens(shot) && await opens(0)) return shot;
      throw Error('No shot opens another pipeline');
    });
    const seen = [];
    for (let i = 0; i < TIMES; ++i) seen.push(await page.evaluate(async (other) => {
      await window.draw(0);
      await window.draw(other);
      await new Promise((done) => setTimeout(done, 100)); // Read-backs of the closed pipeline arrive.
      return { ...window.memory };
    }, other));
    const [first, last] = [seen[0], seen.at(-1)];
    console.log(`${name}, shots 0 and ${other}: ${MB(first.live)} MB in ${first.things} after the first turn, ${MB(last.live)} MB in ${last.things} after ${TIMES}. ${MB(last.made)} MB made. Read-backs: ${seen.map((one) => one.readbacks).join(' ')}`);
    try {
      for (let i = 1; i < TIMES; ++i) assert.ok(seen[i].made > seen[i - 1].made + 1e6, `${name} opens no new pipeline, so it shows nothing`);
      assert.deepEqual(seen.map(({ live }) => live), seen.map(() => first.live), `${name} leaves memory behind`);
      const most = Math.max(...seen.slice(0, 3).map((one) => one.readbacks));
      assert.ok(seen.slice(3).every((one) => one.readbacks <= most + 6), `${name} leaves read-backs behind`);
      await page.evaluate(async (other) => {
        await Promise.all([window.draw(0), window.draw(other), window.draw(0)]);
        await new Promise((done) => setTimeout(done, 300));
        if (window.errors.length) throw Error(window.errors.join('\n'));
      }, other);
    } catch (error) { failed.push(error.message); }
    await page.close();
  }
} finally {
  await browser.close();
  server.kill();
}
if (failed.length) throw Error(failed.join('\n'));
console.log('memory: passed');
