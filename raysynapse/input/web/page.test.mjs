// SPDX-License-Identifier: MIT
// Tests the page in real browsers. Keys, mouse and touch use the automation protocol of the browser. Gamepads use a
// mock of navigator.getGamepads.
//   emcmake cmake -S . -B out/input-web -DRAYSYNAPSE_BUILD_INPUT=ON -DBUILD_TESTING=ON && cmake --build out/input-web
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_INPUT_PAGE=out/input-web/raysynapse/input node --test raysynapse/input/web/page.test.mjs
// RAYSYNAPSE_INPUT_BROWSERS names others than chromium, such as chromium,webkit. RAYSYNAPSE_INPUT_WEBKIT is the program of
// another WebKit than the one that playwright-core asks for.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, beforeEach, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, RAYSYNAPSE_INPUT_PAGE, RAYSYNAPSE_INPUT_BROWSERS = 'chromium', RAYSYNAPSE_INPUT_WEBKIT } = process.env;
const skip = !PLAYWRIGHT_PATH || !RAYSYNAPSE_INPUT_PAGE ? 'Set PLAYWRIGHT_PATH and RAYSYNAPSE_INPUT_PAGE' : false;
const types = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm' };
const XBOX = 'Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 0b13)';

for (const name of skip ? ['no browser'] : RAYSYNAPSE_INPUT_BROWSERS.split(',')) describe(name, { skip }, () => {
  let server, browser, context, page;
  const logs = [];
  const frames = (count = 3) => page.evaluate(async (n) => { for (; n--;) await new Promise(requestAnimationFrame), Module._frame(); }, count);
  const state = async () => { await frames(); return page.evaluate(() => JSON.parse(Module.ccall('json', 'string', [], []))); };
  const near = (value, expected, label, within = .02) => assert(Math.abs(value - expected) <= within, `${label}: ${value}, expected ${expected}`);
  // A gamepad as browsers report it.
  const pad = (id = XBOX, mapping = 'standard', buttons = 17, axes = 4) => page.evaluate(([id, mapping, buttons, axes]) => {
    const index = window.pads.findIndex((p) => !p), slot = index < 0 ? window.pads.length : index;
    window.pads[slot] = { id, mapping, index: slot, connected: true, timestamp: 0, axes: Array(axes).fill(0),
      buttons: Array.from({ length: buttons }, () => ({ pressed: false, touched: false, value: 0 })),
      vibrationActuator: { effects: ['dual-rumble'], playEffect: (type, how) => { window.shakes.push([type, how]); return Promise.resolve('complete'); },
        reset: () => { window.shakes.push(['reset']); return Promise.resolve('complete'); } } };
    return slot;
  }, [id, mapping, buttons, axes]);
  const press = (slot, button, value) => page.evaluate(([slot, button, value]) => { window.pads[slot].buttons[button] = { pressed: value > .1, value }; }, [slot, button, value]);
  const axis = (slot, axis, value) => page.evaluate(([slot, axis, value]) => { window.pads[slot].axes[axis] = value; }, [slot, axis, value]);

  before(async () => {
    server = createServer((request, response) => {
      const file = join(resolve(RAYSYNAPSE_INPUT_PAGE), new URL(request.url, 'http://x').pathname);
      if (!types[extname(file)] || !existsSync(file)) return response.writeHead(404).end();
      response.writeHead(200, { 'content-type': types[extname(file)] }).end(readFileSync(file));
    });
    await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
    const playwright = await import(pathToFileURL(join(PLAYWRIGHT_PATH, 'index.mjs')).href);
    browser = await playwright[name].launch({ headless: true, ...(name === 'chromium' && { channel: 'chromium' }), ...(name === 'webkit' && RAYSYNAPSE_INPUT_WEBKIT && { executablePath: RAYSYNAPSE_INPUT_WEBKIT }) });
  });
  after(async () => { await browser?.close(); server?.close(); });
  beforeEach(async () => {
    await context?.close();
    context = await browser.newContext({ viewport: { width: 800, height: 600 }, hasTouch: true });
    page = await context.newPage();
    page.setDefaultTimeout(5000);
    logs.length = 0;
    page.on('pageerror', (error) => logs.push('page error: ' + error.message));
    await page.addInitScript(() => {
      window.pads = [], window.shakes = [];
      Object.defineProperty(navigator, 'getGamepads', { value: () => window.pads.map((p) => p && { ...p, buttons: [...p.buttons], axes: [...p.axes] }) });
    });
    await page.goto(`http://127.0.0.1:${server.address().port}/raysynapse-input-page.html`);
    await page.waitForFunction(() => window.Module?.raysynapseInput?.length); // main() has run.
    await page.evaluate(() => {
      const canvas = document.getElementById('canvas');
      document.body.replaceChildren(canvas);
      Object.assign(canvas, { width: 1600, height: 1200, tabIndex: 0 });
      canvas.style.cssText += 'position:fixed;left:0;top:0;width:800px;height:600px';
    });
  });

  test('keys press, hold and let go', async () => {
    await page.keyboard.down('KeyW'), await page.keyboard.down('KeyD'), await page.keyboard.press('Space');
    let now = await state();
    near(now.move[0], Math.SQRT1_2, 'right'), near(now.move[1], Math.SQRT1_2, 'and up');
    assert.deepEqual(now.jump, [1, 1, 0, 0]);
    await page.keyboard.up('KeyW'), await page.keyboard.up('KeyD');
    now = await state();
    assert.deepEqual(now.move, [0, 0]);
    assert.equal(now.prompt, 'Space');
    assert.deepEqual(logs, []);
  });
  test('a held key repeats nothing, and a hidden or left page lets it go', async () => {
    await page.keyboard.down('Space'), await page.keyboard.down('Space'), await page.keyboard.down('Space');
    assert.deepEqual((await state()).jump, [1, 0, 0, 1]);
    await page.evaluate(() => window.dispatchEvent(new Event('blur')));
    assert.deepEqual((await state()).jump, [1, 0, 1, 0]);
    await page.keyboard.up('Space');
    assert.deepEqual((await state()).jump, [1, 0, 1, 0]);
  });
  test('the browser keeps its shortcuts and the game its keys', async () => {
    const taken = async (code, more = {}, held = null) => {
      if (held) await page.keyboard.down(held);
      const answer = await page.evaluate(([code, more]) => {
        const event = new KeyboardEvent('keydown', { code, key: code.slice(-1).toLowerCase(), bubbles: true, cancelable: true, ...more });
        document.dispatchEvent(event);
        document.dispatchEvent(new KeyboardEvent('keyup', { code, bubbles: true }));
        return event.defaultPrevented;
      }, [code, more]);
      if (held) await page.keyboard.up(held);
      return answer;
    };
    assert.equal(await taken('Space'), true, 'the page does not scroll');
    assert.equal(await taken('KeyP'), false, 'a key that no action uses');
    assert.equal(await taken('KeyD', { altKey: true }, 'AltLeft'), false, 'the left Alt belongs to the browser');
    assert.equal(await taken('KeyD', { altKey: true }, 'AltRight'), true, 'the right one to this game');
    assert.equal(await taken('KeyD', { ctrlKey: true }, 'ControlLeft'), true, 'Ctrl crouches in this game, so Ctrl and D is walking');
    assert.equal(await taken('KeyK', { metaKey: true }, 'MetaLeft'), true, 'a chord of the game');
    await page.evaluate(() => { document.body.append(document.createElement('input')); document.querySelector('input').focus(); });
    const before = (await state()).jump[0];
    await page.keyboard.press('Space');
    assert.equal((await state()).jump[0], before, 'typing is not playing');
  });
  test('AltGr is no left Ctrl, and typing composed text is not playing', async () => {
    const now = await page.evaluate(() => {
      const send = (type, code, key, more) => window.dispatchEvent(new KeyboardEvent(type, { code, key, ...more }));
      send('keydown', 'ControlLeft', 'Control', { ctrlKey: true });
      send('keydown', 'AltRight', 'AltGraph', { ctrlKey: true, altKey: true });
      send('keydown', 'Space', 'Process', { isComposing: true });
      Module._frame();
      return JSON.parse(Module.ccall('json', 'string', [], []));
    });
    assert.equal(now.crouch[3] && !now.crouch[1], false, `crouching: ${now.crouch}`);
    assert.deepEqual(now.alt.slice(0, 2), [1, 0]);
    assert.deepEqual(now.jump, [0, 0, 0, 0]);
  });
  test('the mouse drags, clicks, turns its wheel and points', async () => {
    await page.mouse.move(400, 300);
    let now = await state();
    assert.deepEqual(now.pointer, [800, 600]);
    assert.deepEqual(now.turned, [0, 0]);
    await page.mouse.down(), await page.mouse.move(450, 280), await page.mouse.up();
    now = await state();
    assert.deepEqual(now.fire, [1, 1, 0, 0]);
    near(now.turned[0], .2, 'to the right', .001), near(now.turned[1], .08, 'and up', .001);
    await page.mouse.wheel(0, -200);
    await page.waitForTimeout(50);
    now = await state();
    assert(now.zoomed > 0, `the wheel turned ${now.zoomed}`);
    await page.mouse.down();
    await state();
    await page.evaluate(() => window.dispatchEvent(new MouseEvent('mousemove', { buttons: 0, clientX: 450, clientY: 280 })));
    assert.equal((await state()).fire[3], 0, 'a button that came up outside is let go');
    await page.mouse.up();
  });
  test('the first click takes the mouse, Escape gives it back and opens the menu', { skip: name !== 'chromium' && 'Only Chromium locks the mouse in a test' }, async () => {
    await page.evaluate(() => Module._capture(1));
    await page.mouse.move(400, 300), await page.mouse.down(), await page.mouse.up();
    await page.waitForFunction(() => document.pointerLockElement);
    let now = await state();
    assert(now.captured && !now.pointer, 'it is held');
    assert.deepEqual(now.fire, [0, 0, 0, 0], 'this click does not shoot');
    await page.mouse.down(), await page.mouse.up();
    now = await state();
    assert.deepEqual(now.fire, [1, 1, 0, 0], 'the next one does');
    await page.evaluate(() => document.exitPointerLock()); // As Escape does.
    await page.waitForFunction(() => !document.pointerLockElement);
    now = await state();
    assert(!now.captured);
    assert.deepEqual(now.pause, [1, 1, 0, 0]);
    await page.waitForTimeout(1300);
    await page.mouse.down(), await page.mouse.up();
    await page.waitForFunction(() => document.pointerLockElement);
    await page.evaluate(() => Module._capture(0));
    await page.waitForFunction(() => !document.pointerLockElement);
    assert.equal((await state()).pause[0], 1, 'the game gave it back itself, which is no Escape');
  });
  test('a gamepad plays, shakes and leaves', async () => {
    const slot = await pad();
    let now = await state();
    assert.deepEqual(now.devices, [{ name: 'Xbox Wireless Controller', kind: 3, family: 1, vendor: 0x45e, product: 0xb13, rumble: true }]);
    assert.equal(now.source, 0, 'nobody has touched it');
    await press(slot, 0, 1), await press(slot, 7, .6), await axis(slot, 1, -1), await axis(slot, 2, .04);
    now = await state();
    assert.deepEqual([now.jump, now.fire], [[1, 0, 0, 1], [1, 0, 0, 1]]);
    assert.deepEqual(now.move, [0, 1]);
    assert.deepEqual([now.source, now.prompt, now.turned], [1, 'A', [0, 0]]);
    await press(slot, 0, 0), await press(slot, 13, 1), await axis(slot, 1, 0);
    now = await state();
    assert.deepEqual([now.jump, now.move], [[1, 1, 0, 0], [0, -1]]);
    await page.evaluate(() => Module._rumble(.5, .25, 0, .2));
    await state();
    const [type, how] = await page.evaluate(() => window.shakes[0]);
    assert.equal(type, 'dual-rumble');
    assert.deepEqual([how.strongMagnitude, how.weakMagnitude], [.5, .25]);
    await page.waitForTimeout(250);
    await state();
    assert.equal(await page.evaluate(() => window.shakes.at(-1)[0]), 'reset', 'it stops by itself');
    await page.evaluate((slot) => { window.pads[slot] = null; }, slot);
    now = await state();
    assert.deepEqual([now.fire, now.devices], [[1, 0, 1, 0], []]);
    // Another one in the same place.
    await pad('Wireless Controller Extended Gamepad'), await pad('054c-0ce6-DualSense Wireless Controller'), await pad('xinput');
    now = await state();
    assert.deepEqual(now.devices.map((d) => [d.name, d.family, d.vendor, d.product]),
      [['Wireless Controller Extended Gamepad', 0, 0, 0], ['DualSense Wireless Controller', 2, 0x54c, 0xce6], ['xinput', 1, 0, 0]]);
    await press(1, 0, 1), await press(1, 17, 0);
    assert.equal((await state()).prompt, 'Cross');
  });
  test('what a pad held in another window starts nothing here', async () => {
    const slot = await pad();
    await press(slot, 0, 1);
    assert.deepEqual((await state()).jump, [1, 0, 0, 1]);
    await page.evaluate(() => { Object.defineProperty(document, 'hidden', { value: true, configurable: true }); document.dispatchEvent(new Event('visibilitychange')); });
    assert.deepEqual((await state()).jump, [1, 0, 1, 0], 'hiding the page lets go');
    await press(slot, 7, 1), await axis(slot, 0, 1);
    await state();
    await page.evaluate(() => { delete document.hidden; });
    let now = await state();
    assert.deepEqual([now.jump, now.fire], [[1, 0, 1, 0], [0, 0, 0, 0]]);
    assert.deepEqual(now.move, [1, 0], 'a stick that is held goes on');
    await press(slot, 0, 0), await state(), await press(slot, 0, 1);
    now = await state();
    assert.deepEqual(now.jump, [2, 0, 1, 1]);
  });
  test('other devices are no gamepads', async () => {
    const slot = await pad('Keyboard with a joystick (Vendor: 3434 Product: d030)', '', 8, 10);
    await axis(slot, 2, -1), await axis(slot, 9, 3.28);
    let now = await state();
    assert.deepEqual([now.devices[0].kind, now.source, now.move, now.jump], [4, 0, [0, 0], [0, 0, 0, 0]]);
    await press(slot, 2, 1);
    now = await state();
    assert.deepEqual([now.alt, now.source], [[1, 0, 0, 1], 3], 'its buttons can be bound by number');
    const sony = await pad('054c-05c4-Wireless Controller', '', 14, 10);
    await press(sony, 1, 1), await axis(sony, 5, -1), await axis(sony, 9, -1);
    await state();
    await page.waitForTimeout(300); // Prompts do not flicker.
    now = await state();
    assert.deepEqual([now.devices[1].kind, now.jump[0], now.move, now.prompt], [3, 1, [0, 1], 'Cross'], 'a PlayStation pad in its raw order');
    assert(now.turned[1] > 0, 'and its right stick');
  });
  test('a page without gamepads goes on', async () => {
    await page.evaluate(() => { Object.defineProperty(Navigator.prototype, 'getGamepads', { value: () => { throw new DOMException('no', 'SecurityError'); } }); window.pads = null; });
    await page.evaluate(() => { try { navigator.getGamepads(); } catch { window.threw = true; } });
    assert(await page.evaluate(() => window.threw));
    await page.keyboard.press('Space');
    assert.deepEqual((await state()).jump, [1, 1, 0, 0]);
    assert.deepEqual(logs, []);
  });
  test('fingers tap, turn, steer and press', async () => {
    await page.touchscreen.tap(600, 300);
    let now = await state();
    assert.deepEqual([now.jump, now.source, now.fire, now.contacts], [[1, 1, 0, 0], 2, [0, 0, 0, 0], []]);
    const send = (type, id, x, y, target = '#canvas') => page.evaluate(([type, id, x, y, target]) => {
      document.querySelector(target).dispatchEvent(new PointerEvent(type, { pointerId: id, pointerType: 'touch', clientX: x, clientY: y,
        bubbles: true, cancelable: true, buttons: type === 'pointerup' ? 0 : 1, pressure: .5 }));
    }, [type, id, x, y, target]);
    await send('pointerdown', 5, 600, 300), await send('pointermove', 5, 650, 300);
    now = await state();
    near(now.turned[0], .2, 'a drag turns', .001);
    assert.deepEqual(now.contacts, [[1300, 600]]);
    await send('pointerup', 5, 650, 300);
    assert.equal((await state()).jump[0], 1, 'a drag is no tap');
    await page.evaluate(() => {
      document.body.insertAdjacentHTML('beforeend', `<div data-input="Touch.stick" style="position:fixed;left:40px;top:400px;width:120px;height:120px"></div>
        <div data-input="Touch.button1" style="position:fixed;left:700px;top:500px;width:60px;height:60px"></div>`);
    });
    await send('pointerdown', 6, 100, 460, '[data-input="Touch.stick"]'), await send('pointermove', 6, 130, 460, '[data-input="Touch.stick"]');
    await send('pointerdown', 7, 730, 530, '[data-input="Touch.button1"]');
    now = await state();
    assert.deepEqual([now.move, now.jump], [[.5, 0], [2, 1, 0, 1]], 'a stick and a button at once');
    assert.equal(await page.evaluate(() => document.querySelector('[data-input="Touch.stick"]').className), 'down');
    await send('pointercancel', 6, 130, 460, '[data-input="Touch.stick"]'), await send('pointerup', 7, 730, 530, '[data-input="Touch.button1"]');
    // The stick comes to a finger on the left half of the picture.
    await send('pointerdown', 8, 300, 200), await send('pointermove', 8, 300, 140);
    now = await state();
    assert.deepEqual([now.move, now.jump], [[0, 1], [2, 2, 0, 0]]);
    await page.evaluate(() => window.dispatchEvent(new Event('blur')));
    assert.deepEqual((await state()).move, [0, 0]);
    assert.deepEqual(logs, []);
  });
  test('each finger lets go of what it holds and of nothing else', async () => {
    await page.evaluate(() => document.body.insertAdjacentHTML('beforeend', `<div id="s" data-input="Touch.stick" style="position:fixed;left:40px;top:400px;width:120px;height:120px"></div>
      <div id="b" data-input="Touch.button1" style="position:fixed;left:700px;top:500px;width:60px;height:60px"></div>`));
    const send = (type, id, x, y, target) => page.evaluate(([type, id, x, y, target]) => {
      document.querySelector(target).dispatchEvent(new PointerEvent(type, { pointerId: id, pointerType: 'touch', clientX: x, clientY: y, bubbles: true, cancelable: true, buttons: 1 }));
    }, [type, id, x, y, target]);
    const now = async () => { const { move, jump } = await state(); return [move, jump[0], jump[3]]; };
    await send('pointerdown', 1, 160, 460, '#s'), await send('pointerdown', 2, 730, 530, '#b');
    assert.deepEqual(await now(), [[1, 0], 1, 1], 'at the edge of the stick, and the button');
    await send('pointerdown', 5, 40, 460, '#s'), await send('pointermove', 5, 100, 400, '#s'), await send('pointerup', 5, 100, 400, '#s');
    await send('pointerup', 99, 100, 400, '#s'), await send('pointermove', 2, 100, 520, '#b');
    assert.deepEqual(await now(), [[1, 0], 1, 1], 'a second finger on the stick is no news');
    await send('pointerdown', 6, 720, 520, '#b'), await send('pointerup', 2, 730, 530, '#b');
    assert.deepEqual(await now(), [[1, 0], 1, 1], 'the button stays down under the other finger');
    await send('pointercancel', 1, 160, 460, '#s'), await send('pointermove', 1, 100, 400, '#s');
    assert.deepEqual(await now(), [[0, 0], 1, 1], 'a cancelled finger does not come back');
    await send('pointerdown', 1, 300, 460, '#s'), await send('pointerup', 6, 720, 520, '#b');
    assert.deepEqual(await now(), [[1, 0], 1, 0], 'a finger that slides off keeps its direction');
    assert(Math.abs(await page.evaluate(() => +document.querySelector('#s').style.getPropertyValue('--x')) - 1) < .1, 'the thumb stays inside');
    await page.evaluate(() => window.dispatchEvent(new Event('blur')));
    assert.deepEqual(await page.evaluate(() => { const s = document.querySelector('#s'); return [s.style.getPropertyValue('--x'), s.classList.contains('down')]; }), ['0', false], 'and goes back to the middle when the player leaves');
  });
  test('labels of the player\'s keyboard', async () => {
    await page.evaluate(() => window.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyW', key: 'z' })));
    assert.match((await state()).forward, /^[ZW]$/, 'learned from the key, or told by the browser');
  });
  test('text as the keyboard makes it', async () => {
    const typed = async () => { await frames(); return page.evaluate(() => Module.ccall('typed', 'string', [], [])); };
    await page.keyboard.type('no');
    assert.equal(await typed(), '', 'only while the game wants it');
    await page.evaluate(() => Module._write(1));
    await page.keyboard.type('fog 2');
    await page.keyboard.press('Backspace');
    await page.keyboard.press('Shift+A');
    await page.keyboard.press('Control+KeyC');
    await page.keyboard.press('ArrowUp');
    await page.evaluate(() => window.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyE', key: '\u{1F600}' })));
    await page.keyboard.press('Enter');
    assert.equal(await typed(), 'fog 2\bA\u{1F600}\n');
    await page.evaluate(() => Module._write(0));
  });
  test('it leaves nothing behind', async () => {
    await page.evaluate(() => { Module._leavePage(); window.dispatchEvent(new KeyboardEvent('keydown', { code: 'Space', key: ' ' })); });
    await page.mouse.click(200, 200);
    assert.deepEqual(logs, []);
  });
});
