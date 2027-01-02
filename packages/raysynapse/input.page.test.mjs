// SPDX-License-Identifier: MIT
// Plays with the input of the finished package in real browsers. No GPU needed.
//   make npm
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/input.page.test.mjs
// RAYSYNAPSE_INPUT_BROWSERS and RAYSYNAPSE_INPUT_WEBKIT work as in raysynapse/input/web/page.test.mjs, which tests the module itself.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, beforeEach, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, RAYSYNAPSE_PACKAGE, RAYSYNAPSE_INPUT_BROWSERS = 'chromium', RAYSYNAPSE_INPUT_WEBKIT } = process.env;
const skip = !PLAYWRIGHT_PATH || !RAYSYNAPSE_PACKAGE ? 'Set PLAYWRIGHT_PATH and RAYSYNAPSE_PACKAGE' : false;
const types = { '.js': 'text/javascript', '.wasm': 'application/wasm' };
// What docs/typescript.md tells a strict page to allow.
const policy = "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; style-src 'unsafe-inline'";
const page = `<!doctype html><title>Input</title><style>body{margin:0}</style><main></main><script type="module" src="game.js"></script>`;
// A game without a picture. Its canvas is in a shadow root, where no selector of the page finds it.
const game = `
import * as input from './lib/input.js';
const canvas = Object.assign(document.createElement('canvas'), { width: 800, height: 600 });
canvas.style.cssText = 'display:block;width:800px;height:600px';
document.querySelector('main').attachShadow({ mode: 'open' }).append(canvas);
const { createDevices, cross, pair, chord } = input, devices = await createDevices({ canvas });
const list = {
  walk: { type: 'stick', bindings: [cross('KeyW', 'KeyA', 'KeyS', 'KeyD'), 'Pad.leftStick'] },
  look: { type: 'look', bindings: ['Mouse.drag', 'Pad.rightStick', 'Touch.look'] },
  jump: { bindings: ['Space', 'Pad.south'] },
  crouch: { bindings: ['KeyC'], toggle: true },
  save: { bindings: [chord('ControlLeft', 'KeyJ')] },
  zoom: { type: 'axis', bindings: [pair('KeyQ', 'KeyE'), 'Mouse.wheel'] },
  accept: { bindings: ['Space', 'Enter'], set: 'menu' },
};
const player = devices.actions(list, { hold: 0.05 });
window.frame = () => { devices.poll(); player.update(); };
Object.assign(window, { input, canvas, devices, player, list });
`;
const XBOX = 'Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 0b13)';

