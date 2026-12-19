// SPDX-License-Identifier: MIT
// Starting resolution, the presets a player can choose and the touch controls of the browser starter.
// No browser or GPU starts. docs/reach.md has the checks that need a device.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import { KEY, TIERS, createTouch, pickQuality, qualityLabel, renderSize, startTier, stickKeys } from './template/host/web/support.js';

const web = join(import.meta.dirname, 'template/host/web');
const order = Object.keys(TIERS);
// What a desktop-class and a baseline adapter report. The values are examples, not measurements.
const large = { maxTextureDimension2D: 16384, maxBufferSize: 2 ** 31 };
const baseline = { maxTextureDimension2D: 8192, maxBufferSize: 2 ** 28 };

test('the high preset draws what the page drew before presets, so the 1280 × 720 smoke run is unchanged', () => {
  assert.deepEqual(renderSize({ width: 1280, height: 720, ratio: 1, tier: 'high', limit: 8192 }), { width: 1280, height: 720 });
  // The formula host.js used before, kept here as the control.
  const before = (box, ratio, limit) => {
    const dense = Math.min(ratio || 1, 2);
    const scale = dense * Math.min(1, Math.sqrt(2560 * 1440 / Math.max(1, box[0] * box[1] * dense * dense)));
    const side = (length) => Math.max(16, Math.min(limit, Math.round(length * scale)));
    return { width: side(box[0]), height: side(box[1]) };
  };
  for (const box of [[1280, 720], [390, 844], [844, 390], [1470, 956], [3840, 2160], [1, 1], [20000, 300]])
    for (const ratio of [1, 1.25, 2, 3])
      for (const limit of [8192, 4096])
        assert.deepEqual(renderSize({ width: box[0], height: box[1], ratio, tier: 'high', limit }), before(box, ratio, limit), `${box} at ${ratio}`);
});

test('each lower preset draws no more pixels than the one above and stays inside its budget', () => {
  assert.deepEqual(order, ['high', 'medium', 'low']);
  for (const box of [[1280, 720], [390, 844], [844, 390], [1470, 956], [3840, 2160]])
    for (const ratio of [1, 1.5, 2, 3]) {
      const pixels = order.map((tier) => {
        const size = renderSize({ width: box[0], height: box[1], ratio, tier });
        // Rounding each side can add a fraction of a row and a column.
        assert(size.width * size.height <= TIERS[tier].pixels + size.width + size.height, `${tier} ${box} at ${ratio}`);
        assert(Math.abs(size.width / size.height - box[0] / box[1]) < 0.01, `shape of ${tier} ${box}`);
        return size.width * size.height;
      });
      assert(pixels[0] >= pixels[1] && pixels[1] >= pixels[2], `${box} at ${ratio}: ${pixels}`);
    }
  // A MacBook Air panel at its default scaling: three different sizes to choose from.
  assert.deepEqual(order.map((tier) => renderSize({ width: 1470, height: 956, ratio: 2, tier }).width), [2381, 1786, 1190]);
  // A phone held upright and on its side.
  assert.deepEqual(renderSize({ width: 390, height: 844, ratio: 3, tier: 'medium' }), { width: 585, height: 1266 });
  assert.deepEqual(renderSize({ width: 844, height: 390, ratio: 3, tier: 'low' }), { width: 844, height: 390 });
});

test('a size is always drawable, whatever the page reports', () => {
  assert.deepEqual(renderSize({ width: 0, height: 0, ratio: 1 }), { width: 16, height: 16 });
  assert.deepEqual(renderSize({ width: NaN, height: 720, ratio: NaN, tier: 'none' }), { width: 16, height: 16 });
  assert.deepEqual(renderSize({ width: 1280, height: 720, ratio: NaN, tier: 'none' }), { width: 1280, height: 720 });
  assert.deepEqual(renderSize({ width: 1280, height: 720, ratio: 0, tier: 'low' }), { width: 1280, height: 720 });
  assert.deepEqual(renderSize({ width: 6000, height: 100, ratio: 1, tier: 'high', limit: 2048 }), { width: 2048, height: 100 });
});

