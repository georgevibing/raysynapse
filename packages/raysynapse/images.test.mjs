// Which images of a page the package reads, with stand-ins for the decoder and the canvas of a browser.
//   node --test packages/raysynapse/images.test.mjs
import assert from 'node:assert/strict';
import { join } from 'node:path';
import { after, test } from 'node:test';
import { build } from 'esbuild';

const { outputFiles } = await build({
  entryPoints: [join(import.meta.dirname, 'src/images.ts')], bundle: true, write: false, format: 'esm', logLevel: 'error',
  plugins: [{ name: 'fake', setup(b) {
    b.onResolve({ filter: /\/pictures\.js$/ }, () => ({ path: 'pictures', namespace: 'fake' }));
    b.onLoad({ filter: /^pictures$/, namespace: 'fake' }, () => ({ contents: 'export const readOther = () => ({ width: 9000, height: 1, data: new Uint8Array(36000) });' }));
  } }],
});
const { readImage } = await import('data:text/javascript;base64,' + Buffer.from(outputFiles[0].contents).toString('base64'));

const names = ['ImageData', 'HTMLImageElement', 'OffscreenCanvas', 'createImageBitmap', 'fetch'], saved = names.map((name) => Object.getOwnPropertyDescriptor(globalThis, name));
after(() => names.forEach((name, i) => (saved[i] ? Object.defineProperty(globalThis, name, saved[i]) : delete globalThis[name])));
let open = 0, copies = 0, size = { width: 1, height: 1 };
const stand = {
  ImageData: class { constructor(width, height) { Object.assign(this, { width, height, data: new Uint8ClampedArray(4) }); } },
  HTMLImageElement: class {},
  OffscreenCanvas: class { getContext() { return { drawImage() {}, getImageData: (x, y, width, height) => (++copies, { width, height, data: new Uint8ClampedArray(4) }) }; } },
  createImageBitmap: async (source) => {
    if (source.broken) throw new Error('Unknown format');
    ++open;
    return { ...size, close() { --open; } };
  },
  fetch: async () => new Response('image'),
};
for (const name of names) Object.defineProperty(globalThis, name, { value: stand[name], configurable: true, writable: true });

const refused = (name, width, height, limit) => (error) => {
  assert.equal(error.code, 'asset');
  assert.equal(error.message, `A texture has at most ${limit} pixels on each side on this device, and ${name} has ${width} x ${height}. Scale it down`);
  return true;
};

test('an image that is larger than a texture of the device is refused before its pixels are copied', async () => {
  for (const [width, height] of [[8193, 16], [16, 8193]]) {
    size = { width, height };
    await assert.rejects(readImage({}, true, 8192), refused('the picture', width, height, 8192));
    await assert.rejects(readImage('https://test.invalid/wall.png', true, 8192), refused('https://test.invalid/wall.png', width, height, 8192));
    await assert.rejects(readImage(new ImageData(width, height), true, 8192), refused('the picture', width, height, 8192));
  }
  assert.deepEqual([open, copies], [0, 0], 'Every bitmap is closed and no pixel is copied');
  const file = Object.assign(new Blob(['image']), { name: 'wall.tga', broken: true });
  await assert.rejects(readImage(file, true, 8192), refused('the picture', 9000, 1, 8192));
});

test('the limit is the one of the device', async () => {
  size = { width: 8192, height: 8192 };
  assert.equal((await readImage({}, true, 8192)).width, 8192);
  size = { width: 16384, height: 1 };
  assert.equal((await readImage({}, false, 16384)).width, 16384);
  size = { width: 20000, height: 1 };
  assert.equal((await readImage({}, false, 32768)).width, 20000);
  assert.equal(open, 0);
});
