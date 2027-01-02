// SPDX-License-Identifier: MIT
// Starting resolution, the presets a player can choose and the touch controls of the browser starter.
// No browser or GPU starts. docs/reach.md has the checks that need a device.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import { names, play } from './review/displays.mjs';
import { autoSteps, computer, fittingStep, measureStep, pacer, pickQuality, progress, qualityLabel, refreshRate, renderSize, startLimit, startTier, stepOf } from './template/host/web/support.js';

const web = join(import.meta.dirname, 'template/host/web');
// The table that the Windows player and the page share.
const rows = readFileSync(join(web, '../resolution.hpp'), 'utf8').match(/Step steps\[\]\{([^;]*)\};/)[1];
const table = [...rows.matchAll(/\{Preset::(\w+), Scale::(\w+), ([\d.]+)f?, ([\d.]+)f?, ([\d.]+)f?\}/g)].map(([, preset, scale, picture, rate, work]) =>
  ({ preset, scene: { native: 100, percent67: 67, percent50: 50 }[scale], picture: Number(picture), rate: Number(rate), work: Number(work) }));
const steps = table.map((row) => row.work), rates = table.map((row) => row.rate);
const top = (at) => stepOf(table, table[at].preset); // During play only the size of the scene goes up again.
// What a desktop-class and a baseline adapter report. The values are examples, not measurements.
const large = { maxTextureDimension2D: 16384, maxBufferSize: 2 ** 31 };
const baseline = { maxTextureDimension2D: 8192, maxBufferSize: 2 ** 28 };

test('every preset draws a picture with the pixels of the display', () => {
  assert.deepEqual([...new Set(table.map((row) => row.preset))], ['high', 'medium', 'low']);
  for (const preset of ['high', 'medium', 'low']) assert.equal(table[stepOf(table, preset)].picture, 1, preset);
  assert.equal(table[0].scene, 100, 'High starts with every pixel of the scene');
  // Lower steps take less time: a smaller scene, a lower preset, and last a smaller picture.
  table.slice(1).forEach((row, i) => assert(row.work < table[i].work && row.scene <= table[i].scene && row.picture <= table[i].picture, JSON.stringify(row)));
  for (const [width, height, ratio, size] of [[3840, 2160, 1, [3840, 2160]], [1920, 1080, 2, [3840, 2160]], [1470, 956, 2, [2940, 1912]], [390, 844, 3, [1170, 2532]], [1280, 720, 1, [1280, 720]]])
    assert.deepEqual(Object.values(renderSize({ width, height, ratio })), size, `${width} × ${height} at ${ratio}`);
  assert.deepEqual(renderSize({ width: 1920, height: 1080, ratio: 2, share: 0.5 }), { width: 1920, height: 1080 });
});

test('a size is always drawable, whatever the page reports', () => {
  assert.deepEqual(renderSize({ width: 0, height: 0, ratio: 1 }), { width: 16, height: 16 });
  assert.deepEqual(renderSize({ width: NaN, height: 720, ratio: NaN }), { width: 16, height: 16 });
  assert.deepEqual(renderSize({ width: 1280, height: 720, ratio: NaN }), { width: 1280, height: 720 });
  assert.deepEqual(renderSize({ width: 1280, height: 720, ratio: 0 }), { width: 1280, height: 720 });
  // Inside the texture limit the picture keeps its shape.
  assert.deepEqual(renderSize({ width: 6000, height: 3000, ratio: 1, limit: 2048 }), { width: 2048, height: 1024 });
  // Inside the memory too. `most` is what host::mostPixels() gives a browser: every pixel of a 5K display, not of a 6K one.
  const most = 760 * 2 ** 20 / 54;
  assert.deepEqual(renderSize({ width: 2560, height: 1440, ratio: 2, most }), { width: 5120, height: 2880 });
  assert.deepEqual(renderSize({ width: 3008, height: 1692, ratio: 2, most }), { width: 5122, height: 2881 });
});

