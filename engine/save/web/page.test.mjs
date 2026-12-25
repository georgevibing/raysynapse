// SPDX-License-Identifier: MIT
// Saves and loads in real browsers: after a reload, in two tabs, with damaged storage, and when the tab is closed.
//   emcmake cmake -S . -B out/save-web -DENGINE_BUILD_SAVE=ON -DBUILD_TESTING=ON && cmake --build out/save-web
//   PLAYWRIGHT_PATH=<folder of playwright-core> ENGINE_SAVE_PAGE=out/save-web/engine/save node --test engine/save/web/page.test.mjs
// ENGINE_SAVE_BROWSERS names others than chromium, such as chromium,firefox,webkit.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, beforeEach, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, ENGINE_SAVE_PAGE, ENGINE_SAVE_BROWSERS = 'chromium', ENGINE_SAVE_WEBKIT } = process.env;
const skip = !PLAYWRIGHT_PATH || !ENGINE_SAVE_PAGE ? 'Set PLAYWRIGHT_PATH and ENGINE_SAVE_PAGE' : false;
const types = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm' };

for (const name of skip ? ['no browser'] : ENGINE_SAVE_BROWSERS.split(',')) describe(name, { skip }, () => {
  let server, browser, context, page;
  const logs = [];
  const call = (to, what, ...args) => to.evaluate(([what, args]) => Module.ccall(what, 'number', args.map((one) => typeof one), args), [what, args]);
  // Asks for something and runs frames until the answer is there.
  const ask = async (to, what, ...args) => {
    await call(to, what, ...args);
    return answered(to);
  };
  const answered = (to) => to.evaluate(async () => {
    for (const end = performance.now() + 15000; performance.now() < end;) {
      Module._frame();
      const [first] = JSON.parse(Module.ccall('poll', 'string', [], []));
      if (first) return first;
      await new Promise((next) => setTimeout(next, 4));
    }
    throw new Error('No answer');
  });
  const open = async (in_ = context) => {
    const next = await in_.newPage();
    next.on('console', (message) => logs.push(message.text())), next.on('pageerror', (error) => logs.push(String(error)));
    await next.goto(`http://127.0.0.1:${server.address().port}/engine-save-page.html`);
    await next.waitForFunction(() => window.Module?.engineSave).catch((error) => { throw new Error(logs.join('\n') || error.message); });
    return next;
  };
  const save = async (to, slot, day, force = 0) => { await call(to, 'put', day, 200000); return (await ask(to, 'save', slot, force)).status; };
  const autosave = async (to, day) => { await call(to, 'put', day, 200000); return (await ask(to, 'autosave')).status; };
  const load = async (to, slot) => { const { status, more } = await ask(to, 'load', slot); return [status, more?.day]; };
  const list = async (to) => (await ask(to, 'list')).more;
  // Changes what the browser has stored, behind the back of the game.
  const damage = (to, slot, all) => to.evaluate(([slot, all]) => new Promise((ok, no) => {
    const request = indexedDB.open('raysynapse/Pier/Test');
    request.onerror = () => no(request.error);
    request.onsuccess = () => {
      const db = request.result, tx = db.transaction(['slots', 'pieces'], 'readwrite'), pieces = tx.objectStore('pieces');
      tx.objectStore('slots').get(slot).onsuccess = ({ target: { result: [turn] } }) => {
        pieces.openCursor().onsuccess = ({ target: { result: cursor } }) => {
          if (!cursor) return;
          if (cursor.key[0] === slot && (all || cursor.key[1] === turn)) cursor.value[1000] ^= 1, cursor.update(cursor.value);
          cursor.continue();
        };
      };
      tx.oncomplete = () => { db.close(); ok(); };
    };
  }), [slot, all]);

  before(async () => {
    server = createServer((request, response) => {
      const file = join(resolve(ENGINE_SAVE_PAGE), new URL(request.url, 'http://x').pathname);
      if (!types[extname(file)] || !existsSync(file)) return response.writeHead(204).end(); // Such as the icon of the page.
      response.writeHead(200, { 'content-type': types[extname(file)] }).end(readFileSync(file));
    });
    await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
    const playwright = await import(pathToFileURL(join(PLAYWRIGHT_PATH, 'index.mjs')).href);
    browser = await playwright[name].launch({ headless: true, ...(name === 'chromium' && { channel: 'chromium' }), ...(name === 'webkit' && ENGINE_SAVE_WEBKIT && { executablePath: ENGINE_SAVE_WEBKIT }) });
  });
  after(async () => { await browser?.close(); server?.close(); });
  beforeEach(async () => {
    await context?.close();
    logs.length = 0;
    context = await browser.newContext();
    context.setDefaultTimeout(10000);
    page = await open();
  });

  test('a save is there after a reload', async () => {
    assert.deepEqual(await load(page, 'slot-1'), ['missing', undefined]);
    assert.equal(await save(page, 'slot-1', 1), 'good');
    assert.equal(await save(page, 'slot-1', 2), 'good');
    await page.close(), page = await open();
    assert.deepEqual(await load(page, 'slot-1'), ['good', 2]);
    const [entry, ...others] = await list(page);
    assert.equal(others.length, 0);
    assert.equal(entry.title, 'by hand'), assert.equal(entry.pixels, 64 * 36 * 4), assert.equal(entry.status, 'good');
    assert(entry.bytes > 100000 && Math.abs(entry.at - Date.now()) < 60000);
    assert.equal((await ask(page, 'removeSave', 'slot-1')).status, 'good');
    assert.deepEqual([await list(page), (await load(page, 'slot-1'))[0]], [[], 'missing']);
    assert.equal((await ask(page, 'restoreSave', 'slot-1')).status, 'good');
    assert.deepEqual(await load(page, 'slot-1'), ['good', 2]);
    assert.equal((await ask(page, 'removeAll')).status, 'good');
    assert.deepEqual(await list(page), []);
    assert.equal((await ask(page, 'restoreSave', 'slot-1')).status, 'missing');
    assert.deepEqual(logs, []);
  });

  test('two tabs do not write over each other', async () => {
    assert.equal(await save(page, 'slot-1', 1), 'good');
    const other = await open();
    assert.deepEqual(await load(other, 'slot-1'), ['good', 1]);
    assert.equal(await save(other, 'slot-1', 2), 'good');
    assert.equal(await save(page, 'slot-1', 3), 'changed');
    assert.deepEqual(await load(page, 'slot-1'), ['good', 2]);
    assert.equal(await save(page, 'slot-1', 3), 'good'); // It knows the newer one now.
    assert.equal(await save(other, 'slot-1', 4, 1), 'good'); // By force.
    for (let day = 1; day < 5; ++day) assert.deepEqual([await autosave(page, day), await autosave(other, day + 10)], ['good', 'good']);
    const days = [];
    for (const { slot } of (await list(page)).filter(({ kind }) => kind === 1)) days.push((await load(page, slot))[1]);
    assert.deepEqual(days, [14, 4, 13]);
    // A newer version of the game in the other tab.
    await call(other, 'start', 2);
    assert.equal(await save(other, 'slot-2', 5), 'good');
    assert.deepEqual([(await load(page, 'slot-2'))[0], await save(page, 'slot-2', 6)], ['newer', 'newer']);
  });

  test('a damaged save gives the one before it', async () => {
    for (const day of [1, 2]) assert.equal(await save(page, 'slot-1', day), 'good');
    await damage(page, 'slot-1');
    assert.deepEqual(await load(page, 'slot-1'), ['recovered', 1]);
    assert.equal(await save(page, 'slot-1', 3), 'good');
    await damage(page, 'slot-1');
    assert.deepEqual(await load(page, 'slot-1'), ['recovered', 1]); // Not the damaged one from before.
    await damage(page, 'slot-1', true);
    await page.close(), page = await open();
    await damage(page, 'slot-1', false);
    assert.equal(await save(page, 'slot-1', 4), 'good');
    assert.deepEqual(await load(page, 'slot-1'), ['good', 4]);
  });

  test('leaving the page saves first', async () => {
    assert.equal(await autosave(page, 1), 'good');
    // Playwright's WebKit ends a page that it closes without telling it. The others return before the tab is gone.
    for (const [day, leave] of [[6, () => page.goto('about:blank')], ...(name === 'webkit' ? [] : [[7, () => Promise.all([page.waitForEvent('close'), page.close({ runBeforeUnload: true })])]])]) {
      await call(page, 'leaveWith', day);
      await leave();
      page = await open();
      const [entry] = await list(page);
      assert.equal(entry.title, 'leaving');
      const late = await page.evaluate(() => Object.keys(localStorage));
      assert.deepEqual(await load(page, entry.slot), ['good', day], `Late copies: ${late}`);
    }
    // While hidden no frames come, and a save that began still ends.
    await page.evaluate(() => {
      Module.ccall('put', null, ['number', 'number'], [8, 3000000]), Module.ccall('save', null, ['string', 'number'], ['slot-1', 0]), Module._frame();
      Module._leaveWith(9);
      Object.defineProperty(document, 'hidden', { value: true, configurable: true }), document.dispatchEvent(new Event('visibilitychange'));
    });
    await page.waitForFunction(() => !Module._busy());
    assert.equal(await call(page, 'left'), 1);
    page = await open();
    assert.deepEqual(await load(page, 'slot-1'), ['good', 8]);
    assert.deepEqual(await load(page, (await list(page)).find(({ title }) => title === 'leaving').slot), ['good', 9]);
  });

  // Firefox stops the script that runs while a tab closes, and then tells the page the next event.
  for (const at of [1, 2]) test(`a leave that is cut off goes on at the next event (${at})`, async () => {
    assert.equal(await autosave(page, 1), 'good');
    const cut = await page.evaluate((at) => {
      const now = Date.now;
      let left = at, cut = 0;
      Date.now = () => { if (--left) return now(); Date.now = now, ++cut; throw new Error('Cut off'); };
      Module._leaveWith(7);
      dispatchEvent(new Event('pagehide'));
      Date.now = now;
      Object.defineProperty(document, 'hidden', { value: true, configurable: true }), document.dispatchEvent(new Event('visibilitychange'));
      return cut;
    }, at);
    assert.equal(cut, 1);
    await page.waitForFunction(() => !Module._busy());
    page = await open();
    const [entry, ...others] = await list(page);
    assert.equal(entry.title, 'leaving'), assert.deepEqual(await load(page, entry.slot), ['good', 7]);
    assert.equal(others.filter(({ title }) => title === 'leaving').length, 0);
  });

  test('what a closing tab could not store comes with the next start', async () => {
    const lose = async (day) => { // The page goes away before the browser took it.
      await page.evaluate((day) => {
        const put = IDBObjectStore.prototype.put;
        IDBObjectStore.prototype.put = () => { throw new DOMException('Gone', 'AbortError'); };
        Module._leaveWith(day);
        Object.defineProperty(document, 'hidden', { value: true, configurable: true }), document.dispatchEvent(new Event('visibilitychange'));
        Module._leaveWith(0), IDBObjectStore.prototype.put = put;
      }, day);
      await page.waitForFunction(() => !Module._busy());
      return page.evaluate(() => Object.keys(localStorage).filter((name) => name.includes('/late/')).length);
    };
    assert.equal(await autosave(page, 1), 'good');
    assert.equal(await lose(7), 1);
    const old = page;
    page = await open();
    const [entry] = await list(page);
    assert.equal(entry.title, 'leaving'), assert.deepEqual(await load(page, entry.slot), ['good', 7]);
    assert.equal(await page.evaluate(() => Object.keys(localStorage).filter((name) => name.includes('/late/')).length), 0);
    // Not over something newer.
    await old.close();
    assert.equal(await lose(8), 1);
    const text = await page.evaluate(() => Object.entries(localStorage).find(([name]) => name.includes('/late/')));
    const other = await open();
    for (const day of [11, 12, 13]) assert.equal(await autosave(other, day), 'good');
    await other.evaluate(([name, value]) => localStorage.setItem(name, value), text);
    page = await open();
    const days = [];
    for (const { slot } of await list(page)) days.push((await load(page, slot))[1]);
    assert.deepEqual(days, [13, 12, 11]);
  });

  test('a save made on leaving does not wait for a large one', async () => {
    assert.equal(await save(page, 'slot-1', 1), 'good');
    for (const slot of ['slot-1', '']) { // The large one is by hand, and then it takes the first place of the autosaves.
      await Promise.all([page.waitForURL('about:blank'), page.evaluate(async (slot) => {
        const put = IDBObjectStore.prototype.put;
        let going = false;
        IDBObjectStore.prototype.put = function (...all) { going = true; return put.apply(this, all); };
        Module.ccall('put', null, ['number', 'number'], [2, 10000000]);
        slot ? Module.ccall('save', null, ['string', 'number'], [slot, 0]) : Module._autosave();
        for (; !going; await new Promise((next) => setTimeout(next))) Module._frame();
        Module._leaveWith(slot ? 8 : 9), location.href = 'about:blank';
      }, slot).catch(() => {})]);
      page = await open();
      const all = await list(page), days = [];
      for (const entry of all) days.push(await load(page, entry.slot));
      assert.ok(all.some(({ title }, i) => title === 'leaving' && String(days[i]) === `good,${slot ? 8 : 9}`), JSON.stringify([all, days]));
      assert.ok(days.every(([status, day]) => status === 'good' && day > 0), String(days)); // The large one is there or not, and nothing is broken.
    }
  });

  test('closing a tab with older progress does not write over newer', async () => {
    await call(page, 'leaveWith', 5);
    for (const day of [1, 2, 3]) assert.equal(await autosave(page, day), 'good');
    const other = await open();
    for (const day of [11, 12, 13]) assert.equal(await autosave(other, day), 'good');
    await page.close({ runBeforeUnload: true });
    const days = [];
    for (const { slot } of await list(other)) days.push((await load(other, slot))[1]);
    assert.equal(days.includes(13) && days.includes(12), true, String(days));
  });

  test('a full or closed storage says so and the game goes on', async () => {
    assert.equal(await save(page, 'slot-1', 1), 'good');
    await page.evaluate(() => {
      window.put = IDBObjectStore.prototype.put;
      IDBObjectStore.prototype.put = () => { throw new DOMException('Full', 'QuotaExceededError'); };
    });
    await call(page, 'put', 2, 200000);
    const full = await ask(page, 'save', 'slot-1', 0);
    assert.equal(full.status, 'noSpace'), assert.match(full.message, /It needs \d+ kB/);
    await page.evaluate(() => { IDBObjectStore.prototype.put = window.put; });
    assert.deepEqual(await load(page, 'slot-1'), ['good', 1]);
    assert.equal(await save(page, 'slot-1', 2), 'good');
    // The connection breaks, as it does in Safari, and comes back.
    await page.evaluate(() => {
      const real = IDBDatabase.prototype.transaction;
      IDBDatabase.prototype.transaction = function () { IDBDatabase.prototype.transaction = real; throw new DOMException('Connection to Indexed Database server lost', 'UnknownError'); };
    });
    assert.deepEqual(await load(page, 'slot-1'), ['good', 2]);
    // A browser that stores nothing.
    const closed = await browser.newContext();
    await closed.addInitScript(() => {
      for (const what of ['indexedDB', 'localStorage']) Object.defineProperty(window, what, { get() { throw new DOMException('No', 'SecurityError'); } });
    });
    const none = await open(closed);
    assert.equal(await save(none, 'slot-1', 1), 'unavailable');
    assert.equal(await call(none, 'setting', 'volume', 3), 3);
    await call(none, 'frame'), await call(none, 'frame');
    assert.equal(logs.filter((line) => /settings could not be written/.test(line)).length, 1);
    await closed.close();
  });

  test('settings stay, and two tabs keep what each has changed', async () => {
    assert.equal(await call(page, 'setting', 'volume', -1), -1);
    await call(page, 'setting', 'volume', 5), await call(page, 'frame');
    const other = await open();
    assert.equal(await call(other, 'setting', 'volume', -1), 5);
    await call(page, 'setting', 'volume', 6), await call(page, 'frame');
    // A tab can read the old text for some tenths of a second after another one has written. Nobody changes tabs that fast.
    await other.waitForFunction(() => /"volume": 6/.test(localStorage.getItem('raysynapse/Pier/Test/settings')));
    await call(other, 'setting', 'fov', 90), await call(other, 'frame');
    page = await open();
    assert.deepEqual([await call(page, 'setting', 'volume', -1), await call(page, 'setting', 'fov', -1)], [6, 90]);
    assert.match(await page.evaluate(() => localStorage.getItem('raysynapse/Pier/Test/settings')), /"volume": 6/);
  });

  test('a save as a file', async () => {
    assert.equal(await save(page, 'slot-1', 4), 'good');
    const [download, offered] = await Promise.all([page.waitForEvent('download'), ask(page, 'offer', 'slot-1')]);
    assert.equal(offered.status, 'good'), assert.equal(download.suggestedFilename(), 'pier.save');
    const file = readFileSync(await download.path());
    assert.equal(file.subarray(0, 8).toString(), 'RSSAVE1\n');
    const give = async (buffer) => {
      const [chooser] = await Promise.all([page.waitForEvent('filechooser'), call(page, 'choose', 'slot-2')]);
      await chooser.setFiles({ name: 'a.save', mimeType: 'application/octet-stream', buffer });
      return (await answered(page)).status;
    };
    assert.equal(await give(file), 'good');
    assert.deepEqual(await load(page, 'slot-2'), ['good', 4]);
    file[file.length - 5] ^= 1;
    assert.equal(await give(file), 'damaged');
    assert.deepEqual(await load(page, 'slot-2'), ['good', 4]);
  });

  test('a large save does not stop the game', async (t) => {
    await call(page, 'put', 1, 10000000); // 40 MB.
    await call(page, 'save', 'slot-1', 0);
    const { answer, longest, frames, took } = await page.evaluate(async () => {
      let longest = 0, frames = 0, answer;
      const begin = performance.now();
      for (; !answer; ++frames) {
        longest = Math.max(longest, Module._frame());
        [answer] = JSON.parse(Module.ccall('poll', 'string', [], []));
        await new Promise((next) => setTimeout(next, 4));
      }
      return { answer, longest, frames, took: performance.now() - begin };
    });
    t.diagnostic(`40 MB: longest update ${longest.toFixed(1)} ms, ${frames} frames, ${took.toFixed(0)} ms`);
    assert.equal(answer.status, 'good'), assert(longest < 12, `an update took ${longest} ms`);
    assert.deepEqual(await load(page, 'slot-1'), ['good', 1]);
  });
});
