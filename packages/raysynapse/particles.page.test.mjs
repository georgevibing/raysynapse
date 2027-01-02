// SPDX-License-Identifier: MIT
// Particles, trails and decals with the finished package in real browsers, and a stand-in for the renderer. No GPU needed.
//   make npm
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/particles.page.test.mjs
import assert from 'node:assert/strict';
import { describe, test } from 'node:test';
import { near, pages, skip } from './page.mjs';

const game = `
import { createParticles } from './lib/particles.js';
const vector = (...n) => ({ toArray: () => n });
// What the particles use of a renderer. Every mesh keeps the last corners that it was given.
const stage = () => {
  const models = [];
  return { models, _inside: { textureLimit: 8192 }, camera: { position: vector(0, 1.7, 6), direction: [0, 0, -1], up: vector(0, 1, 0) },
    createMesh(input) { const one = { ...input, loaded: true, materials: ['one'], base: { base: [1, 1, 1, 1] }, material() { return this.base; }, async setTexture(_, image) { this.image = image; }, reshape(positions, more) { this.shown = { positions: positions.slice(), colours: more.colours.slice() }; }, unload() { this.loaded = false; } }; models.push(one); return one; },
    spawn: (model, options) => ({ model, alive: true, ...options }) };
};
const floor = new Float32Array([-9, 0, -9, -9, 0, 9, 9, 0, 9, -9, 0, -9, 9, 0, 9, 9, 0, -9]);
Object.assign(window, { createParticles, stage, floor });
`;

