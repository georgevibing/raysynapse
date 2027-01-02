// SPDX-License-Identifier: MIT
// Saves with the finished package in real browsers. No GPU needed.
//   make npm
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/save.page.test.mjs
// RAYSYNAPSE_SAVE_BROWSERS and RAYSYNAPSE_SAVE_WEBKIT work as in raysynapse/save/web/page.test.mjs, which tests the module itself.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, beforeEach, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, RAYSYNAPSE_PACKAGE, RAYSYNAPSE_SAVE_BROWSERS = 'chromium', RAYSYNAPSE_SAVE_WEBKIT } = process.env;
const skip = !PLAYWRIGHT_PATH || !RAYSYNAPSE_PACKAGE ? 'Set PLAYWRIGHT_PATH and RAYSYNAPSE_PACKAGE' : false;
const types = { '.js': 'text/javascript', '.wasm': 'application/wasm' };
// What docs/typescript.md tells a strict page to allow.
const policy = "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; style-src 'unsafe-inline'";
const page = '<!doctype html><title>Saves</title><script type="module" src="game.js"></script>';
const game = `
import * as save from './lib/save.js';
import { decode, encode } from './lib/values.js';
const game = { game: 'Night Harbour', studio: 'Pier Nine' };
const saves = await save.openSaves({ ...game, version: 3, leaving: () => window.leaving?.() }), settings = await save.openSettings(game);
Object.assign(window, { save, saves, settings, decode, encode });
`;

