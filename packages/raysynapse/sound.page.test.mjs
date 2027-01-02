// SPDX-License-Identifier: MIT
// Plays the sound of the finished package in real browsers. No GPU and no speakers needed.
//   make npm
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/sound.page.test.mjs
// RAYSYNAPSE_SOUND_BROWSERS and RAYSYNAPSE_SOUND_WEBKIT work as in raysynapse/sound/web/page.test.mjs, which tests the mixer itself.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, RAYSYNAPSE_PACKAGE, RAYSYNAPSE_SOUND_BROWSERS = 'chromium', RAYSYNAPSE_SOUND_WEBKIT } = process.env;
const skip = !PLAYWRIGHT_PATH || !RAYSYNAPSE_PACKAGE ? 'Set PLAYWRIGHT_PATH and RAYSYNAPSE_PACKAGE' : false;
const types = { '.js': 'text/javascript', '.wasm': 'application/wasm', '.json': 'application/json' };
const options = {
  chromium: { channel: 'chromium', args: ['--autoplay-policy=document-user-activation-required'], ignoreDefaultArgs: ['--mute-audio'] },
  webkit: RAYSYNAPSE_SOUND_WEBKIT ? { executablePath: RAYSYNAPSE_SOUND_WEBKIT } : {},
};
// What docs/typescript.md tells a strict page to allow.
const policy = "default-src 'self'; script-src 'self' 'wasm-unsafe-eval' blob:";
const page = '<!doctype html><title>Sound</title><button>Start</button><script type="module" src="game.js"></script>';
// A game without a picture: a mixer, a frame loop, and a tone made here.
const game = `
import { createSounds, decibels, groups, RaySynapseError } from './lib/sound.js';
const Own = AudioWorkletNode;
window.AudioWorkletNode = class extends Own { constructor(...all) { super(...all); window.node = this; } };
const tone = (hertz, seconds, level = 0.25) => {
  const count = Math.round(48000 * seconds), view = new DataView(new ArrayBuffer(44 + count * 2));
  [0x52494646, , 0x57415645, 0x666d7420].forEach((word, i) => view.setUint32(i * 4, word));
  [[4, 36 + count * 2, 4], [16, 16, 4], [20, 1, 2], [22, 1, 2], [24, 48000, 4], [28, 96000, 4], [32, 2, 2], [34, 16, 2], [40, count * 2, 4]].forEach(([at, value, size]) => size === 4 ? view.setUint32(at, value, true) : view.setUint16(at, value, true));
  view.setUint32(36, 0x64617461);
  for (let i = 0; i < count; ++i) view.setInt16(44 + i * 2, Math.round(32767 * level * Math.sin(2 * Math.PI * hertz * i / 48000)), true);
  return view.buffer;
};
const seen = [], sounds = await createSounds({ seed: 3 });
let broke = null;
setInterval(() => { try { sounds.update(1 / 60); } catch (error) { broke = error.message; } seen.push(sounds.state.status); }, 16);
Object.assign(window, { sounds, tone, groups, decibels, RaySynapseError, createSounds, seen, took: () => { const now = broke; broke = null; return now; } });
// The level of each speaker over the last 0.17 seconds.
window.levels = async () => {
  const { context } = node, split = new ChannelSplitterNode(context, { numberOfOutputs: 2 });
  const ears = [0, 1].map((i) => { const ear = new AnalyserNode(context, { fftSize: 8192 }); split.connect(ear, i); return ear; });
  node.connect(split);
  await new Promise((wake) => setTimeout(wake, 500));
  const heard = ears.map((ear) => { const x = new Float32Array(8192); ear.getFloatTimeDomainData(x); return Math.hypot(...x) / Math.sqrt(8192); });
  node.disconnect(split);
  return heard;
};
window.until = async (done) => { for (let i = 0; i < 300; ++i) { if (done()) return true; await new Promise((wake) => setTimeout(wake, 20)); } return false; };
await sounds.load('hum', tone(220, 1));
window.first = sounds.play('hum', { loop: true });
`;