test('automatic quality aims at the rate of the display, up to 120 frames a second', () => {
  const run = (hz, cost, more) => { const pace = pacer({ steps, rates, display: hz, top }); return { pace, ...play(pace, steps, { seconds: 120, hz, cost, ...more }) }; };
  // A card that draws High in 7 ms keeps it everywhere.
  for (const hz of [60, 120, 144, 240]) assert.deepEqual(run(hz, (work) => 7 * work).moves, [], `${hz} Hz`);
  // 12 ms is enough at 60 Hz. At 120 Hz the next step reaches the rate.
  assert.deepEqual(run(60, (work) => 12 * work).moves, []);
  const quick = run(120, (work) => 12 * work);
  assert.equal(names(quick.moves)[0], 'slow 1');
  assert(quick.pace.step === 1 && quick.fps > 115 && quick.moves.length <= 3, JSON.stringify(quick.moves));
  // Where the browser stops at 60 on such a display, a smaller scene would only cost detail.
  const held = run(120, (work) => 5 * work, { cap: 60 });
  assert.deepEqual(names(held.moves), ['slow 1', 'limited 0']);
  // A slow card never gives up more than one step for a rate above 60.
  for (const cost of [10, 12, 14]) assert(run(240, (work) => cost * work).pace.step <= 1, `${cost} ms at 240 Hz`);
});

test('automatic quality goes down when frames are late, and only the scene gets its size back', () => {
  const pace = pacer({ steps, rates, top });
  const { moves } = play(pace, steps, { seconds: 60, cost: (work, time) => (time < 8 ? 50 : 9) * work });
  // First a smaller scene. It helps, but not enough, so the next one is the first step that fits.
  assert.deepEqual(names(moves), ['slow 1', 'slow 3', 'room 2']);
  assert(moves[1].at < 4 && moves[2].at - moves[1].at >= 6, JSON.stringify(moves));
  // A step that fails after such a try stays off until the window changes.
  const steep = pacer({ steps, rates, top });
  assert.deepEqual(names(play(steep, steps, { seconds: 600, cost: (work) => 25 * work, waits: false }).moves), ['slow 1', 'room 0', 'slow 1']);
  steep.resize(steps);
  assert.deepEqual(names(play(steep, steps, { seconds: 60, cost: (work) => 25 * work, waits: false }).moves), ['room 0', 'slow 1']);
  // A fast card waits for the next start before it gets a higher preset.
  const medium = pacer({ steps, rates, step: 2, top });
  assert.deepEqual(play(medium, steps, { seconds: 120, cost: (work) => 4 * work }).moves, []);
  // Slow frames of the first second do not count.
  const first = pacer({ steps, rates, top });
  for (let i = 0; i < 16; ++i) assert.equal(first.frame(60), null);
  assert.deepEqual(play(first, steps, { seconds: 20, cost: (work) => 9 * work }).moves, []);
  // Compiling, a hidden page and two long gaps do not count.
  const busy = pacer({ steps, rates, top });
  for (let i = 0; i < 500; ++i) { assert.equal(busy.frame(200), null); busy.pause(); }
  for (const ms of [5000, 400]) assert.equal(busy.frame(ms), null);
  assert.equal(busy.step, 0);
  const host = readFileSync(join(web, 'host.js'), 'utf8');
  assert.match(host, /if \(preparing\(now\)\) \{[^}]*pace\?\.pause\(\);/, 'frames while programs compile');
  assert.match(host, /const leave = \(\) => \{ last = 0; pace\?\.pause\(\); \};/, 'frames of a hidden page');
});

test('a processor that sets the pace does not make the quality swing', () => {
  // The display shows such frames as a mix of one and two refreshes, whatever the step.
  for (const ms of [22, 24, 30, 40]) {
    const pace = pacer({ steps, rates, top }), { moves } = play(pace, steps, { seconds: 1200, cost: () => ms, waits: false });
    // It does not cost the preset. Two more tries in 20 minutes, because the graphics card can be the limit by then.
    assert.deepEqual(names(moves), Array(3).fill(['slow 1', 'limited 0']).flat(), `${ms} ms`);
    assert(moves[2].at - moves[1].at > 60 && moves[4].at - moves[3].at > 240, JSON.stringify(moves));
    // Where the page knows that the graphics card has time left, there is no other try.
    const known = pacer({ steps, rates, top });
    const changes = [];
    for (let i = 0; i < 60000; ++i) {
      // Now and then a hitch, a hidden page, and then a frame with a long or an unknown time.
      const change = known.frame(i % 2 ? ms * 1.3 : ms * 0.7, i % 9000 === 8001 ? 30 : i % 9000 === 4001 ? 0 : 6);
      if (change) changes.push(change);
      if (i % 9000 === 8000) known.frame(400);
      if (i % 9000 === 4000) known.pause();
    }
    assert.deepEqual(names(changes), ['slow 1', 'limited 0'], `${ms} ms with the time of the graphics card`);
  }
  // A crowd that comes for 20 seconds and leaves for 20. Each try that did not help makes the next one wait longer.
  const pace = pacer({ steps, rates, top }), { moves } = play(pace, steps, { seconds: 1200, cost: (work, time) => (time % 40 > 20 ? 30 : 6 * work) });
  assert(pace.step === 0 && moves.length <= 12 && moves.at(-1).at < 400, JSON.stringify(moves));
});