test('the starting preset follows what the device reports', () => {
  assert.equal(startTier({ limits: large, cores: 8, memory: 8 }).tier, 'high');
  assert.equal(startTier({ limits: large }).tier, 'high'); // Safari and Firefox report no memory.
  assert.equal(startTier({ limits: baseline, cores: 8, memory: 8 }).tier, 'medium');
  assert.equal(startTier({ limits: { ...large, maxBufferSize: 2 ** 28 }, cores: 8 }).tier, 'medium');
  assert.equal(startTier({ limits: large, cores: 8, memory: 4 }).tier, 'low');
  assert.equal(startTier({ limits: large, cores: 8, touch: true }).tier, 'low');
  assert.equal(startTier({ limits: large, cores: 16, memory: 8, fallback: true }).tier, 'low');
  assert.equal(startTier({ limits: large, cores: 2 }).tier, 'low');
  assert.equal(startTier({ limits: large, cores: 8, memory: 2 }).tier, 'low');
  // Nothing reported is no reason to start high.
  for (const report of [undefined, {}, { limits: null }, { limits: {} }, { limits: { maxTextureDimension2D: 'big' } }])
    assert.equal(startTier(report).tier, 'low');
  for (const report of [{ limits: large }, { limits: baseline }, { fallback: true }, {}])
    assert.match(startTier(report).reason, /\w/);
});