for (const name of skip ? ['no browser'] : RAYSYNAPSE_SOUND_BROWSERS.split(',')) describe(name, { skip }, () => {
  let server, browser, tab;
  const logs = [], asked = [], run = (code, value) => tab.evaluate(code, value);
  before(async () => {
    server = createServer((request, response) => {
      const path = new URL(request.url, 'http://x').pathname.replace(/^\/games\/sound\//, '');
      asked.push(path);
      if (path === '' || path === 'nothing.wav') return response.writeHead(200, { 'content-type': 'text/html', 'content-security-policy': policy }).end(page); // Some hosts answer everything with their page.
      if (path === 'game.js') return response.writeHead(200, { 'content-type': 'text/javascript' }).end(game);
      const file = join(resolve(RAYSYNAPSE_PACKAGE), 'dist', path.replace(/^lib\//, ''));
      if (!path.startsWith('lib/') || !existsSync(file)) return response.writeHead(404).end();
      response.writeHead(200, { 'content-type': types[extname(file)] }).end(readFileSync(file));
    });
    await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
    const playwright = await import(pathToFileURL(join(PLAYWRIGHT_PATH, 'index.mjs')).href);
    browser = await playwright[name].launch({ headless: true, ...options[name] });
    tab = await browser.newPage();
    tab.on('console', (message) => logs.push(message.text()));
    tab.on('pageerror', (error) => logs.push('page error: ' + error.message));
    await tab.goto(`http://127.0.0.1:${server.address().port}/games/sound/`);
    await new Promise((wake) => setTimeout(wake, 800));
    await tab.click('button');
    await tab.waitForFunction(() => window.first && sounds.state.status === 'playing', null, { timeout: 10000 }).catch(() => assert.fail([...logs, ...asked].join('\n')));
  });
  after(async () => { await browser?.close(); server?.close(); });

  test('a page with sound alone downloads its own module and waits for a click', async () => {
    assert.deepEqual(asked.filter((path) => path.endsWith('.wasm')), ['lib/raysynapse-sound.wasm']);
    assert(!asked.some((path) => /renderer|native|raysynapse\.js/.test(path)), asked.join(' '));
    if (name === 'chromium') assert((await run(() => seen)).includes('blocked'));
    assert.deepEqual(logs.filter((line) => /error|refused/i.test(line)), []);
  });
  test('options, places and voices', async () => {
    const heard = await run(async () => {
      const middle = await levels();
      sounds.listen({ position: [0, 0, 0], direction: [0, 0, -1], up: [0, 1, 0] });
      sounds.stop(first, 0);
      const voice = sounds.play('hum', { loop: true, at: [2, 0, 0], space: { close: 1, reach: 11, curve: 'linear', air: 0, size: 0 } });
      const right = await levels(), level = sounds.voices().find((v) => v.voice.slot === voice.slot)?.level;
      const moved = sounds.move(voice, { x: -2, y: 0, z: 0 }), left = await levels();
      const quiet = sounds.volume(voice, 0), none = await levels();
      const playing = sounds.playing(voice), stopped = sounds.stop(voice);
      await until(() => !sounds.playing(voice) && sounds.state.playing === 0); // It fades for a moment.
      return { middle, right, left, level, moved, quiet, none, playing, stopped, after: sounds.playing(voice), again: sounds.stop(voice), never: sounds.stop(null) };
    });
    const each = 0.25 / Math.SQRT2 * Math.SQRT1_2, near = (got, want, what) => assert(Math.abs(got - want) < 0.03 * want + 1e-4, `${what}: ${got}, not ${want}`);
    near(heard.middle[0], each, 'left of the middle'), near(heard.middle[1], each, 'right of the middle');
    near(heard.right[1], 0.25 / Math.SQRT2 * 0.9, 'on the right, a tenth of the way out'), assert(heard.right[0] < 0.01, String(heard.right));
    near(heard.left[0], 0.25 / Math.SQRT2 * 0.9, 'moved to the left'), assert(heard.left[1] < 0.01);
    assert(Math.abs(heard.level - 20 * Math.log10(0.25 / Math.SQRT2 * 0.9)) < 5, `level ${heard.level}`);
    assert(heard.none[0] < 1e-4 && heard.none[1] < 1e-4);
    assert.deepEqual([heard.moved, heard.quiet, heard.playing, heard.stopped, heard.after, heard.again, heard.never], [true, true, true, true, false, false, false]);
  });
  test('groups, mixes, limits and variations', async () => assert.deepEqual(await run(async () => {
    const engines = sounds.group('engines'), same = sounds.group('engines');
    for (const n of [1, 2, 3]) await sounds.load('step' + n, tone(300 * n, 0.1));
    sounds.limit('hum', { copies: 2, stop: 'none' });
    const some = [1, 2, 3].map(() => sounds.play('hum', { loop: true, group: engines })), counted = some.map((v) => v !== null);
    const volume = (sounds.volume(engines, 0.5), sounds.volume(engines));
    const made = [sounds.duck(groups.music, groups.speech, { volume: 0.2, from: 2000 }), sounds.hold(engines, 0.5), sounds.save('quiet', [{ group: groups.effects, volume: 0.1, treble: 900 }]), sounds.blend('quiet'), sounds.blend('quiet', 0), sounds.vary('step', { pitch: 0.1 }), sounds.vary('either', { files: ['step1', 'step2'] })];
    sounds.priority(engines, 'high'), sounds.level(groups.speech, -20), sounds.measure(), sounds.pause(engines), sounds.resume(engines);
    const step = sounds.play('step'), either = sounds.play('either');
    sounds.stop(groups.all, 0);
    await until(() => sounds.state.playing === 0);
    return { group: engines.index === same.index && engines.index > 4, counted, volume, made, step: !!step, either: !!either, playing: sounds.state.playing, half: Math.round(decibels(-6.0206) * 1000) };
  }), { group: true, counted: [true, true, false], volume: 0.5, made: [true, true, true, true, true, true, true], step: true, either: true, playing: 0, half: 500 }));
  test('music with layers, and a sound that follows a value', async () => {
    const got = await run(async () => {
      await sounds.load('calm/pad', tone(200, 2)), await sounds.load('calm/drums', tone(400, 2)), await sounds.load('fight', tone(500, 2));
      sounds.music({ layers: [{ file: 'calm/pad' }, { file: 'calm/drums', volume: 0 }], tempo: 120 });
      await until(() => sounds.state.music === 'calm/pad' && sounds.beat > 0.5);
      const layer = sounds.layer(1, 1), none = sounds.layer(5, 1), { music, beat } = sounds.state;
      sounds.music('fight', { when: 'now', fade: 0.1 });
      const changed = await until(() => sounds.state.music === 'fight');
      sounds.stopMusic({ when: 'now', fade: 0 });
      const ended = await until(() => sounds.state.music === '' && sounds.state.playing === 0);
      const engine = sounds.drive([{ file: 'hum', volume: { points: [[0, 0], [1, 1]] }, pitch: { points: [{ x: 0, y: 1 }, { x: 1, y: 2 }] } }], 0);
      const still = await levels();
      const driven = sounds.drive(engine, 1), fast = await levels();
      sounds.stop(engine, 0);
      return { layer, none, music, beat, changed, ended, still, driven, fast };
    });
    assert.deepEqual([got.layer, got.none, got.music, got.changed, got.ended, got.driven], [true, false, 'calm/pad', true, true, true]);
    assert(got.beat > 0 && got.beat < 4 && got.still[0] < 1e-4 && Math.abs(got.fast[0] - 0.125) < 0.005, JSON.stringify(got));
  });
  test('a mouth follows a voice', async () => {
    const got = await run(async () => {
      // Half a second of silence, and then an "ah": the overtones of a deep voice, louder near 750, 1200 and 2600 hertz.
      const file = tone(1, 1.5), view = new DataView(file), near = (f, at, wide) => 1 / (1 + ((f - at) / wide) ** 2);
      for (let i = 0; i < 72000; ++i) {
        let x = 0;
        if (i > 24000) for (let f = 120; f < 4000; f += 120) x += (near(f, 750, 90) + 0.5 * near(f, 1200, 110) + 0.2 * near(f, 2600, 160)) * Math.sin(2 * Math.PI * f * i / 48000 + f);
        view.setInt16(44 + i * 2, Math.max(-1, Math.min(1, x / 4)) * 24000, true);
      }
      await sounds.load('ah', file);
      const line = sounds.play('ah', { group: groups.speech }), start = performance.now(), shut = [], open = [], sums = [];
      while (sounds.playing(line)) {
        const mouth = sounds.mouth(line), now = (performance.now() - start) / 1000;
        if (now > 0.1 && now < 0.35) shut.push(mouth[0]);
        if (now > 0.7 && now < 1.3) open.push(mouth[0]), sums.push(mouth.reduce((a, b) => a + b));
        await new Promise((wake) => setTimeout(wake, 20));
      }
      const after = sounds.mouth(line), mean = (list) => list.reduce((a, b) => a + b, 0) / list.length;
      return { size: after.length, after: after[0], none: sounds.mouth(null)[0], shut: mean(shut), open: mean(open), sum: mean(sums), counts: [shut.length, open.length] };
    });
    assert.deepEqual([got.size, got.after, got.none], [15, 1, 1]);
    assert(got.counts[0] > 2 && got.counts[1] > 5 && got.shut > 0.8 && got.open < 0.3 && Math.abs(got.sum - 1) < 0.05, JSON.stringify(got));
  });
  test('rooms and walls', async () => {
    const got = await run(async () => {
      sounds.rooms([{ at: [0, 0, 0], half: [5, 5, 5], room: { seconds: 1.5 } }]);
      const places = [];
      sounds.walls((sound, listener) => { places.push([sound, listener]); return { direct: 1, echo: 1 }; }, { volume: 0.1 });
      const voice = sounds.play('hum', { loop: true, at: [0, 0, -1], space: { size: 0 } });
      await until(() => sounds.state.muffled === 1 && sounds.state.echo > 1);
      const { muffled, echo } = sounds.state, [left] = await levels();
      took();
      sounds.walls(() => { throw new Error('The ray broke'); });
      let error = null;
      await until(() => (error ??= took()));
      sounds.walls(null), sounds.rooms([]);
      const clear = await until(() => sounds.state.muffled === 0);
      sounds.stop(voice, 0);
      return { muffled, echo, left, place: places[0], error, clear };
    });
    assert.deepEqual([got.muffled, got.place, got.error, got.clear], [1, [[0, 0, -1], [0, 0, 0]], 'The ray broke', true]);
    assert(Math.abs(got.echo - 1.5) < 0.01 && got.left > 0.004 && got.left < 0.02, JSON.stringify(got));
  });
  test('mistakes are named', async () => {
    const got = await run(async () => {
      const code = async (call) => { try { await call(); return 'nothing'; } catch (error) { return error instanceof RaySynapseError ? `${error.code}: ${error.message}` : String(error); } };
      const broken = await sounds.load('broken', new Uint8Array(200));
      await until(() => sounds.info('broken').stage === 'failed');
      const other = await createSounds(), mine = sounds.play('hum', { loop: true });
      const foreign = other.stop(mine);
      other.dispose();
      const errors = [
        await code(() => sounds.load('gone', 'gone.wav')), await code(() => sounds.load('page', 'nothing.wav')), await code(() => sounds.play('hum', { volum: 1 })),
        await code(() => sounds.play('hum', { group: 'music' })), await code(() => sounds.play('hum', { priority: 'highest' })), await code(() => sounds.move(mine, [1, 2])), await code(() => sounds.stop(7)),
        await code(() => sounds.music({ layers: 'calm' })), await code(() => other.play('hum')),
      ];
      const unknown = sounds.play('hun');
      return { stage: broken.stage, errors, foreign, unknown, problems: sounds.problems, why: sounds.why('broken'), json: JSON.parse(sounds.json()).status, info: sounds.info('hum') };
    });
    assert.deepEqual(got.errors.map((text) => text.split(':')[0]), ['network', 'network', 'option', 'option', 'option', 'option', 'option', 'option', 'disposed'], got.errors.join('\n'));
    assert.match(got.errors.join('\n'), /answered 404[\s\S]*a page instead of the sound[\s\S]*no setting volum\. Did you mean volume\?[\s\S]*play\.group takes an object[\s\S]*'vital'[\s\S]*move at takes 3[\s\S]*stop takes what play\(\) returned, or a group[\s\S]*music\.layers takes a list/);
    assert(!got.foreign && got.unknown === null);
    assert.match(got.problems.map((p) => `${p.sound}: ${p.message}`).join('\n'), /broken: [\s\S]*hun: .*Did you mean "hum"/);
    assert.equal(got.json, 'playing');
    assert.equal(got.info.stage, 'ready');
    assert.equal(got.info.seconds, 1);
    assert(got.why.length > 10);
  });
});