for (const name of skip ? ['no browser'] : RAYSYNAPSE_INPUT_BROWSERS.split(',')) describe(name, { skip }, () => {
  let server, browser, context, tab;
  const logs = [], asked = [], run = (code, value) => tab.evaluate(code, value);
  before(async () => {
    server = createServer((request, response) => {
      const path = new URL(request.url, 'http://x').pathname.replace(/^\/games\/input\//, '');
      asked.push(path);
      if (path === '') return response.writeHead(200, { 'content-type': 'text/html', 'content-security-policy': policy }).end(page);
      if (path === 'game.js') return response.writeHead(200, { 'content-type': 'text/javascript' }).end(game);
      const file = join(resolve(RAYSYNAPSE_PACKAGE), 'dist', path.replace(/^lib\//, ''));
      if (!path.startsWith('lib/') || !existsSync(file)) return response.writeHead(404).end();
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
    tab = await context.newPage();
    tab.setDefaultTimeout(5000);
    logs.length = asked.length = 0;
    tab.on('console', (message) => logs.push(message.text()));
    tab.on('pageerror', (error) => logs.push('page error: ' + error.message));
    await tab.addInitScript((id) => {
      window.pads = [], window.shakes = [];
      Object.defineProperty(navigator, 'getGamepads', { value: () => window.pads.map((p) => ({ ...p, buttons: [...p.buttons], axes: [...p.axes] })) });
      window.plug = () => window.pads.push({ id, mapping: 'standard', index: window.pads.length, connected: true, timestamp: 0, axes: [0, 0, 0, 0], buttons: Array.from({ length: 17 }, () => ({ pressed: false, touched: false, value: 0 })),
        vibrationActuator: { effects: ['dual-rumble'], playEffect: (type, how) => { window.shakes.push(how); return Promise.resolve('complete'); }, reset: () => Promise.resolve('complete') } });
      window.hold = (pad, button, value) => { window.pads[pad].buttons[button] = { pressed: value > 0, value }; };
    }, XBOX);
    await tab.goto(`http://127.0.0.1:${server.address().port}/games/input/`);
    await tab.waitForFunction(() => window.player, null, { timeout: 10000 }).catch(() => assert.fail([...logs, ...asked].join('\n')));
  });

  test('a page with input alone downloads its own module', () => {
    assert.deepEqual(asked.filter((path) => path.endsWith('.wasm')), ['lib/raysynapse-input.wasm']);
    assert(!asked.some((path) => /renderer|native|sound|raysynapse\.js/.test(path)), asked.join(' '));
    assert.deepEqual(logs.filter((line) => /error|refused/i.test(line)), []);
  });
  test('keys, a chord, an axis and the wheel', async () => {
    await tab.keyboard.down('KeyW'), await tab.keyboard.down('KeyD'), await tab.keyboard.down('KeyE'), await tab.keyboard.press('Space'), await tab.keyboard.press('KeyC');
    const first = await run(() => { frame(); return { walk: player.stick('walk'), jump: [player.pressed('jump'), player.presses('jump'), player.down('jump'), player.released('jump')], zoom: player.axis('zoom'), crouch: player.down('crouch'), prompt: player.prompt('jump'), source: player.source }; });
    assert(first.walk.every((value) => Math.abs(value - Math.SQRT1_2) < 1e-5), String(first.walk));
    assert.deepEqual([first.jump, first.zoom, first.crouch], [[true, 1, true, true], 1, true]);
    assert.deepEqual(first.prompt, { binding: 'Space', source: 'keyboard', family: 'generic', text: 'Space' });
    assert.equal(first.source, 'keyboard');
    await tab.keyboard.up('KeyE'), await tab.keyboard.down('ControlLeft'), await tab.keyboard.press('KeyJ'), await tab.mouse.move(300, 200), await tab.mouse.wheel(0, -100);
    await tab.waitForTimeout(60);
    assert.deepEqual(await run(() => { frame(); return [player.pressed('save'), player.pressed('jump'), player.change('zoom') > 0, player.down('crouch'), devices.pointer]; }), [true, false, true, true, [300, 200]]);
  });
  test('a gamepad: sticks, prompts, rumble and who it is', async () => {
    const got = await run(() => {
      plug(), frame();
      hold(0, 0, 1), (pads[0].axes = [0, -1, 1, 0]), frame();
      const pad = devices.pressed, info = devices.find(pad), seen = devices.list.map((device) => device.kind);
      const out = { pressed: player.pressed('jump'), walk: player.stick('walk'), source: player.source, prompt: player.prompt('jump'), keys: player.prompt('jump', 'keyboard').text, info: { ...info, id: info.id === pad }, seen, happened: devices.events.some((e) => e.type === 'control' && e.control === 'Pad.south' && e.device === pad) };
      player.rumble({ low: 1, seconds: 0.2 }), devices.rumble(pad, { high: 0.5 }), frame();
      return { ...out, shake: shakes.at(-1), look: player.look('look')[0] >= 0, gone: devices.find(null) };
    });
    assert.deepEqual([got.pressed, got.walk, got.source, got.keys, got.happened, got.gone], [true, [0, 1], 'pad', 'Space', true, null]);
    assert.deepEqual(got.prompt, { binding: 'Pad.south', source: 'pad', family: 'xbox', text: 'A' });
    assert.deepEqual([got.info.id, got.info.kind, got.info.family, got.info.vendor, got.info.product, got.info.rumble], [true, 'pad', 'xbox', 0x45e, 0xb13, true]);
    assert.deepEqual(got.seen, ['keyboard', 'mouse', 'touch', 'pad']);
    assert(got.shake.strongMagnitude === 1 && got.shake.weakMagnitude === 0.5, JSON.stringify(got.shake));
  });
  test('sets, steps and a press just before landing', async () => {
    await tab.keyboard.press('Space');
    assert.deepEqual(await run(() => {
      frame();
      const steps = [player.step(1 / 120), player.step(1 / 120)].map((step) => step.presses('jump')), late = [player.take('jump', 1), player.take('jump', 1)];
      player.enable('menu', true);
      devices.post(devices.keyboard, 'Space', 1), frame();
      const menu = [player.pressed('accept'), player.pressed('jump'), player.enabled('menu')];
      player.disable('menu');
      return { sum: steps[0] >= steps[1], late, menu, off: player.enabled('menu') };
    }), { sum: true, late: [true, false], menu: [true, false, true], off: false });
  });
  test('players choose their controls, and a page keeps them', async () => {
    await run(() => { player.listen('jump', 'keyboard'), frame(); });
    await tab.keyboard.press('KeyC');
    const got = await run(() => {
      frame();
      const change = player.heard(), again = player.heard(), bound = player.bind(change), settings = player.settings;
      player.settings = { ...settings, invertLookY: true, stickTurn: [4, 2] };
      const saved = player.save(), now = [player.list.jump.bindings, player.list.crouch.bindings];
      player.reset();
      const back = player.list.jump.bindings, lost = player.load(saved);
      return { change, again, bound, now, back, lost, loaded: player.list.jump.bindings, invert: player.settings.invertLookY, turn: player.settings.stickTurn, hold: player.settings.hold, without: player.without('pad'), words: player.text('ControlLeft+KeyJ'), bad: player.load('no').length > 0 };
    });
    assert.deepEqual(got.change, { action: 'jump', from: 'Space', to: 'KeyC', before: 'Space', after: 'KeyC', others: ['crouch'] });
    assert.deepEqual([got.again, got.bound, got.now, got.back, got.lost, got.loaded], [null, true, [['KeyC', 'Pad.south'], ['Space']], ['Space', 'Pad.south'], [], ['KeyC', 'Pad.south']]);
    assert.deepEqual([got.invert, got.turn, got.without, got.bad], [true, [4, 2], ['crouch', 'save', 'zoom', 'accept'], true]);
    assert.equal(got.words, 'Left Ctrl + J');
    assert(Math.abs(got.hold - 0.05) < 1e-9);
  });
  test('fingers, and a stick that the page draws', async () => {
    const got = await run(() => {
      const at = (type, x, y) => canvas.dispatchEvent(new PointerEvent(type, { pointerId: 7, pointerType: 'touch', clientX: x, clientY: y, pressure: 0.5, bubbles: true, composed: true, cancelable: true, isPrimary: true }));
      at('pointerdown', 400, 300), frame(), at('pointermove', 460, 300), frame();
      const turned = player.look('look')[0], [finger] = devices.contacts;
      at('pointerup', 460, 300), frame();
      return { turned, finger, left: devices.contacts.length, source: player.source };
    });
    assert(got.turned > 0.05, String(got.turned));
    assert.deepEqual([got.finger.at, got.finger.pen, got.left, got.source], [[460, 300], false, 0, 'touch']);
  });
  test('a recording plays again, and a second player owns a gamepad', async () => {
    assert.deepEqual(await run(() => {
      devices.record(true), devices.advance(0.1), player.update();
      devices.post(devices.keyboard, 'Space', 1), devices.advance(0.1), player.update();
      devices.post(devices.keyboard, 'Space', 0), devices.advance(0.1), player.update();
      devices.record(false);
      const text = devices.recording, complete = !devices.recordingFull, played = complete && devices.play(text);
      let presses = 0;
      for (let i = 0; i < 10 && devices.playing; ++i) devices.advance(0.1), player.update(), (presses += player.presses('jump'));
      const pad = devices.connect({ name: 'Drawn by the page', family: 'nintendo' }), second = devices.actions({ jump: { bindings: ['Pad.south'] } });
      second.own(pad), player.own(devices.keyboard);
      devices.post(pad, 'Pad.south', 1), devices.advance(0.1), player.update(), second.update();
      const both = [player.presses('jump'), second.presses('jump'), second.prompt('jump').text];
      devices.disconnect(pad), devices.advance(0.1), second.update();
      const after = [second.cancelled('jump'), devices.find(pad)];
      second.dispose();
      return { played, presses, both, after };
    }), { played: true, presses: 1, both: [0, 1, 'B'], after: [true, null] });
  });
  test('mistakes are named, and none stops the game', async () => {
    const got = await run(async () => {
      const errors = [], attempt = async (what) => { try { await what(); errors.push('nothing'); } catch (error) { errors.push(`${error.code}: ${error.message}`); } };
      await attempt(() => input.createDevices({}));
      await attempt(() => devices.actions({ jump: { bindings: ['Spcae'] } }));
      await attempt(() => devices.actions({ jump: { type: 'buton', bindings: ['Space'] } }));
      await attempt(() => devices.actions({ jump: { bindings: ['Pad.leftStick'] } }));
      await attempt(() => devices.actions({ jump: {} }));
      await attempt(() => { player.settings = { mouseTrun: 1 }; });
      await attempt(() => player.enable('mnu'));
      await attempt(() => devices.post(devices.keyboard, 'Space', NaN));
      const quiet = [player.pressed('jmp'), player.pressed('jmp'), player.stick('jump'), player.prompt('jmp').text], problems = player.problems;
      frame();
      const other = await input.createDevices({ canvas }), one = other.actions({ jump: { bindings: ['Space'] } });
      other.dispose();
      await attempt(() => other.poll());
      await attempt(() => one.update());
      return { errors, quiet, problems, alive: player.pressed('jump') };
    });
    assert.deepEqual(got.errors.map((text) => text.split(':')[0]), [...Array(8).fill('option'), 'disposed', 'disposed'], got.errors.join('\n'));
    assert.match(got.errors.join('\n'), /createDevices takes \{ canvas \}[\s\S]*"jump" has "Spcae"[\s\S]*jump\.type takes 'button'[\s\S]*jump[\s\S]*"jump" needs bindings[\s\S]*mouseTrun\. Did you mean mouseTurn\?[\s\S]*no set "mnu"\. Did you mean menu\?[\s\S]*finite number/);
    assert.deepEqual([got.quiet, got.alive], [[false, false, [0, 0], ''], false]);
    assert.match(got.problems.join('\n'), /no action "jmp"\. Did you mean jump\?\nstick\(\) cannot read "jump"/);
    assert.equal(logs.filter((line) => line.includes('jmp')).length, 1);
  });
});
