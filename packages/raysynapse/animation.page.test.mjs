// SPDX-License-Identifier: MIT
// The animation graph with the finished package in real browsers. No GPU needed.
//   make npm
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/animation.page.test.mjs
import assert from 'node:assert/strict';
import { describe, test } from 'node:test';
import { near, pages, skip } from './page.mjs';

const game = `
import * as animation from './lib/animation.js';
// The joints and clips of a model as model.skeleton() gives them: words and numbers, then a sum of the bytes. See native/skeleton.hpp.
const skeleton = (bones, clips) => {
  const bytes = [], raw = (array) => bytes.push(...new Uint8Array(array.buffer)), u = (...n) => raw(Uint32Array.from(n)), f = (...n) => raw(Float32Array.from(n)), words = (text) => { u(text.length); for (const one of text) bytes.push(one.charCodeAt(0)); };
  u(bones.length); for (const { name, parent, at } of bones) words(name), raw(Int32Array.of(parent)), f(...at, 0, 0, 0, 1, 1, 1, 1);
  u(0), u(clips.length); for (const { name, seconds, tracks } of clips) { words(name), f(seconds), u(tracks.length); for (const { channel, bone, times, values } of tracks) u(channel, bone, 1), u(times.length), f(...times), u(values.length), f(...values.flat()); }
  u(0);
  let sum = 14695981039346656037n; for (const byte of bytes) sum = ((sum ^ BigInt(byte)) * 1099511628211n) & 0xffffffffffffffffn;
  for (let i = 0n; i < 64n; i += 8n) bytes.push(Number((sum >> i) & 255n));
  return Uint8Array.from(bytes);
};
// An arm of two metres that stands up, and two clips of a second: one keeps the root at 0 and one carries it 2 metres.
const bones = [{ name: 'Root', parent: -1, at: [0, 0, 0] }, { name: 'Upper', parent: 0, at: [0, 1, 0] }, { name: 'Lower', parent: 1, at: [0, 1, 0] }, { name: 'Hand', parent: 2, at: [0, 1, 0] }];
const clip = (name, to) => ({ name, seconds: 1, tracks: [{ channel: 0, bone: 0, times: [0, 1], values: [[0, 0, 0, 0], [0, 0, to, 0]] }] });
const robot = { name: 'robot', skeleton: () => skeleton(bones, [clip('Idle', 0), clip('Walk', 2), clip('Jump', 0)]) };
const body = { name: 'body', states: [{ name: 'move', x: 'speed', samples: [{ clip: 'Idle', at: 0 }, { clip: 'Walk', at: 2 }] }, { name: 'jump', clip: 'Jump', loop: false }], transitions: [{ to: 'jump', when: [{ parameter: 'jump' }], seconds: 0.1 }, { from: 'jump', to: 'move', exitTime: 0.8, seconds: 0.1 }] };
const moves = { parameters: [{ name: 'speed' }, { name: 'jump', kind: 'trigger' }], layers: [body], markers: [{ clip: 'Walk', time: 0.5, name: 'step' }], limbs: [{ name: 'arm', upper: 'Upper', middle: 'Lower', end: 'Hand' }] };
Object.assign(window, { animation, createGraph: animation.createGraph, robot, moves });
`;