test('the limit-based preset ignores the graphics card name', () => {
  const named = { limits: baseline, cores: 8, info: { vendor: 'nvidia', architecture: 'ada', description: 'GeForce RTX 4090' }, agent: 'Chrome/200' };
  assert.deepEqual(startTier(named), startTier({ limits: baseline, cores: 8 }));
  assert.deepEqual(startTier({ ...named, limits: large, info: { vendor: 'unknown', description: 'SwiftShader' } }), startTier({ limits: large, cores: 8 }));
  assert.doesNotMatch(startTier.toString(), /agent|vendor|architecture|description|info\b/);
  // The page gives it the adapter's limits. A device made without requiredLimits reports only the defaults.
  const host = readFileSync(join(web, 'host.js'), 'utf8');
  assert.match(host, /suggest\(\{ adapter: support\.adapter/);
});

test('the link, then the saved choice, then the device decide the preset', () => {
  assert.deepEqual(pickQuality({ query: null, stored: null, auto: 'medium' }), { mode: 'auto', tier: 'medium' });
  assert.deepEqual(pickQuality({ query: null, stored: 'low', auto: 'high' }), { mode: 'manual', tier: 'low' });
  assert.deepEqual(pickQuality({ query: 'high', stored: 'low', auto: 'medium' }), { mode: 'manual', tier: 'high' });
  assert.deepEqual(pickQuality({ query: 'auto', stored: 'low', auto: 'medium' }), { mode: 'auto', tier: 'medium' });
  assert.deepEqual(pickQuality({ query: 'full', stored: 'low', auto: 'medium' }), { mode: 'manual', tier: 'high' });
  assert.deepEqual(pickQuality({ query: 'balanced', stored: 'low', auto: 'high' }), { mode: 'manual', tier: 'medium' });
  assert.deepEqual(pickQuality({ slow: 'medium', auto: 'high' }), { mode: 'auto', tier: 'medium' });
  assert.deepEqual(pickQuality({ slow: 'high', auto: 'low' }), { mode: 'auto', tier: 'low' });
  assert.deepEqual(pickQuality({ stored: 'high', slow: 'medium', auto: 'low' }), { mode: 'manual', tier: 'high' });
  assert.deepEqual(pickQuality({ query: 'auto', stored: 'high', auto: 'medium', slow: 'low' }), { mode: 'auto', tier: 'medium' });
  assert.deepEqual(pickQuality({ smoke: true, stored: 'low', auto: 'low' }), { mode: 'fixed', tier: 'high' });
  assert.deepEqual(pickQuality({ smoke: true, query: 'medium', auto: 'high' }), { mode: 'manual', tier: 'medium' });
  // The menu passes its value alone.
  assert.deepEqual(pickQuality({ query: 'auto', auto: 'high' }), { mode: 'auto', tier: 'high' });
  assert.deepEqual(pickQuality({ query: 'medium', auto: 'high' }), { mode: 'manual', tier: 'medium' });
  // Unknown names are skipped and never become a preset.
  for (const bad of ['ultra', '', 'FULL', 'constructor', 'toString', '__proto__', '0'])
    assert.deepEqual(pickQuality({ query: bad, stored: bad, auto: 'medium' }), { mode: 'auto', tier: 'medium' }, bad);
  assert.deepEqual(pickQuality({ query: 'ultra', stored: 'low', auto: 'high' }), { mode: 'manual', tier: 'low' });
  assert.deepEqual(pickQuality({ query: null, stored: null, auto: 'ultra' }), { mode: 'auto', tier: 'low' });
});

test('the player reads who chose the preset and the size that is drawn', () => {
  assert.equal(qualityLabel({ mode: 'auto', tier: 'medium', width: 1920, height: 1080 }), 'Automatic: Medium, 1920 × 1080');
  assert.equal(qualityLabel({ mode: 'manual', tier: 'low', width: 1280, height: 720 }), 'Manual: Low, 1280 × 720');
  assert.equal(qualityLabel({ mode: 'fixed', tier: 'high', width: 1280, height: 720 }), 'Fixed: High, 1280 × 720');
});

test('the stick holds WASD in eight directions and nothing in the middle', () => {
  const { w, a, s, d } = KEY;
  // The bits of host::Key in game.hpp, which host.js lists in the same order.
  const host = readFileSync(join(web, 'host.js'), 'utf8');
  const keys = host.match(/const KEYS = \[([^\]]+)\]/)[1].split(',').map((name) => name.trim().replaceAll("'", ''));
  assert.deepEqual([w, a, s, d, KEY.space], ['KeyW', 'KeyA', 'KeyS', 'KeyD', 'Space'].map((name) => 1 << keys.indexOf(name)));
  assert.equal(stickKeys(0, -50, 60), w);
  assert.equal(stickKeys(-50, 0, 60), a);
  assert.equal(stickKeys(0, 50, 60), s);
  assert.equal(stickKeys(50, 0, 60), d);
  assert.equal(stickKeys(40, -40, 60), w | d);
  assert.equal(stickKeys(-40, -40, 60), w | a);
  assert.equal(stickKeys(-40, 40, 60), s | a);
  assert.equal(stickKeys(40, 40, 60), s | d);
  assert.equal(stickKeys(10, -50, 60), w, 'a thumb slightly off the axis still goes straight');
  assert.equal(stickKeys(300, 0, 60), d, 'a thumb that slides off the stick keeps its direction');
  // Nothing held.
  assert.equal(stickKeys(0, 0, 60), 0);
  assert.equal(stickKeys(10, -10, 60), 0, 'inside the dead middle');
  assert.equal(stickKeys(50, 0, 0), 0);
  assert.equal(stickKeys(NaN, 0, 60), 0);
  assert.equal(stickKeys(50, 0, NaN), 0);
  for (let turn = 0; turn < 360; turn += 5) {
    const keys = stickKeys(Math.cos(turn) * 50, Math.sin(turn) * 50, 60);
    assert(keys && !((keys & w) && (keys & s)) && !((keys & a) && (keys & d)), `turn ${turn}`);
  }
});

test('two fingers move and press Space at once, and each lets go on its own', () => {
  const touch = createTouch();
  assert.equal(touch.held(), 0);
  assert.equal(touch.take(), 0);
  assert.equal(touch.thumb(), null);
  // Finger 1 rests in the middle of a stick at (100, 500) and pushes up.
  assert.equal(touch.grab(1, 100, 500, 100, 500, 60), true);
  assert.equal(touch.held(), 0);
  touch.move(1, 100, 450);
  assert.equal(touch.held(), KEY.w);
  // Finger 2 presses Space while finger 1 still pushes.
  assert.equal(touch.press(2), true);
  assert.equal(touch.held(), KEY.w | KEY.space);
  assert.equal(touch.take(), KEY.space, 'pressed once');
  assert.equal(touch.take(), 0, 'and not again while held');
  touch.move(1, 150, 450);
  assert.equal(touch.held(), KEY.w | KEY.d | KEY.space);
  // Space lifts. The stick keeps its direction.
  touch.release(2);
  assert.equal(touch.held(), KEY.w | KEY.d);
  assert.equal(touch.press(3), true);
  assert.equal(touch.take(), KEY.space, 'a second press counts');
  touch.release(1);
  assert.equal(touch.held(), KEY.space);
  touch.release(3);
  assert.equal(touch.held(), 0);
});

test('a stray, cancelled or late finger changes nothing it does not hold', () => {
  const touch = createTouch();
  touch.grab(1, 160, 500, 100, 500, 60);
  touch.press(2);
  touch.take();
  // More fingers on a held control are refused, and their moves and lifts are ignored.
  assert.equal(touch.grab(5, 40, 500, 100, 500, 60), false);
  assert.equal(touch.press(6), false);
  assert.equal(touch.press(1), false, 'the stick finger cannot also press');
  assert.equal(touch.take(), 0);
  touch.move(5, 100, 440);
  touch.move(2, 100, 560);
  touch.release(5);
  touch.release(6);
  touch.release(99);
  assert.equal(touch.held(), KEY.d | KEY.space);
  // The browser cancels the stick finger, for example for a system gesture. Space stays held.
  touch.release(1);
  assert.equal(touch.held(), KEY.space);
  touch.move(1, 100, 440);
  assert.equal(touch.held(), KEY.space, 'a move after the cancel does not bring the stick back');
  assert.equal(touch.thumb(), null);
  // The same finger id can start again.
  assert.equal(touch.grab(1, 100, 560, 100, 500, 60), true);
  assert.equal(touch.held(), KEY.s | KEY.space);
});

test('losing the window lets go of everything, including a press that was not yet read', () => {
  const touch = createTouch();
  touch.grab(1, 40, 500, 100, 500, 60);
  touch.press(2);
  assert.equal(touch.held(), KEY.a | KEY.space);
  touch.reset();
  assert.equal(touch.held(), 0);
  assert.equal(touch.take(), 0);
  assert.equal(touch.thumb(), null);
  // The lifts that arrive later, or never, do no harm, and play resumes with new touches.
  touch.release(1);
  touch.release(2);
  touch.move(1, 100, 440);
  assert.equal(touch.held(), 0);
  assert.equal(touch.grab(7, 100, 440, 100, 500, 60), true);
  assert.equal(touch.press(8), true);
  assert.equal(touch.held(), KEY.w | KEY.space);
  assert.equal(touch.take(), KEY.space);
});

test('the drawn thumb stays inside the stick', () => {
  const touch = createTouch();
  touch.grab(1, 130, 500, 100, 500, 60);
  assert.deepEqual(touch.thumb(), { x: 0.5, y: 0 });
  touch.move(1, 100, 800);
  assert.deepEqual(touch.thumb(), { x: 0, y: 1 });
  touch.move(1, 400, 800);
  assert(Math.abs(Math.hypot(touch.thumb().x, touch.thumb().y) - 1) < 1e-9);
});

test('the page keeps its controls out of the way until play and loads nothing from elsewhere', () => {
  const page = readFileSync(join(web, 'index.html'), 'utf8'), host = readFileSync(join(web, 'host.js'), 'utf8');
  const ids = [...page.matchAll(/id="([^"]+)"/g)].map(m => m[1]);
  assert.equal(new Set(ids).size, ids.length, 'One control per ID');
  // Hidden while loading, on the unsupported page and during the scripted run.
  assert.match(page, /<div id="touch" hidden>/);
  assert.match(page, /<div id="quality" hidden>/);
  assert.match(page, /#quality\[hidden\] \{ display: none; \}/);
  const shown = host.indexOf('fingers();');
  assert(host.indexOf('return smoke(total)') < host.indexOf('\n  listen();') && shown > host.indexOf('function listen()'), 'controls appear after the smoke branch');
  assert(host.indexOf('await check(') < host.indexOf('suggest({') && host.indexOf('suggest({') < host.indexOf("import('./game.js')"), 'the preset is known before the download');
  // Every way a hold can end without a lift.
  for (const word of ["'blur'", "'pagehide'", "'visibilitychange'", "'pointercancel'", "'lostpointercapture'"]) assert(host.includes(word), word);
  // Fingers do not scroll, zoom or select the controls.
  assert.match(page, /#stick, #space \{[^}]*touch-action: none/);
  assert.match(page, /viewport-fit=cover/);
  assert.match(page, /safe-area-inset-bottom/);
  // One page, one script, and only the files the package already carries.
  assert.doesNotMatch(page, /https?:|\/\/[\w.]+\/|@import|url\(/);
  assert.deepEqual([...page.matchAll(/(?:src|href)="([^"]*)"/g)].map((found) => found[1]), ['data:,', '@GAME_DOWNLOAD@', './host.js']);
  assert.deepEqual([...host.matchAll(/from '([^']+)'|import\('([^']+)'\)/g)].map((found) => found[1] ?? found[2]), ['./support.js', './game.js']);
  assert.doesNotMatch(host, /webgl|experimental-webgl/i);
});
