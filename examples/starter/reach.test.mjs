// SPDX-License-Identifier: MIT
// Starting resolution, the presets a player can choose and the touch controls of the browser starter.
// No browser or GPU starts. docs/reach.md has the checks that need a device.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import { TIERS, computer, pickQuality, progress, qualityLabel, renderSize, startTier } from './template/host/web/support.js';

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
  // Brave answers with random numbers, so they say nothing about the computer.
  const said = { deviceMemory: 0.5, hardwareConcurrency: 2 };
  assert.equal(startTier({ limits: large, ...computer(said) }).tier, 'low');
  assert.equal(startTier({ limits: large, ...computer({ ...said, brave: {} }) }).tier, 'high');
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

test('every key of host::Input has its place in the table of input.hpp', () => {
  const names = (text) => text.split(',').map((name) => name.trim()).filter(Boolean);
  const game = readFileSync(join(web, '../game.hpp'), 'utf8'), input = readFileSync(join(web, '../input.hpp'), 'utf8');
  const keys = names(game.match(/enum class Key : unsigned \{([^}]+)\}/)[1]);
  const table = [...input.matchAll(/\{K::(\w+), /g)].map((found) => found[1] === 'leftShift' ? 'shift' : found[1]);
  assert.deepEqual(table, keys);
  assert.deepEqual(names(input.match(/names\{\s*("[^}]+)\}/)[1]).map((name) => name.replaceAll('"', '')), keys);
});

test('the page keeps its controls out of the way until play and loads nothing from elsewhere', () => {
  const page = readFileSync(join(web, 'index.html'), 'utf8'), host = readFileSync(join(web, 'host.js'), 'utf8');
  const ids = [...page.matchAll(/id="([^"]+)"/g)].map(m => m[1]);
  assert.equal(new Set(ids).size, ids.length, 'One control per ID');
  // Hidden while loading, on the unsupported page and during the scripted run.
  assert.match(page, /<div id="touch" hidden>/);
  assert.match(page, /<div id="quality" hidden>/);
  assert.match(page, /#quality\[hidden\] \{ display: none; \}/);
  const shown = host.indexOf('box.hidden = false');
  assert(host.indexOf('return smoke(total)') < host.indexOf('\n  listen();') && shown > host.indexOf('function listen()'), 'controls appear after the smoke branch');
  assert(host.indexOf('await check(') < host.indexOf('suggest({') && host.indexOf('suggest({') < host.indexOf("import('./game.js')"), 'the preset is known before the download');
  // The engine finds the controls by these names and follows the fingers. See engine/input/web/page.test.mjs.
  assert.match(page, /id="stick" data-input="Touch\.stick"/);
  assert.match(page, /id="space" data-input="Touch\.button1"/);
  for (const word of ["'blur'", "'pagehide'", "'visibilitychange'"]) assert(host.includes(word), word);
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

test('the page waits while programs become ready, then ten seconds without one', () => {
  const waits = progress();
  // A slow browser: one program every four seconds, for a minute.
  for (let time = 0, left = 15; left; time += 4000, --left) assert(waits(left, time), `${left} left`);
  assert.equal(waits(0, 60000), false);
  assert(waits(3, 70000) && waits(3, 79999), 'the next change of quality');
  assert.equal(waits(3, 80000), false, 'nothing finished for ten seconds');
  assert(waits(2, 90000), 'one more is ready');
});