for (const name of skip ? ['no browser'] : ['chromium']) describe(name, { skip }, () => {
  const { logs, run } = skip ? {} : pages(name, game);
  test('snow fills its box, stays out of a shelter and thins out', async () => {
    const got = await run(async () => {
      const renderer = stage(), particles = await createParticles(renderer), out = {};
      const snow = await particles.field({ count: 2000, halfExtent: [4, 2, 4], velocity: [0, -1, 0], size: [0.03, 0.03], anchor: [0, 2, 0], shelters: [{ minimum: [0, 0, -4], maximum: [4, 4, 4] }] });
      particles.update(1 / 60);
      const { positions, colours } = renderer.models[0].shown, seen = [];
      for (let i = 0; i < snow.drawn * 4; ++i) if (colours[i * 4 + 3] > 0) seen.push([positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2]]);
      out.drawn = snow.drawn, out.box = [Math.min(...seen.map((p) => p[0])), Math.max(...seen.map((p) => p[0])), Math.min(...seen.map((p) => p[1])), Math.max(...seen.map((p) => p[1]))];
      snow.settings.density = 0.1, particles.update(1 / 60), out.less = snow.drawn;
      snow.visible = false, particles.update(1 / 60), out.shown = snow.visible, snow.remove(), out.left = [snow.alive, particles.all.length, renderer.models[0].loaded];
      return out;
    });
    assert.ok(got.drawn > 700 && got.drawn < 1300, `half of 2000 stay dry: ${got.drawn}`);
    assert.ok(got.box[0] > -4.2 && got.box[1] < 0.2 && got.box[2] > -0.2 && got.box[3] < 4.2, String(got.box));
    assert.ok(got.less > 40 && got.less < got.drawn / 5, String(got.less));
    assert.deepEqual([got.shown, got.left], [false, [false, 0, false]]);
    assert.deepEqual(logs, []);
  });
  test('sparks bounce, tell of it and leave others', async () => {
    const got = await run(async () => {
      const particles = await createParticles(stage()), effect = await particles.effect({ particle: { velocityMin: [-1, 1, -1], velocityMax: [1, 2, 1], acceleration: [0, -9.8, 0], minLifetime: 1.5, maxLifetime: 2, radius: 0.02 }, particlesPerSecond: 100, triangles: 2, events: 256,
        chain: [{ trigger: 'impact', minImpactSpeed: 1, count: 2, particle: { velocityMin: [0, 0.2, 0], velocityMax: [0, 0.4, 0], minLifetime: 0.2, maxLifetime: 0.3, radius: 0.01 } }] });
      effect.collide(floor, { restitution: 0.5 });
      const welder = effect.play([0, 1, 0], { seed: 3 }), out = { hits: 0, live: 0 };
      for (let i = 0; i < 90; ++i) { particles.update(1 / 60); for (const one of effect.events) if (one.trigger === 'impact') ++out.hits, out.first ??= { ...one, emitter: one.emitter === welder }; out.live = Math.max(out.live, effect.stats.live); }
      out.drawn = effect.drawn, welder.stop();
      for (let i = 0; i < 150; ++i) particles.update(1 / 60);
      out.after = [welder.alive, effect.stats.live, effect.burst([0, 1, 0], 50), effect.stats.live];
      return out;
    });
    assert.ok(got.hits > 50 && got.live > 90 && got.drawn > 90, JSON.stringify(got));
    assert.equal(got.first.emitter, true), near(got.first.position[1], 0, 0.05, 'On the floor'), near(got.first.normal[1], 1, 1e-3);
    assert.deepEqual(got.after, [false, 0, 50, 50]);
  });
  test('a flame lights, a trail follows, a decal lies on the floor and time stops', async () => {
    const got = await run(async () => {
      const renderer = stage(), particles = await createParticles(renderer), out = {};
      const fire = await particles.plume({ count: 100, origin: [1, 0, 0], radius: 0.1, brightness: 3, keys: [{ at: 0, color: [1, 0.5, 0.1, 1], size: 0.2 }, { at: 1, color: [0, 0, 0, 0], size: 0.1 }] }), trail = await particles.trail({ lifetime: 1 });
      for (let i = 0; i < 30; ++i) trail.push([i / 10, 1, 0], { width: 0.1 }), particles.update(1 / 60);
      out.fire = [fire.drawn, fire.brightness, fire.glow], out.trail = [trail.drawn, trail.length];
      const time = particles.time; particles.paused = true, particles.update(1), out.paused = particles.time === time;
      const mark = particles.decal(floor, { position: [2, 0, 2], normal: [0, 1, 0], size: [1, 1, 0.5] });
      out.mark = [mark.indices.length, Math.min(...mark.positions.filter((_, i) => i % 3 === 0)), Math.max(...mark.positions.filter((_, i) => i % 3 === 0))], out.none = particles.decal(floor, { position: [0, 5, 0], normal: [0, 1, 0] });
      particles.clear(), out.left = particles.all.length;
      return out;
    });
    assert.deepEqual([got.fire[0], got.fire[1]], [100, 3]), near(got.fire[2].position[0], 1, 0.2), assert.ok(got.fire[2].intensity > 0 && got.fire[2].intensity <= 1);
    assert.ok(got.trail[0] > 20 && got.trail[1] > 20, String(got.trail));
    assert.ok(got.mark[0] >= 6), near(got.mark[1], 1.5, 0.02), near(got.mark[2], 2.5, 0.02);
    assert.deepEqual([got.paused, got.none, got.left], [true, null, 0]);
  });
  test('mistakes name what is wrong', async () => {
    const got = await run(async () => {
      const particles = await createParticles(stage()), effect = await particles.effect({}), out = [];
      for (const call of [() => particles.field({ count: 10, densty: 1 }), () => particles.field({}), () => particles.effect({ curve: [{ time: 2 }] }), () => effect.collide(new Float32Array(18)), () => particles.trail({ capacity: 1 }), () => createParticles({}), () => effect.play([]), () => particles.update(-1)]) out.push(await refusal(call));
      return out;
    });
    for (const [i, part] of ['densty', 'capacity of a field', '', 'room for 0', 'capacity of a trail', 'the renderer', '', 'update'].entries()) assert.match(got[i], new RegExp(`: .*${part}`), `${i}: ${got[i]}`);
  });
});