test('a graphics card that becomes the limit after the processor gets a lower step', () => {
  for (const upscaler of [false, true]) for (const ms of [20, 28, 36]) {
    const pace = upscaler ? upscaled() : pacer({ steps, rates, top, often: 0.05 }), list = upscaler ? merged.map((step) => step.work) : steps;
    play(pace, list, { seconds: 10, cost: () => 33 });
    assert(pace.step === 0 && pace.limited, 'The processor sets the pace at the start');
    play(pace, list, { seconds: 330, cost: (work) => ms * work });
    assert(play(pace, list, { seconds: 60, cost: (work) => ms * work }).fps > 48, `${ms} ms, step ${pace.step}`);
  }
});

test('a few late frames do not change the size of the scene again and again', () => {
  // The graphics card is busy for a while, then the processor. Each try that did not help makes the next one wait longer.
  let seed = 7;
  const random = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  const cost = (work, time) => (time % 40 < 15 ? 17 * work : time % 40 < 25 ? 5 * work : 30) * (0.6 + 0.8 * random());
  const { moves } = play(pacer({ steps, rates, display: 120, top, often: 0.05 }), steps, { seconds: 1200, hz: 120, cost });
  assert(moves.length <= 16, JSON.stringify(moves));
});

// Auto while an upscaler draws. `real` is the time of each row of the table then: the size of the scene does not count.
const merged = autoSteps(table, true), placeOf = (row) => merged.findLastIndex(({ at }) => at <= row);
const real = table.map((_, row) => merged[placeOf(row)].work);
const upscaled = (more) => pacer({ steps: merged.map((step) => step.work), rates: merged.map((step) => step.rate), often: 0.05,
  top: (at) => placeOf(top(merged[at].at)), ...more });

test('with an upscaler Auto goes on to the next preset, because a smaller scene changes nothing', () => {
  assert.deepEqual(autoSteps(table).map(({ at, work, rate }) => [at, work, rate]), table.map((row, at) => [at, row.work, row.rate]), 'All steps without one');
  assert.deepEqual(merged.map(({ at }) => at), [0, 2, 4, 5]);
  assert(merged.every(({ rate }) => rate === 60) && merged.every(({ work }, i) => !i || work < merged[i - 1].work), JSON.stringify(merged));
  const list = merged.map((step) => step.work);
  for (const hz of [60, 75, 120, 144]) for (const ms of [21, 25, 30, 38, 50]) {
    const pace = upscaled({ display: hz }), { moves } = play(pace, list, { seconds: 60, hz, cost: (work) => ms * work });
    assert(pace.step > 0 && moves.length <= 4, `${ms} ms at ${hz} Hz: ${JSON.stringify(moves)}`);
    assert(ms * list[pace.step] <= 1000 / 55, `${ms} ms at ${hz} Hz ends at step ${pace.step}`);
  }
  // The steps of the table would stay at High: a smaller scene does not help, so the processor seems to set the pace.
  const stuck = pacer({ steps, rates, top, often: 0.05 });
  assert.deepEqual(names(play(stuck, real, { seconds: 60, cost: (work) => 30 * work }).moves), ['slow 1', 'limited 0']);
  // Where another preset does not help either, the better one returns and stays.
  for (const ms of [24, 30, 40]) {
    const pace = upscaled(), { moves } = play(pace, list, { seconds: 300, cost: () => ms, waits: false });
    const tries = moves.filter(({ reason }) => reason === 'limited');
    // Two tries in five minutes, because the graphics card can be the limit by the second one.
    assert(pace.step === 0 && moves.at(-1).reason === 'limited' && moves.length <= 8 && tries.length === 2 && tries[0].at < 8, `${ms} ms: ${JSON.stringify(moves)}`);
  }
  // A preset does not come back, so a few heavy seconds do not cost it. A scene that stays heavy does.
  for (const [seconds, step] of [[2, 0], [4, 0], [30, 2]]) {
    const pace = upscaled();
    play(pace, list, { seconds: 90, cost: (work, time) => (time > 30 && time < 30 + seconds ? 30 : 9) * work });
    assert.equal(pace.step, step, `${seconds} s`);
  }
  // A slow game does not wait longer: after five seconds of late frames the preset goes.
  for (const ms of [30, 50, 70, 100]) {
    const { moves } = play(upscaled({ often: 1 }), list, { seconds: 60, cost: (work, time) => (time > 20 ? ms : 9) * work, waits: false });
    assert(moves[0].at < 27, `${ms} ms: ${JSON.stringify(moves)}`);
  }
  // Less than 15% shorter frames are no help, and neither are late frames at a lower preset.
  const near = upscaled({ often: 1 });
  play(near, list, { seconds: 300, cost: (work) => 16 + 6 * work, waits: false });
  assert.equal(near.step, 0);
  const pace = upscaled(), { moves } = play(pace, list, { seconds: 1200, cost: (work, time) => (time % 40 > 20 ? 30 : 6 * work) });
  assert(pace.step === 0 && moves.length <= 8 && moves.at(-1).at < 100, `A crowd that comes and goes: ${JSON.stringify(moves)}`);
});