for (const name of skip ? ['no browser'] : ['chromium']) describe(name, { skip }, () => {
  const { logs, run } = skip ? {} : pages(name, game);
  test('it blends by a number, tells of steps and jumps when asked', async () => {
    const got = await run(async () => {
      const graph = await createGraph(robot, moves), hero = graph.animator(), out = { layers: graph.layers, half: graph.weights('move', 1), far: graph.weights('move', 9), steps: [] };
      hero.set('speed', 2);
      for (let i = 0; i < 30; ++i) hero.update(1 / 60), out.steps.push(...hero.events);
      out.at = hero.joints.slice(0, 3), out.phase = hero.phase(), out.size = hero.joints.length, out.speed = hero.get('speed');
      for (let i = 0; i < 15; ++i) hero.update(1 / 60), out.steps.push(...hero.events);
      hero.trigger('jump').update(1 / 60), out.jumps = [hero.state(), hero.transitioning()];
      for (let i = 0; i < 70; ++i) hero.update(1 / 60);
      out.back = hero.state();
      let given = null;
      hero.apply({ pose: (joints, weights) => { given = [joints.length, weights ?? null]; } }), out.given = given;
      out.long = [hero.update(20).events.length, hero.droppedEvents];
      return out;
    });
    assert.deepEqual([got.layers, got.half, got.far], [['body'], [0.5, 0.5], [0, 1]]);
    near(got.at[2], 1, 0.05, 'Half a second of a walk of 2 metres a second');
    near(got.phase, 0.5, 0.05), assert.equal(got.size, 40), assert.equal(got.speed, 2);
    assert.deepEqual(got.steps.map(({ name, layer, state, clip }) => [name, layer, state, clip]), [['step', 'body', 'move', 'Walk']]);
    assert.deepEqual([got.jumps, got.back, got.given], [['jump', true], 'move', [40, null]]);
    assert.ok(got.long[1] > 0 && got.long[0] + got.long[1] === 20, `20 loops in one update: ${got.long}`);
    assert.deepEqual(logs, []);
  });
  test('an arm reaches, and a new graph goes on where the old one was', async () => {
    const got = await run(async () => {
      const graph = await createGraph(robot, moves), hero = graph.animator(), turned = () => { // Where the hand is: up the chain, joint by joint.
        const n = hero.joints; let at = [0, 0, 0];
        for (let bone = 3; bone >= 0; --bone) { const [x, y, z, a, b, c, d] = n.slice(bone * 10), [px, py, pz] = at, t = [2 * (b * pz - c * py), 2 * (c * px - a * pz), 2 * (a * py - b * px)]; at = [x + px + d * t[0] + b * t[2] - c * t[1], y + py + d * t[1] + c * t[0] - a * t[2], z + pz + d * t[2] + a * t[1] - b * t[0]]; }
        return at;
      };
      hero.update(0), hero.solve();
      const up = turned();
      hero.reach('arm', [1.2, 1.5, 0], [0, 1.5, 2]).update(1 / 60).solve();
      const reached = turned(), local = animation.toLocal({ position: [5, 0, 0], rotation: [0, 0, 0, 1], scale: 2 }, [7, 2, 0]);
      hero.set('speed', 1.5), hero.bind(await createGraph(robot, { ...moves, layers: [{ name: 'body', states: [body(), { name: 'rest', clip: 'Idle' }] }] }), 0.1).update(1 / 60);
      return { up, reached, local, kept: hero.get('speed'), state: hero.state() };
      function body() { return moves.layers[0].states[0]; }
    });
    [0, 3, 0].forEach((n, i) => near(got.up[i], n, 1e-4, 'At rest')), [1.2, 1.5, 0].forEach((n, i) => near(got.reached[i], n, 1e-3, 'Reached'));
    assert.deepEqual([got.local, got.kept, got.state], [[1, 1, 0], 1.5, 'move']);
  });
  test('mistakes name what is wrong', async () => {
    const got = await run(async () => {
      const graph = await createGraph(robot, moves), hero = graph.animator(), state = (more) => createGraph(robot, { layers: [{ name: 'a', states: [{ name: 'x', clip: 'Idle', ...more }] }] });
      return [await refusal(() => state({ clip: 'Idel' })), await refusal(() => state({ lop: true })), await refusal(() => createGraph(robot, {})), await refusal(() => hero.set('sped', 1)), await refusal(() => hero.reach('arm', [0, 0, 0], [0, 0, 1], 2)), await refusal(() => hero.update(-1)), await refusal(() => createGraph({ name: 'box', skeleton: () => new Uint8Array(4) }, moves)), await refusal(() => hero.bind({}))];
    });
    for (const [i, part] of ['Idel', 'lop', 'at least one layer', 'sped', 'weight from 0 to 1', 'seconds from 0', '', 'same model'].entries()) assert.match(got[i], new RegExp(`: .*${part}`), `${i}: ${got[i]}`);
  });
});
