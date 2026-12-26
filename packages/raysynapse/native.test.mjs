// What the package does around a call into its WebAssembly module, with a small module in its place.
//   node --test packages/raysynapse/native.test.mjs
import assert from 'node:assert/strict';
import { join } from 'node:path';
import test from 'node:test';
import { build } from 'esbuild';

/** A module whose calls take stack and throw as C++ does: nothing puts the stack back. */
const fake = `export default async () => {
  let stack = 1000;
  const words = new Uint32Array(64);
  return globalThis.fakeModule = {
    HEAPU8: new Uint8Array(words.buffer), HEAPU32: words, specialHTMLTargets: {},
    layoutTable: () => 0, layoutSize: () => 0,
    stackSave: () => stack, stackRestore: (to) => { stack = to; },
    getExceptionMessage: () => ['std::runtime_error', stack > 0 ? 'The card refused' : 'garbage'], decrementExceptionRefcount() {},
    Renderer: class {
      resetHistory() { stack -= 100; if (stack < 0) throw new RangeError('memory access out of bounds'); throw { cpp: true }; }
      started() { stack -= 100; stack += 100; return true; }
      delete() {}
    },
  };
};`;

test('a call that fails again and again leaves the stack of the module as it was', async () => {
  const { outputFiles } = await build({
    entryPoints: [join(import.meta.dirname, 'src/native.ts')], bundle: true, write: false, format: 'esm', logLevel: 'error',
    plugins: [{ name: 'fake', setup(b) {
      b.onResolve({ filter: /\/raysynapse\.js$/ }, () => ({ path: 'fake', namespace: 'fake' }));
      b.onLoad({ filter: /^fake$/, namespace: 'fake' }, () => ({ contents: fake }));
      // The layout of the options comes from the real module, and no call here reads it.
      b.onResolve({ filter: /\/options\.js$/ }, () => ({ path: 'options', namespace: 'fake' }));
      b.onLoad({ filter: /^options$/, namespace: 'fake' }, () => ({ contents: 'export const readLayout = () => new Map(), nearest = () => "", among = () => "";' }));
    } }],
  });
  const { Native } = await import('data:text/javascript;base64,' + Buffer.from(outputFiles[0].contents).toString('base64'));
  const fetched = globalThis.fetch;
  globalThis.fetch = async () => new Response(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]), { headers: { 'content-type': 'application/wasm' } });
  try {
    const native = await Native.create({}, {}, false, 'http://localhost/');
    const before = globalThis.fakeModule.stackSave();
    for (let i = 0; i < 50; ++i)
      assert.throws(() => native.run('resetHistory'), (error) => error.name === 'RaySynapseError' && error.message === 'The card refused');
    assert.equal(globalThis.fakeModule.stackSave(), before);
    assert.equal(native.run('started'), true);
  } finally {
    globalThis.fetch = fetched;
    delete globalThis.fakeModule;
  }
});