for (const name of skip ? ['no browser'] : RAYSYNAPSE_SAVE_BROWSERS.split(',')) describe(name, { skip }, () => {
  let server, browser, context, tab;
  const logs = [], run = (code, value) => tab.evaluate(code, value);
  const open = async () => {
    tab = await context.newPage();
    tab.setDefaultTimeout(5000);
    tab.on('console', (message) => logs.push(message.text()));
    tab.on('pageerror', (error) => logs.push('page error: ' + error.message));
    await tab.goto(`http://127.0.0.1:${server.address().port}/`);
    await tab.waitForFunction(() => window.saves, null, { timeout: 10000 }).catch(() => assert.fail(logs.join('\n')));
  };
  before(async () => {
    server = createServer((request, response) => {
      const path = new URL(request.url, 'http://x').pathname.slice(1);
      if (path === '') return response.writeHead(200, { 'content-type': 'text/html', 'content-security-policy': policy }).end(page);
      if (path === 'game.js') return response.writeHead(200, { 'content-type': 'text/javascript' }).end(game);
      const file = join(resolve(RAYSYNAPSE_PACKAGE), 'dist', path.replace(/^lib\//, ''));
      if (!path.startsWith('lib/') || !existsSync(file)) return response.writeHead(path === 'favicon.ico' ? 204 : 404).end();
      response.writeHead(200, { 'content-type': types[extname(file)] }).end(readFileSync(file));
    });
    await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
    const playwright = await import(pathToFileURL(join(PLAYWRIGHT_PATH, 'index.mjs')).href);
    browser = await playwright[name].launch({ headless: true, ...(name === 'chromium' && { channel: 'chromium' }), ...(name === 'webkit' && RAYSYNAPSE_SAVE_WEBKIT && { executablePath: RAYSYNAPSE_SAVE_WEBKIT }) });
  });
  after(async () => { await browser?.close(); server?.close(); });
  beforeEach(async () => {
    await context?.close();
    context = await browser.newContext();
    logs.length = 0;
    await open();
  });

  // Everything that a script can hold, and the same list after it was saved, loaded and compared.
  const everything = () => {
    window.everything = () => ({
      nothing: null, yes: true, no: false, numbers: [0, -0, 1, -1, 127, 128, -129, 2 ** 31, -(2 ** 40), 2 ** 52, 2 ** 53 - 1, -(2 ** 53 - 1), 2 ** 60, 1e300, 0.1, -2.5, NaN, Infinity, -Infinity],
      large: [2n ** 53n, -(2n ** 63n), 2n ** 63n - 1n, 2n ** 64n - 1n], text: ['', 'pier', 'Hafen für Größe', '港の夜', '🌊'.repeat(40), 'x'.repeat(100000)],
      arrays: [new Uint8Array([1, 2, 255]), new Int8Array([-128]), new Uint16Array([65535]), new Int16Array([-32768]), new Uint32Array([4294967295]), new Int32Array([-1]), new BigUint64Array([2n ** 64n - 1n]), new BigInt64Array([-5n]), new Float32Array([0.5, NaN]), new Float64Array([0.1]), new Float32Array(0)],
      map: new Map([['a', { x: 1 }], [2, [3]]]), set: new Set(['key', 7]), date: new Date(1766620800000), empty: {}, none: [], ['__proto__']: { own: true }, 'a name with spaces': 1,
    });
    window.same = (a, b) => {
      if (Object.is(a, b)) return true;
      if (typeof a !== 'object' || typeof b !== 'object' || !a || !b || Object.getPrototypeOf(a) !== Object.getPrototypeOf(b)) return false;
      if (a instanceof Date) return +a === +b;
      if (a instanceof Map || a instanceof Set) return window.same([...a], [...b]);
      const names = Object.keys(a);
      return names.length === Object.keys(b).length && names.every((name) => Object.hasOwn(b, name) && window.same(a[name], b[name]));
    };
  };

  test('every kind of value comes back after a reload', async () => {
    await run(everything);
    const how = await run(async () => {
      const value = everything();
      const { ok } = await saves.save('slot-1', { all: value, day: 4 }, { title: 'The old pier', place: 'Harbour', played: 90.5, kind: 'quick', more: { chapter: 2 }, picture: { width: 2, height: 1, pixels: new Uint8Array([1, 2, 3, 255, 4, 5, 6, 255]) } });
      return [ok, same(value, everything())];
    });
    assert.deepEqual(how, [true, true]);
    await open();
    await run(everything);
    assert.deepEqual(await run(async () => {
      const { ok, status, message, entry, parts } = await saves.load('slot-1'), { at, bytes, picture, ...facts } = entry;
      return { ok, status, message, facts, recent: Math.abs(Date.now() - at) < 60000, bytes: bytes > 100, picture: [picture.width, picture.height, ...picture.pixels], all: same(parts.get('all'), everything()), names: parts.names, day: parts.get('day'), none: parts.get('nothing') === undefined };
    }), {
      ok: true, status: 'good', message: '', facts: { slot: 'slot-1', status: 'good', title: 'The old pier', place: 'Harbour', played: 90.5, kind: 'quick', version: 3, more: { chapter: 2 } },
      recent: true, bytes: true, picture: [2, 1, 1, 2, 3, 255, 4, 5, 6, 255], all: true, names: ['all', 'day'], day: 4, none: true,
    });
  });

  test('C++ understands the bytes of the script, and the script those of C++', async () => {
    await run(everything);
    // `more` goes through C++ values: the module reads it with unpack and writes it again with pack.
    assert.deepEqual(await run(async () => {
      const all = everything();
      const { ok } = await saves.save('slot-1', {}, { more: all });
      const { entry } = await saves.load('slot-1');
      return [ok, Object.keys(all).filter((name) => !same(entry.more[name], all[name]))];
    }), [true, []]);
  });

  test('damaged bytes are an error and never more than that', async () => {
    assert.deepEqual(await run(() => {
      const good = encode({ list: [1, 2.5, 'three', new Float32Array(4)], inner: { a: null, b: -7 } }), wrong = [];
      for (let at = 0; at < good.length; ++at) for (const bits of [1, 128, 255]) {
        const bad = good.slice();
        bad[at] ^= bits;
        try { decode(bad); } catch (error) { if (error.code !== 'asset') wrong.push(`${at}: ${error}`); }
      }
      for (let size = 0; size < good.length; ++size) try { decode(good.subarray(0, size)), wrong.push('short ' + size); } catch (error) { if (error.code !== 'asset') wrong.push(`${size}: ${error}`); }
      return wrong;
    }), []);
  });

  test('what cannot be saved is named', async () => {
    assert.deepEqual(await run(() => {
      const parts = saves.parts(), said = (value) => { try { parts.put('player', value); return 'nothing'; } catch (error) { return error.code + ': ' + error.message; } };
      const ring = {};
      ring.self = ring;
      return [said({ hand: { use() {} } }), said([1, Symbol('x')]), said(new Map([['a', Promise.resolve()]])), said(ring).slice(0, 40), parts.names];
    }), ['option: player.hand.use is a function, which cannot be saved', 'option: player[1] is a symbol, which cannot be saved',
      'option: player.#map[0][1] is a Promise, which cannot be saved', 'option: player.self.self.self.self.self.', []]);
    assert.match(await run(() => saves.save('Slot 1', { a: 1 }).then(({ status, message }) => status + message, (error) => error.message)), /lowercase letters/);
  });

  test('list, remove, restore, autosaves, files and two tabs', async () => {
    const other = tab;
    assert.deepEqual(await run(async () => {
      for (const day of [1, 2, 3, 4]) await saves.autosave({ day }, { title: 'Day ' + day });
      await saves.save('slot-1', { day: 5 }, { title: 'Mine' });
      const all = await saves.list(), { file } = await saves.take('slot-1');
      const gone = [(await saves.remove('slot-1')).ok, (await saves.load('slot-1')).status, (await saves.restore('slot-1')).ok, (await saves.load('slot-1')).parts.get('day')];
      const given = await saves.give('slot-2', file), { parts } = await saves.load('slot-2'), bad = await saves.give('slot-3', new Uint8Array(50));
      return { kinds: all.entries.map(({ title, kind }) => `${title} ${kind}`), gone, given: [given.ok, parts.get('day'), bad.ok], busy: saves.busy, since: saves.sinceSave < 60, persistent: typeof saves.persistent };
    }), { kinds: ['Mine manual', 'Day 4 automatic', 'Day 3 automatic', 'Day 2 automatic'], gone: [true, 'missing', true, 5], given: [true, 5, false], busy: false, since: true, persistent: 'boolean' });
    await open(); // Another tab.
    assert.equal(await run(async () => (await saves.load('slot-1'), (await saves.save('slot-1', { day: 6 })).status)), 'good');
    assert.deepEqual(await other.evaluate(async () => [(await saves.save('slot-1', { day: 7 })).status, (await saves.save('slot-1', { day: 7 }, {}, { force: true })).status]), ['changed', 'good']);
    assert.deepEqual(await run(async () => [(await saves.removeAll()).ok, (await saves.list()).entries.length]), [true, 0]);
  });

  test('leaving saves first', async () => {
    await run(async () => { window.leaving = () => { saves.autosave({ day: 9 }, { title: 'leaving' }); }, await saves.list(); });
    await tab.goto('about:blank');
    await open();
    assert.deepEqual(await run(async () => {
      const [entry] = (await saves.list()).entries;
      return [entry?.title, entry && (await saves.load(entry.slot)).parts.get('day')];
    }), ['leaving', 9]);
  });

  test('settings stay and keep their type', async () => {
    assert.deepEqual(await run(() => {
      const first = [settings.get('volume', 0.8), settings.has('volume')];
      settings.set('volume', 0.5), settings.set('language', 'el'), settings.set('keys', { jump: ['Space', 'Pad.south'] }), settings.set('subtitles', true);
      return first;
    }), [0.8, false]);
    await open();
    assert.deepEqual(await run(() => {
      const kept = [settings.get('volume', 1), settings.get('language', 'en'), settings.get('keys', {}), settings.get('subtitles', false), settings.get('volume', 'loud'), settings.names];
      const text = settings.json;
      settings.clear();
      return [...kept, settings.get('volume', 1), settings.replace('{'), settings.replace(text), settings.get('volume', 1), settings.remove('volume'), settings.has('volume'), settings.problems];
    }), [0.5, 'el', { jump: ['Space', 'Pad.south'] }, true, 'loud', ['keys', 'language', 'subtitles', 'volume'], 1, false, true, 0.5, true, false, []]);
  });

  test('a picture of the canvas, cut and not squeezed', async () => {
    assert.deepEqual(await run(() => {
      const canvas = Object.assign(document.createElement('canvas'), { width: 400, height: 100 }), context = canvas.getContext('2d');
      context.fillStyle = '#f00', context.fillRect(0, 0, 400, 100);
      context.fillStyle = '#00f', context.fillRect(150, 0, 100, 100);
      const { width, height, pixels } = save.takePicture(canvas, 20, 20), at = (x, y) => [...pixels.slice((y * width + x) * 4, (y * width + x) * 4 + 4)];
      return [width, height, at(2, 2), at(17, 17), save.takePicture(Object.assign(document.createElement('canvas'), { width: 0 }))];
    }), [20, 20, [0, 0, 255, 255], [0, 0, 255, 255], null]);
  });

  test('a large world does not stop the game', async (t) => {
    const { ok, put, longest, whole, same } = await run(async () => {
      const objects = Array.from({ length: 100000 }, (_, i) => ({ id: i, kind: 'crate', at: [i * 0.5, 0, i % 100], health: 1 - (i % 10) / 10 })), parts = saves.parts();
      let last = performance.now(), longest = 0, going = true;
      const start = performance.now();
      parts.put('objects', objects);
      const put = performance.now() - start;
      const watch = () => { const now = performance.now(); longest = Math.max(longest, now - last), last = now; if (going) setTimeout(watch); };
      last = performance.now(), watch();
      const { ok } = await saves.save('slot-1', parts), whole = performance.now() - start;
      going = false;
      return { ok, put, longest, whole, same: (await saves.load('slot-1')).parts.get('objects')[99999].id };
    });
    t.diagnostic(`100,000 objects: put ${put.toFixed(0)} ms, then at most ${longest.toFixed(1)} ms at a time, ${whole.toFixed(0)} ms in all`);
    assert.ok(ok && same === 99999);
    assert.ok(longest < 60, `${longest} ms`); // Far above what it takes, for a busy computer.
  });

  test('disposed saves say so', async () => {
    assert.deepEqual(await run(async () => {
      const waiting = saves.save('slot-1', { a: 1 }).catch(({ code }) => code);
      saves.dispose(), settings.dispose();
      const said = (use) => { try { use(); return 'nothing'; } catch ({ code }) { return code; } };
      return [await waiting, said(() => saves.busy), said(() => settings.get('a', 1))];
    }), ['disposed', 'disposed', 'disposed']);
  });
});