test('the page shows no size of the scene while an upscaler draws', () => {
  const host = readFileSync(join(web, 'host.js'), 'utf8');
  assert.match(host, /function follow\(\) \{\s*if \(upscaling !== !!runtime\._upscales\(\)\) \{\s*steps = autoSteps\(table, \(upscaling = !upscaling\)\);\s*if \(pace\) automatic\(\);\s*report\(\);/);
  assert.match(host, /const scene = upscaling \? null : table\[step\]\.scene;/);
  assert.equal(qualityLabel({ mode: 'auto', tier: 'medium', width: 3840, height: 2160, scene: null }), 'Automatic: Medium, 3840 × 2160');
  const windows = readFileSync(join(web, '../windows.cpp'), 'utf8');
  assert.match(windows, /const bool sized = [^;]*!host::upscales\(renderer\);/);
  assert.match(windows, /pace->upscaling\(host::upscales\(game->renderer\(\)\)\);/);
});

test('a change of the scene size starts from the last request', () => {
  // viewProfile() still has the earlier one while a browser waits for memory, and a change back would be lost.
  const game = readFileSync(join(web, '../game.hpp'), 'utf8');
  assert.match(game, /inline void resizeScene\([^)]*\) \{\s*auto views = pipeline\.requestedViews\(\);/);
});

test('the page and the Windows player choose the same steps from the same frames', () => {
  const lines = readFileSync(join(import.meta.dirname, 'review/pace.txt'), 'utf8').split('\n').map((line) => line.trim()).filter((line) => line && !line.startsWith('#'));
  let pace, frame, moves, rowOf, runs = 0;
  for (const [word, ...values] of lines.map((line) => line.split(/\s+/))) {
    if (word === 'display') {
      const [display, step] = values.map(Number), upscaler = values[2] === 'upscaling';
      pace = upscaler ? upscaled({ often: 1, display, step: placeOf(step) }) : pacer({ steps, rates, top, display, step });
      rowOf = upscaler ? (at) => merged[at].at : (at) => at;
      [frame, moves] = [0, []];
    } else if (word === 'frames') {
      const [times, ...list] = values.map(Number);
      for (let i = 0; i < times; ++i) for (const ms of list) {
        ++frame;
        const change = pace.frame(ms);
        if (change) moves.push(`${frame}:${rowOf(change.step)}`);
      }
    } else assert.deepEqual(moves, values, `run ${++runs} of pace.txt`);
  }
  assert.equal(runs, 9);
});

test('Auto measures the graphics card before play and starts at the step that fits', async (t) => {
  let clock = 0, frames = 0, drawn = false;
  t.mock.method(performance, 'now', () => clock);
  // cost is the time of the first step. The first frames take longer. The browser reports every end `late` ms later.
  const measured = async (at, cost, highest = 0, late = 0) => {
    clock = frames = 0;
    const device = { queue: { submit: () => {}, onSubmittedWorkDone: async () => {
      clock += late + (drawn ? cost * steps[at] + (frames < 4 ? 30 : 0) : 0);
      drawn = false;
    } } };
    const { step } = await measureStep(device, () => { ++frames; drawn = true; }, steps, at, { rates, top: highest });
    assert(clock < 1000, `${cost} ms: the cover stays for ${clock} ms`);
    return step;
  };
  const medium = stepOf(table, 'medium');
  assert.equal(await measured(medium, 8), 0, 'A fast laptop goes up to High');
  assert.equal(await measured(medium, 8, medium), medium, 'A phone does not');
  assert.equal(await measured(medium, 18), 1);
  assert.equal(await measured(medium, 30), medium);
  // 17 and 20 ms at Medium: a smaller scene is enough.
  for (const cost of [36, 42]) assert.equal(await measured(medium, cost), medium + 1, `${cost * steps[medium]} ms at Medium`);
  assert.equal(table[medium + 1].preset, 'medium');
  assert.equal(await measured(medium, 70), steps.length - 1, 'One change, however slow the card is');
  assert.equal(await measured(0, 8), 0);
  // A browser that reports the end of a frame late does not make the card look slow.
  assert.equal(await measured(medium, 8, 0, 5), 0);
  for (const at of [0, medium]) assert.equal(await measured(at, 8, 0, 100), at, 'Too late to measure, so the first choice stays');
  // On a faster display High has less time, and its smaller scene is enough.
  assert.equal(fittingStep(steps, 0, 7, { rates, display: 120 }), 0);
  assert.equal(fittingStep(steps, 0, 9, { rates, display: 120 }), 1);
  assert.equal(fittingStep(steps, 0, NaN, { rates }), 0, 'Nothing was measured');
});

test('a start that ended the page is not tried again at the same preset', () => {
  for (const [note, limit] of [['high? 500', 'medium'], ['medium? 500', 'low'], ['low? 500', 'low'], ['medium 500', 'medium'], ['low 500', 'low'],
    [null, null], ['', null], ['high?', null], ['ultra? 500', null], ['? 500', null], ['high? today', null]])
    assert.equal(startLimit(note, 500)?.preset ?? null, limit, String(note));
  assert.deepEqual(startLimit('high? 490', 500), { preset: 'medium', failed: 'high', day: 490 });
  assert.deepEqual(startLimit('medium 490', 500), { preset: 'medium', failed: '', day: 490 });
  // The limit ends 30 days after the start that failed. A day in the future comes from a clock that was wrong.
  for (const note of ['high?', 'medium']) assert.deepEqual([529, 530, 499].map((day) => startLimit(`${note} 500`, day)?.preset), ['medium', undefined, undefined]);
  const host = readFileSync(join(web, 'host.js'), 'utf8');
  assert.match(host, /if \(live\) starts\(quality\.tier\);[^}]*_startGame\(/, 'The note is there before the game');
  assert.match(host, /\(played \+= Math\.min\(250, now - last\)\) > 5000\) started\(\);/, 'and goes after five seconds of play');
  assert.match(host, /window\.addEventListener\('pagehide', leaves\);/, 'or when the player leaves');
  assert.match(host, /stored\(NOTE, starting && !document\.hidden \? `\$\{starting\}\? \$\{today\}` :/, 'A hidden page leaves no note for another one');
  assert.match(host, /: ceiling \? `\$\{ceiling\.preset\} \$\{ceiling\.day\}` : ''\)/, 'The limit keeps the day of the start that failed');
  assert.match(host, /ceiling\?\.failed === saved\.tier\) \{[^}]*stored\(SAVED, ''\);/, 'Only the choice that failed is dropped');
  assert.match(host, /if \(dropped\) say\(/, 'and the player reads it');
  assert.match(host, /if \(live\) \{\s*stored\('quality\.slow:' \+ location\.pathname, ''\);/, 'An entry of earlier versions goes');
  assert.match(host, /uncapturederror', \(event\) => fail\([^;]*, AGAIN, true\)/, 'The player reads what to do');
});

test('the rate of the display comes from the callbacks while the page loads', () => {
  const times = (gaps) => gaps.reduce((list, gap) => [...list, list.at(-1) + gap], [100]);
  const busy = (ms, count) => times(Array.from({ length: count }, (_, i) => ms * (i % 3 ? 1 : 1 + (i % 4))));
  assert.equal(refreshRate(busy(1000 / 60, 60)), 60);
  assert.equal(refreshRate(busy(1000 / 120, 60)), 120);
  assert.equal(refreshRate(busy(1000 / 144, 60)), 144);
  assert.equal(refreshRate(busy(1000 / 30, 60)), 30);
  for (const few of [[], [5], times([8, 8, 8])]) assert.equal(refreshRate(few), 60);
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
  // A phone or a tablet starts at Medium at most. See suggest().
  assert.match(readFileSync(join(web, 'host.js'), 'utf8'), /suggest\(\{[^;]*touch: matchMedia\('\(pointer: coarse\)'\)\.matches, limit: ceiling\?\.preset,/);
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
  assert.deepEqual(pickQuality({ stored: 'high', auto: 'low' }), { mode: 'manual', tier: 'high' });
  assert.deepEqual(pickQuality({ query: 'auto', stored: 'high', auto: 'medium' }), { mode: 'auto', tier: 'medium' });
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
  assert.equal(qualityLabel({ mode: 'auto', tier: 'medium', width: 3840, height: 2160, scene: 67 }), 'Automatic: Medium, 3840 × 2160, scene at 67%');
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
  // The engine finds the controls by these names and follows the fingers. See raysynapse/input/web/page.test.mjs.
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
