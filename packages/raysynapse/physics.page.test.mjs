// SPDX-License-Identifier: MIT
// Physics with the finished package in real browsers. No GPU needed.
//   make npm
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/physics.page.test.mjs
// RAYSYNAPSE_PHYSICS_BROWSERS names others than chromium, such as chromium,firefox.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, beforeEach, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, RAYSYNAPSE_PACKAGE, RAYSYNAPSE_PHYSICS_BROWSERS = 'chromium' } = process.env;
const skip = !PLAYWRIGHT_PATH || !RAYSYNAPSE_PACKAGE ? 'Set PLAYWRIGHT_PATH and RAYSYNAPSE_PACKAGE' : false;
const types = { '.js': 'text/javascript', '.wasm': 'application/wasm' };
// What docs/typescript.md tells a strict page to allow.
const policy = "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; style-src 'unsafe-inline'";
const page = '<!doctype html><title>Physics</title><script type="module" src="game.js"></script>';
const game = `
import * as physics from './lib/physics.js';
const { createWorld } = physics;
// Ground of 40 by 40 metres whose top is at 0.
const yard = async (options) => {
  const world = await createWorld(options);
  return { world, ground: world.add({ box: [40, 1, 40] }, { motion: 'still', position: [0, -0.5, 0] }) };
};
const run = (world, seconds, each) => { for (let i = 0; i < Math.round(seconds * 60); ++i) world.update(1 / 60, each); };
// An object of the scene as Props and Shards use one.
const thing = (triangles, place = {}) => ({ model: { triangles: () => triangles }, position: [0, 0, 0], rotation: [0, 0, 0, 1], scale: 1, visible: true, alive: true, jumps: 0, teleport() { ++this.jumps; }, remove() { this.alive = false; }, ...place });
const cube = (h = 0.5) => { // Twelve triangles of a cube, three numbers a corner.
  const p = [], corner = (i) => [i & 1 ? h : -h, i & 2 ? h : -h, i & 4 ? h : -h];
  for (const [a, b, c, d] of [[0, 2, 3, 1], [4, 5, 7, 6], [0, 1, 5, 4], [2, 6, 7, 3], [0, 4, 6, 2], [1, 3, 7, 5]]) for (const i of [a, b, c, a, c, d]) p.push(...corner(i));
  return Float32Array.from(p);
};
Object.assign(window, { physics, createWorld, yard, run, thing, cube, refusal: async (call) => { try { await call(); } catch (error) { return error.code + ': ' + error.message; } return ''; } });
window.ready = true;
`;
const worker = `
import { createWorld } from './lib/physics.js';
const world = await createWorld();
const ball = world.add({ ball: 0.5 }, { position: [0, 10, 0] });
for (let i = 0; i < 60; ++i) world.update(1 / 60);
postMessage(ball.position[1]);
`;
const near = (got, want, by, what = '') => assert.ok(Math.abs(got - want) <= by, `${what} ${got} is not ${want} within ${by}`);

for (const name of skip ? ['no browser'] : RAYSYNAPSE_PHYSICS_BROWSERS.split(',')) describe(name, { skip }, () => {
  let server, browser, tab;
  const logs = [], run = (code, value) => tab.evaluate(code, value);
  before(async () => {
    server = createServer((request, response) => {
      const path = new URL(request.url, 'http://x').pathname.slice(1), own = { 'game.js': game, 'worker.js': worker }[path];
      if (path === '') return response.writeHead(200, { 'content-type': 'text/html', 'content-security-policy': policy }).end(page);
      if (own) return response.writeHead(200, { 'content-type': 'text/javascript' }).end(own);
      const file = join(resolve(RAYSYNAPSE_PACKAGE), 'dist', path.replace(/^lib\//, ''));
      if (!path.startsWith('lib/') || !existsSync(file)) return response.writeHead(path === 'favicon.ico' ? 204 : 404).end();
      response.writeHead(200, { 'content-type': types[extname(file)] }).end(readFileSync(file));
    });
    await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
    const playwright = await import(pathToFileURL(join(PLAYWRIGHT_PATH, 'index.mjs')).href);
    browser = await playwright[name].launch({ headless: true, ...(name === 'chromium' && { channel: 'chromium' }) });
  });
  after(async () => { await browser?.close(); server?.close(); });
  beforeEach(async () => {
    await tab?.close();
    logs.length = 0;
    tab = await browser.newPage();
    tab.setDefaultTimeout(20000);
    tab.on('console', (message) => logs.push(message.text()));
    tab.on('pageerror', (error) => logs.push('page error: ' + error.message));
    await tab.goto(`http://127.0.0.1:${server.address().port}/`);
    await tab.waitForFunction(() => window.ready).catch(() => assert.fail(logs.join('\n')));
  });

  test('a crate falls, lands, tells of it and rests', async () => {
    const got = await run(async () => {
      const { world, ground } = await yard({ materials: [{ name: 'wood', density: 600, friction: 0.5 }, { name: 'steel', density: 7800 }] });
      const crate = world.add({ box: [1, 1, 1], material: 'wood' }, { position: { x: 0, y: 3, z: 0 }, tag: 7 }), started = { mass: crate.mass, motion: crate.motion, tag: crate.tag, awake: crate.awake };
      const landed = [], keys = new Set();
      let moved = 0;
      for (let i = 0; i < 180; ++i) {
        world.update(1 / 60);
        for (const one of world.moved) moved += one.body === crate && one.position.length === 3 && one.rotation.length === 4 ? 1 : 0;
        for (const contact of world.contacts) if (contact.type === 'began') landed.push({ ...contact, a: contact.a === crate || contact.a === ground, b: contact.b === crate || contact.b === ground }), keys.add(contact.a.key).add(contact.b.key);
      }
      return { started, landed, moved, end: crate.position, still: crate.awake, centre: crate.centre, stats: world.stats, tick: world.tick, steps: world.steps, bodies: world.bodies.length, same: world.bodies.includes(crate) && world.body(crate.key) === crate, touching: crate.touching().map((b) => b === ground), ground: ground.mass, problems: world.problems };
    });
    assert.deepEqual([got.started.motion, got.started.tag, got.started.awake, got.ground], ['moving', 7, true, 0]);
    near(got.started.mass, 600, 1, 'the mass');
    assert.equal(got.landed.length, 1);
    const [hit] = got.landed;
    assert.ok(hit.a && hit.b && [hit.tagA, hit.tagB].includes(7) && [hit.materialA, hit.materialB].sort().join() === 'default,wood');
    near(hit.speed, 7, 0.4, 'the speed');
    assert.ok(hit.impulse > 1000 && Math.abs(hit.normal[1]) > 0.99, JSON.stringify(hit));
    near(got.end[1], 0.5, 0.02), near(got.centre[1], 0.5, 0.02);
    assert.ok(!got.still && got.moved > 40 && got.moved < 170, `${got.moved} moves`);
    assert.ok(got.stats.bodies === 2 && got.stats.awake === 0 && got.steps >= 179 && got.bodies === 2 && got.same);
    assert.deepEqual([got.touching, got.problems], [[true], []]);
    near(got.tick, 1 / 60, 1e-6);
  });

  test('every shape', async () => {
    const got = await run(async () => {
      const { world } = await yard({ materials: [{ name: 'wood', density: 600 }, { name: 'steel', density: 7800 }] });
      const volume = (shape) => { const made = world.shape(shape); return [made.volume, made.solid, made.triangles, ...made.minimum, ...made.maximum]; };
      const hill = Float32Array.from({ length: 25 }, (_, i) => (i === 12 ? 2 : 0));
      const flat = [-5, 0, -5, -5, 0, 5, 5, 0, 5, -5, 0, -5, 5, 0, 5, 5, 0, -5];
      const table = world.shape({ parts: [{ box: [2, 0.1, 1], position: [0, 1, 0] }, { height: 1, radius: 0.05, position: [0.9, 0.5, 0] }, { height: 1, radius: 0.05, position: [-0.9, 0.5, 0] }] });
      const out = {
        box: volume({ box: [2, 3, 4] }), ball: volume({ ball: 1 }), capsule: volume({ capsule: { height: 2, radius: 0.5 } }), cylinder: volume({ height: 2, radius: 1 }), hull: volume({ hull: cube() }), sheet: volume({ hull: flat }),
        mesh: volume({ mesh: flat }), indexed: volume({ mesh: [-5, 0, -5, -5, 0, 5, 5, 0, 5, 5, 0, -5], indices: [0, 1, 2, 0, 2, 3], materials: ['wood', 'steel'], of: [0, 1] }), heights: volume({ heights: hill, columns: 5, rows: 5, spacing: 2 }),
        table: [table.volume, table.maximum[1]], scaled: world.shape({ shape: table, scale: 2 }).maximum[1], twice: table.scaled([2, 2, 2]).maximum[1], moved: table.moved({ position: [0, 5, 0] }).minimum[1], turned: volume({ box: [2, 1, 1], rotation: [0, 0, Math.SQRT1_2, Math.SQRT1_2] }).slice(3),
      };
      // The material of the triangle that a ray meets, and the part of a table.
      const floor = world.add({ mesh: [-5, 0, -5, -5, 0, 5, 5, 0, 5, 5, 0, -5], indices: [0, 1, 2, 0, 2, 3], materials: ['wood', 'steel'], of: [0, 1] }, { motion: 'still', position: [0, 10, 0] });
      out.materials = [[-4, 3], [4, -3]].map(([x, z]) => world.ray([x, 12, z], [0, -4, 0]).material);
      const desk = world.add(table, { motion: 'still', position: [0, 20, 0] });
      out.part = [world.ray([0, 25, 0], [0, -10, 0]).part, world.ray([3, 20.5, 0], [-5, 0, 0]).part, desk.shape.volume, floor.shape.solid];
      const hammer = world.add({ box: [0.1, 1, 0.1], balance: [0, 0.4, 0] }, { position: [0, 30, 0] });
      out.balance = hammer.centre[1];
      table.dispose(), table.dispose();
      out.disposed = [desk.alive, await refusal(() => table.volume)];
      return out;
    });
    near(got.box[0], 24, 0.1), assert.deepEqual(got.box.slice(1, 3), [true, 0]);
    near(got.ball[0], 4.19, 0.01), near(got.capsule[0], Math.PI * 0.25 + (4 / 3) * Math.PI * 0.125, 0.01), near(got.cylinder[0], 2 * Math.PI, 0.05), near(got.hull[0], 1, 0.05);
    near(got.capsule[7], 1, 1e-3, 'the top of a capsule'), assert.ok(got.sheet[1] && got.sheet[0] > 0);
    assert.deepEqual([got.mesh[1], got.mesh[2], got.indexed[2]], [false, 2, 2]);
    assert.ok(!got.heights[1] && got.heights[2] >= 32 && Math.abs(got.heights[7] - 2) < 0.01 && got.heights[6] >= 8, JSON.stringify(got.heights));
    near(got.table[1], 1.05, 1e-3), near(got.scaled, 2.1, 1e-3), near(got.twice, 2.1, 1e-3), near(got.moved, 5, 0.01), near(got.turned[4], 1, 0.01, 'a box on its end');
    assert.deepEqual(got.materials, ['wood', 'steel']);
    assert.deepEqual([got.part[0], got.part[1], got.part[3]], [0, 1, false]);
    near(got.balance, 30.4, 0.01);
    assert.equal(got.disposed[0], true);
    assert.match(got.disposed[1], /^disposed: .*world\.shape/);
  });

  test('bodies are pushed, placed, driven and changed', async () => {
    const got = await run(async () => {
      const { world, ground } = await yard({ materials: [{ name: 'ice', friction: 0 }], layers: [{ name: 'ghost', ignores: ['default'] }] }), out = {};
      const ball = world.add({ ball: 0.5 }, { position: [0, 0.5, 0], mass: 10 });
      out.push = [ball.push([20, 0, 0]), ball.velocity], ball.velocity = [0, 0, 0], ball.spin = { x: 0, y: 3, z: 0 }, out.spin = ball.spin, out.at = ball.velocityAt([0.5, 0.5, 0]);
      ball.place({ position: [5, 4, 0] }), out.placed = ball.position, world.update(1 / 60), out.jump = world.moved.find((one) => one.body === ball).placed;
      ball.gravity(0), ball.velocity = [0, 0, 0], ball.spin = [0, 0, 0], ball.place({ position: [5, 4, 0] }), run(world, 0.5, () => ball.force([10, 0, 0])), out.force = [ball.velocity[0], ball.position[1]];
      const lift = world.add({ box: [2, 0.2, 2] }, { motion: 'driven', position: [-5, 1, 0] }), rider = world.add({ box: [0.5, 0.5, 0.5] }, { position: [-5, 1.36, 0] });
      let height = 1;
      run(world, 1, (tick) => lift.drive({ position: [-5, (height += tick), 0] })), out.lift = [lift.exact.position[1], rider.position[1], lift.motion];
      const ghost = world.add({ ball: 0.3 }, { position: [8, 1, 8], layer: 'ghost' });
      run(world, 1), out.ghost = ghost.position[1] < -1;
      const belt = world.add({ box: [4, 0.2, 1] }, { motion: 'still', position: [0, 0.1, -6], belt: [1, 0, 0] }), parcel = world.add({ box: [0.4, 0.4, 0.4] }, { position: [-1.5, 0.4, -6] });
      run(world, 2), out.belt = parcel.position[0] > 0, belt.belt([0, 0, 0]);
      const fixed = world.add({ box: [1, 1, 1] }, { position: [0, 5, 6], motion: 'still' });
      fixed.motion = 'moving', out.motion = [fixed.motion, fixed.mass], run(world, 0.5), out.fell = fixed.position[1] < 4.5;
      fixed.shape = { box: [2, 2, 2] }, out.reshaped = fixed.shape.volume, fixed.material('ice'), fixed.layer('ghost');
      out.gravity = [world.gravity[1], (world.gravity = [0, -1, 0], world.gravity[1])];
      out.gone = [ball.remove(), ball.alive, ball.remove(), ball.push([1, 0, 0]), ball.position, ball.mass, ball.shape, ball.touching()];
      out.removed = world.removeAll([lift, rider, ball]), out.left = world.bodies.includes(ground);
      const many = world.addAll(Array.from({ length: 300 }, (_, i) => ({ shape: { ball: 0.1 }, position: [i % 20, 10 + Math.floor(i / 20), 0], tag: i })));
      out.many = [many.length, many[299].tag, many[299].position];
      world.shift([-10, 0, 0]), out.shift = [many[0].position[0], world.origin[0]];
      return out;
    });
    assert.deepEqual([got.push, got.spin, got.placed, got.jump], [[true, [2, 0, 0]], [0, 3, 0], [5, 4, 0], true]);
    near(got.at[2], -1.5, 1e-3), near(got.force[0], 0.5, 0.03), near(got.force[1], 4, 1e-3);
    near(got.lift[0], 2, 0.02), near(got.lift[1], 2.35, 0.04), assert.equal(got.lift[2], 'driven');
    assert.ok(got.ghost && got.belt && got.fell && got.left, JSON.stringify(got));
    assert.equal(got.motion[0], 'moving'), near(got.motion[1], 1000, 1), near(got.reshaped, 8, 0.05);
    near(got.gravity[0], -9.81, 1e-4), assert.equal(got.gravity[1], -1);
    assert.deepEqual(got.gone, [true, false, false, false, [0, 0, 0], 0, null, []]);
    assert.equal(got.removed, 2);
    assert.deepEqual(got.many, [300, 299, [19, 24, 0]]);
    assert.deepEqual(got.shift, [-10, -10]);
  });

  test('questions', async () => {
    const got = await run(async () => {
      const { world, ground } = await yard({ layers: [{ name: 'people' }] }), out = {};
      const wall = world.add({ box: [0.2, 4, 4] }, { motion: 'still', position: [3, 2, 0], tag: 3 }), who = world.add({ capsule: { height: 1.8, radius: 0.3 } }, { motion: 'driven', position: [1.5, 0.95, 0], layer: 'people' });
      const zone = world.add({ box: [2, 2, 2] }, { motion: 'still', trigger: true, position: [-3, 1, 0] });
      world.update(1 / 60);
      const name = (body) => (body === wall ? 'wall' : body === who ? 'who' : body === ground ? 'ground' : body === zone ? 'zone' : '?'), hit = (h) => h && { ...h, body: name(h.body) };
      out.ray = hit(world.ray([0, 1, 0], [10, 0, 0])), out.ignored = hit(world.ray([0, 1, 0], [10, 0, 0], { ignore: who })), out.layer = hit(world.ray([0, 1, 0], [10, 0, 0], { layers: ['default'] })), out.none = world.ray([0, 1, 0], [-10, 0, 0]);
      out.trigger = hit(world.ray([0, 1, 0], [-10, 0, 0], { triggers: true })).body, out.through = world.through([0, 1, 0], [10, 0, 0]).map((h) => name(h.body));
      out.sweep = hit(world.sweep({ ball: 0.5 }, { position: [0, 3, 0] }, [10, 0, 0])), out.overlap = world.overlap({ ball: 1 }, { position: [1.5, 1, 0] }).map(name).sort();
      const visits = [], crate = world.add({ box: [0.5, 0.5, 0.5] }, { position: [-3, 4, 0] });
      for (let i = 0; i < 90; ++i) { world.update(1 / 60); for (const v of world.visits) visits.push([v.trigger === zone, v.body === crate, v.entered]); }
      out.inside = zone.inside().includes(crate), crate.remove(), world.update(1 / 60);
      for (const v of world.visits) visits.push([v.trigger === zone, v.body === crate, v.entered]);
      out.visits = visits;
      out.blast = [world.blast([-3, 0.5, 3], 4, 200), (() => { const near = world.add({ box: [0.5, 0.5, 0.5] }, { position: [-3, 0.25, 4] }); return [world.blast([-3, 0.2, 3], 4, 200), near.velocity[2] > 0.1]; })()];
      return out;
    });
    assert.equal(got.ray.body, 'who'), near(got.ray.distance, 1.2, 0.01), near(got.ray.normal[0], -1, 1e-3);
    assert.deepEqual([got.ignored.body, got.ignored.tag, got.layer.body, got.none, got.trigger, got.through], ['wall', 3, 'wall', null, 'zone', ['who', 'wall']]);
    near(got.sweep.distance, 2.4, 0.02), assert.equal(got.sweep.body, 'wall');
    assert.ok(got.overlap.includes('who') && got.overlap.includes('ground') && !got.overlap.includes('wall'));
    assert.deepEqual(got.visits, [[true, true, true], [true, true, false]]);
    assert.ok(got.inside && got.blast[1][0] === 1 && got.blast[1][1], JSON.stringify(got.blast));
  });

  test('joints hold, turn, break and tell', async () => {
    const got = await run(async () => {
      const { world } = await yard(), out = {};
      const post = world.add({ box: [0.1, 2, 0.1] }, { motion: 'still', position: [0, 1, 0] }), door = world.add({ box: [1, 2, 0.05] }, { position: [0.56, 1.05, 0], mass: 20 });
      const hinge = world.join(post, door, 'hinge', { at: [0.05, 1, 0], lowest: -1.5, highest: 1.5, friction: 0.1 }, { tag: 4 });
      out.start = [hinge.alive, hinge.tag, hinge.value], hinge.motor(1, 50), run(world, 1), out.turned = hinge.value;
      hinge.motor(0, 0), hinge.aim(-0.5, 200, { speed: 3 }), run(world, 2), out.aimed = hinge.value;
      const lamp = world.add({ ball: 0.2 }, { position: [5, 3, 0], mass: 2 }), rope = world.join(lamp, null, 'rope', { a: [5, 3, 0], b: [5, 5, 0] });
      run(world, 1), out.hangs = lamp.position[1];
      const weak = world.join(world.add({ box: [0.5, 0.5, 0.5] }, { position: [9, 5, 0], mass: 50 }), null, 'weld', {}, { force: 100 }), broken = [];
      for (let i = 0; i < 30; ++i) { world.update(1 / 60); broken.push(...world.broken.map((one) => one === weak)); }
      out.broken = [broken, weak.alive], out.cut = [rope.remove(), rope.alive];
      run(world, 1), out.fell = lamp.position[1] < 1;
      const arm = world.add({ capsule: { height: 0.6, radius: 0.08 } }, { position: [-5, 3, 0], mass: 3 }), limb = world.join(post, arm, 'limb', { at: [-5, 3.3, 0], swing: 0.5, twist: 0.2 });
      out.limb = limb.aim([0, 0, Math.sin(0.1), Math.cos(0.1)], 100), out.slider = world.join(post, world.add({ ball: 0.1 }, { position: [0, 4, 3] }), 'slider', { axis: [0, 0, 1], lowest: 0, highest: 1 }).value, out.pin = world.join(arm, null, 'pin', { at: [-5, 3, 0] }).alive;
      lamp.remove(), out.none = world.join(lamp, null, 'weld');
      return out;
    });
    assert.deepEqual(got.start, [true, 4, 0]);
    near(got.turned, 1, 0.15), near(got.aimed, -0.5, 0.1), near(got.hangs, 3, 0.05);
    assert.deepEqual([got.broken, got.cut, got.fell, got.limb, got.slider, got.pin, got.none], [[[true], false], [true, false], true, true, 0, true, null]);
  });

  test('a character walks, climbs stairs, jumps and rides', async () => {
    const got = await run(async () => {
      const { world } = await yard({ materials: [{ name: 'stone' }], layers: [{ name: 'people' }] }), out = {};
      for (let i = 0; i < 4; ++i) world.add({ box: [0.4, 0.2 * (i + 1), 3], material: 'stone' }, { motion: 'still', position: [2.2 + 0.4 * i, 0.1 * (i + 1), 0] });
      const hero = world.character({ position: [-1, 0, 0], layer: 'people' });
      hero.move([2, 0, 0]), run(world, 0.5), out.walks = [hero.grounded, hero.walking[0], hero.position[0], hero.ground.material, hero.body.tag];
      run(world, 1.7), out.up = [hero.position[1], hero.ground?.material];
      hero.move([0, 0, 0]), hero.place([0, 0, 0]), run(world, 0.3), hero.jump(1);
      let top = 0, jumped = 0, landed = 0;
      for (let i = 0; i < 90; ++i) { world.update(1 / 60); top = Math.max(top, hero.position[1]); jumped += hero.jumped ? 1 : 0; landed = Math.max(landed, hero.landed); }
      out.jump = [top, jumped, landed];
      hero.crouch(true), run(world, 0.5), out.crouch = [hero.crouched, hero.height], hero.crouch(false), hero.change({ gravity: 1.2 }), run(world, 0.5), out.stands = hero.height;
      hero.fly(true), hero.move([0, 1, 0]), run(world, 1), out.flies = [hero.position[1] > 0.7, hero.ground, hero.airborne > 0.5];
      hero.dispose(), out.over = [world.overlap({ ball: 3 }, { position: [0, 4, 0] }).length, await refusal(() => hero.jump())];
      return out;
    });
    assert.deepEqual([got.walks[0], got.walks[3], got.walks[4]], [true, 'default', 0]);
    near(got.walks[1], 2, 0.1), assert.ok(got.walks[2] > -0.4);
    assert.ok(got.up[0] > 0.5 && got.up[1] === 'stone', JSON.stringify(got.up));
    near(got.jump[0], 1, 0.08, 'the jump'), assert.equal(got.jump[1], 1), assert.ok(got.jump[2] > 3);
    assert.ok(got.crouch[0] && got.crouch[1] < got.stands - 0.2);
    assert.deepEqual(got.flies, [true, null, true]);
    assert.equal(got.over[0], 0), assert.match(got.over[1], /^disposed/);
  });

  test('a car drives', async () => {
    const got = await run(async () => {
      const { world } = await yard(), out = {}, { axle } = physics;
      const ground = world.bodies[0];
      ground.shape = { box: [400, 1, 400] };
      const body = world.add({ box: [1.8, 0.6, 4], balance: [0, -0.3, 0] }, { position: [0, 1, 0], mass: 1200 });
      const wheel = { radius: 0.35, width: 0.25 }, car = world.vehicle(body, { wheels: [...axle({ ...wheel, at: [0.8, -0.2, 1.3], steer: 0.6 }), ...axle({ ...wheel, at: [0.8, -0.2, -1.3], drive: 1 })] });
      run(world, 1), out.stands = [car.grounded, car.wheels.length, car.wheels[0].touches, car.wheels[0].material, car.wheels[0].ground === ground, car.wheels[1].position[0] < 0];
      car.drive(1, 0), run(world, 4), out.fast = [car.speed, car.gear, car.turns > 1000, body.position[2]];
      car.drive(0, 0, 1), run(world, 4), out.stopped = car.speed;
      car.shift(-1), car.drive(1, 0), run(world, 2), out.back = [car.speed, car.gear], car.shift(null), car.drive(0, 0), car.change({ torque: 200 }), body.place({ position: [0, 1.2, 0], rotation: [0, 0, 1, 0] }), run(world, 2), out.toppled = car.toppled, car.right(), run(world, 1), out.right = [car.toppled, car.grounded];
      return out;
    });
    assert.deepEqual(got.stands, [true, 4, true, 'default', true, true]);
    assert.ok(got.fast[0] > 8 && got.fast[1] >= 1 && got.fast[2] && got.fast[3] > 10, JSON.stringify(got.fast));
    near(got.stopped, 0, 0.3), assert.ok(got.back[0] < -0.5 && got.back[1] === -1, JSON.stringify(got.back));
    assert.deepEqual([got.toppled, got.right], [true, [false, true]]);
  });

  test('a wall breaks where it is hit, and its pictures follow', async () => {
    const got = await run(async () => {
      const { world } = await yard({ materials: [{ name: 'brick', density: 1800 }] }), out = {}, things = world.breakables(100), shards = new physics.Shards(things);
      const pieces = Array.from({ length: 12 }, (_, i) => ({ shape: { box: [0.5, 0.5, 0.2], material: 'brick' }, position: [(i % 4) * 0.5 - 0.75, 0.25 + 0.5 * Math.floor(i / 4), 0] }));
      const cracks = world.cracks(pieces), wall = things.add(cracks, { strength: 60 }, { motion: 'still', tag: 9, material: 'brick' });
      out.cracks = [cracks.pieces, cracks.bonds.length, cracks.whole.maximum[1]];
      const objects = pieces.map(({ position }) => thing(cube(0.25), { position })), whole = thing(cube(), {});
      shards.add(wall, objects, whole), out.before = [wall.whole, whole.visible, objects.some((o) => o.visible), wall.body(3) === wall.body(0)];
      run(world, 0.5), things.update(0.5), shards.show(), out.stands = wall.whole;
      const broke = [], bullet = world.ray([0, 0.8, 3], [0, 0, -6]);
      things.hit(bullet.body, [0, 0, -900], bullet.at);
      for (let i = 0; i < 90; ++i) { world.update(1 / 60), things.update(1 / 60), broke.push(...things.broke), shards.show(); }
      out.broke = broke.map((one) => [one.thing === wall, one.tag, one.material, one.first, one.pieces > 0])[0], out.after = [wall.whole, wall.alive, whole.visible, objects.every((o) => o.visible), things.loose > 0];
      const flew = objects.map((o, i) => Math.hypot(...[0, 1, 2].map((k) => (o.position[k] ?? 0) - pieces[i].position[k]))), at = wall.place(5);
      out.far = flew, out.flew = [Math.max(...flew) > 0.2, Math.hypot(...at.position.map((n, k) => n - objects[5].position[k])) < 0.02, things.part(wall.body(0)).thing === wall, things.part(world.bodies[0]), wall.size(0)];
      const saved = [world.save(), things.save()];
      wall.remove(), out.gone = [wall.alive, things.load(...saved), wall.alive, wall.whole];
      out.pieces = physics.piecesOf([thing(cube(), { position: [3, 1, 0] })], { position: [3, 0, 0] })[0].position;
      return out;
    });
    assert.deepEqual([got.cracks[0], got.cracks[1]], [12, 17]), near(got.cracks[2], 1.5, 1e-3);
    assert.deepEqual([got.before, got.stands], [[true, true, false, true], true]);
    assert.deepEqual(got.broke, [true, 9, 'brick', true, true]);
    assert.deepEqual(got.after, [false, true, false, true, true]);
    assert.deepEqual(got.flew, [true, true, true, null, 1], JSON.stringify(got.far));
    assert.deepEqual([got.gone, got.pieces], [[false, true, true, false], [0, 1, 0]]);
  });

  test('water carries wood and lets iron sink', async () => {
    const got = await run(async () => {
      const { world } = await yard({ materials: [{ name: 'wood', density: 600 }, { name: 'iron', density: 7800 }] }), out = {};
      const water = world.water({ minimum: [-10, 0, -10], maximum: [10, 4, 10] }), wood = world.add({ box: [1, 1, 1], material: 'wood' }, { position: [0, 5, 0], tag: 1 }), iron = world.add({ ball: 0.3, material: 'iron' }, { position: [3, 5, 0] }), splashes = [];
      for (let i = 0; i < 480; ++i) { world.update(1 / 60); splashes.push(...water.splashes.map((s) => [s.body === wood || s.body === iron, s.entered, s.speed > 0])); }
      out.end = [wood.position[1], iron.position[1], splashes[0], water.inside().length, water.depth([0, 1, 0]), water.surface([0, 1, 0])];
      water.level(2), run(world, 4), out.low = wood.position[1];
      water.dispose();
      const waves = world.water({ minimum: [-10, 0, -10], maximum: [10, 4, 10], waves: (x, z, seconds) => 0.5 * Math.sin(x + seconds) });
      run(world, 1), out.waves = [waves.surface([1, 1, 0]), 4 + 0.5 * Math.sin(1 + waves.seconds)];
      return out;
    });
    near(got.end[0], 3.9, 0.15, 'the crate floats'), near(got.end[1], 0.3, 0.05, 'the ball lies on the ground');
    assert.deepEqual([got.end[2], got.end[3]], [[true, true, true], 2]);
    near(got.end[4], 3, 0.01), near(got.end[5], 4, 0.01), near(got.low, 1.9, 0.15), near(got.waves[0], got.waves[1], 0.03);
  });

  test('a save goes back, also from a file and in a new world', async () => {
    const got = await run(async () => {
      const options = { materials: [{ name: 'wood', density: 600 }] }, { world } = await yard(options), out = {};
      const crates = Array.from({ length: 5 }, (_, i) => world.add({ box: [1, 1, 1], material: 'wood' }, { position: [0.1 * i, 0.5 + 1.2 * i, 0], tag: i + 1 }));
      run(world, 0.3);
      const save = world.save(), bytes = save.bytes(), play = () => { run(world, 1); return crates.map((c) => c.exact.position.join()).join(); }, first = play();
      const late = world.add({ ball: 0.2 }, { position: [5, 5, 5] });
      crates[2].remove(), out.back = [world.load(save), late.alive, crates[2].alive], out.same = play() === first;
      const other = await createWorld(options);
      out.asked = [], out.fresh = other.load(bytes, (tag) => (out.asked.push(tag), tag ? { box: [1, 1, 1], material: 'wood' } : { box: [40, 1, 40] }));
      out.count = other.bodies.length, run(other, 1), out.again = other.bodies.filter((b) => b.tag).map((c) => c.exact.position.join()).join() === first;
      const warn = console.warn, told = [];
      console.warn = (...all) => told.push(all.join(' '));
      out.bad = [other.load(bytes.slice(0, 40)), (await createWorld(options)).load(bytes)], console.warn = warn, out.told = told.length;
      return out;
    });
    assert.deepEqual([got.back, got.same, got.fresh, got.count, got.again], [[true, false, true], true, true, 6, true]);
    assert.deepEqual([got.asked.sort(), got.bad], [[0, 1, 2, 3, 4, 5], [false, false]]);
    assert.ok(got.told >= 2);
  });

  test('objects of the scene follow their bodies', async () => {
    const got = await run(async () => {
      const { world } = await yard(), props = new physics.Props(world), crate = thing(cube(), { position: [0, 3, 0], scale: 2 }), label = thing(cube(), { position: [0, 4.5, 0] }), floor = thing(cube(5), { position: [0, -5, 9] });
      const body = props.add(crate, { mass: 20, tag: 2 }), stands = props.add(floor, { motion: 'still' });
      props.follow(label, body);
      const out = { volume: body.shape.volume, solid: stands.shape.solid, objects: props.objects(body).length };
      for (let i = 0; i < 120; ++i) world.update(1 / 60), props.show();
      out.end = [crate.position[1], label.position[1], floor.position], body.place({ position: [0, 9, 0] }), world.update(1 / 60), props.show(), out.jumps = crate.jumps;
      out.ball = props.add(thing(cube(), { position: [9, 1, 9] }), { ball: 0.5 }).shape.volume, out.removed = [props.remove(body), crate.alive, label.alive, body.alive];
      return out;
    });
    near(got.volume, 8, 0.4), near(got.end[0], 1, 0.02), near(got.end[1], 2.5, 0.02), near(got.ball, 0.52, 0.01);
    assert.deepEqual([got.solid, got.objects, got.end[2], got.jumps, got.removed], [false, 2, [0, -5, 9], 1, [true, false, false, false]]);
  });

  test('the nodes of a level are solid, fall, are driven and break', async () => {
    const got = await run(async () => {
      const { LevelBodies, Props, Shards } = physics, world = await createWorld({ materials: [{ name: 'brick' }], layers: [{ name: 'world' }, { name: 'rubble' }] }), things = world.breakables(), props = new Props(world), shards = new Shards(things);
      const small = cube(0.25), big = cube(), node = (name, position, properties = {}, triangles = null, parent = null, scale = [1, 1, 1]) => ({ name, position, rotation: [0, 0, 0, 1], scale, parent, properties, object: triangles && thing(triangles, { position, scale }) });
      const nodes = [
        node('Ground', [0, -0.5, 0], { collider: 'box' }, big, null, [40, 1, 40]), node('Crate', [5, 3, 0], { mass: 20, material: 'brick' }, big), node('Lift', [9, 0.5, 0], { driven: true, collider: 'hull' }, big), node('Post', [12, 1, 0], { collider: 'cylinder' }, big, null, [1, 2, 1]),
        node('Picture', [15, 1, 0], { collider: 'none' }, big), node('Empty', [0, 0, 9]), node('Gate', [5, 1, 0], { trigger: 'gate' }),
        node('Wall', [0, 0.5, 0], { breaks: 5, rubble: 'rubble' }, big), ...[0, 1, 2, 3].map((i) => node('Brick' + i, [i % 2 ? 0.25 : -0.25, i < 2 ? 0.25 : 0.75, 0], i < 2 ? { held: true } : {}, small, 7)),
      ];
      const solid = new LevelBodies(world, { nodes }, { things, layer: 'world', firstTag: 100 });
      solid.follow(props, shards);
      const post = solid.body('Post'), side = world.ray([12.6, 1, 5], [0, 0, -10]), corner = world.ray([12.6, 1, 5], [0, 0, -4.55]), out = { motions: ['Ground', 'Crate', 'Lift', 'Post', 'Gate'].map((name) => solid.body(name).motion), none: [solid.body('Picture'), solid.body('Empty'), solid.body('Wall')], tag: solid.body(1).tag, post: [post !== null, side !== null, corner !== null], whole: solid.thing('Wall').whole, seen: [nodes[7].object.visible, nodes[8].object.visible] };
      let visits = 0;
      for (let i = 0; i < 90; ++i) world.update(1 / 60), props.show(), visits += world.visits.length;
      out.fell = nodes[1].object.position[1], out.visits = visits > 0;
      things.hit(solid.thing('Wall').body(3), [0, 0, -60], [0.25, 0.75, 0.25]);
      for (let i = 0; i < 60; ++i) world.update(1 / 60), things.update(1 / 60), shards.show();
      out.broken = [solid.thing('Wall').whole, nodes[7].object.visible, nodes[8].object.visible];
      out.wrong = [await refusal(() => new LevelBodies(world, { nodes }, {})), await refusal(() => new LevelBodies(world, { nodes: [node('Rock', [0, 0, 0], { collider: 'mash' })] })), await refusal(() => new LevelBodies(world, { nodes: [node('Rock', [0, 0, 0], { collider: 'mesh', mass: 2 }, big)] })), await refusal(() => new LevelBodies(world, { nodes: [node('Rock', [0, 0, 0], { mass: 'heavy' }, big)] })), await refusal(() => new LevelBodies(world, { nodes: [node('Glass', [0, 0, 0], { breaks: 3 })] }, { things })), await refusal(() => solid.body('Crat'))];
      const before = world.bodies.length;
      solid.remove(), out.left = [before > 5, world.bodies.length];
      return out;
    });
    assert.deepEqual([got.motions, got.none, got.tag], [['still', 'moving', 'driven', 'still', 'still'], [null, null, null], 101]);
    assert.deepEqual([got.post, got.whole, got.seen], [[true, true, false], true, [true, false]], 'A cylinder of the model is round, as wide as its corners');
    near(got.fell, 0.5, 0.05), assert.equal(got.visits, true), assert.deepEqual(got.broken, [false, false, true]);
    for (const [i, part] of ['Wall breaks. Give LevelBodies', 'mash. It can be mesh, hull, box, cylinder or none', 'mesh. A body that falls needs hull, box or cylinder', 'takes a number above 0 for mass, not heavy', 'Glass breaks and has no pieces', 'no node Crat'].entries()) assert.ok(got.wrong[i].includes(part), got.wrong[i]);
    assert.deepEqual(got.left, [true, 0]);
  });

  test('a drawing hands over lines, faces and words', async () => {
    const got = await run(async () => {
      const { world } = await yard(), sheets = [], target = { eye: [0, 2, 5], put: (records, words, channel) => sheets.push([records.length, records.length % 48, words.map((w) => w.text), channel]) };
      const crate = world.add({ box: [1, 1, 1] }, { position: [0, 0.5, 0], tag: 5 }), hero = world.character({ position: [2, 0, 0] });
      world.watch(true, true), world.update(1 / 60), world.ray([0, 3, 0], [0, -5, 0]);
      world.draw(target, { chosen: crate, speeds: true }), hero.draw(target, { channel: 'hero' }), world.water({ minimum: [-3, 0, -3], maximum: [3, 1, 3] }).draw(target);
      return { sheets, wrong: await refusal(() => world.draw(target, { spedes: true })) };
    });
    assert.equal(got.sheets.length, 3);
    assert.ok(got.sheets.every(([size, rest]) => size > 48 * 10 && rest === 0), JSON.stringify(got.sheets));
    assert.ok(got.sheets[0][2].some((text) => /kg/.test(text)) && got.sheets[0][3] === 'physics' && got.sheets[1][3] === 'hero' && got.sheets[1][2].some((text) => /m\/s/.test(text)));
    assert.match(got.wrong, /^option: .*spedes.*speeds/s);
  });

  test('mistakes say what to change, and the world goes on', async () => {
    const got = await run(async () => {
      const { world } = await yard({ materials: [{ name: 'wood' }] }), out = [];
      const wrong = [
        () => createWorld({ gravty: [0, 0, 0] }), () => createWorld({ materials: [{ name: 'a' }, { name: 'a' }] }), () => createWorld({ materials: [{ name: 'a', id: 5000 }] }), () => createWorld({ layers: [{ name: 'a', ignores: ['b'] }] }),
        () => world.add({ box: [1, 1, 1], material: 'wod' }), () => world.add({ cube: 1 }), () => world.add({ box: [1, 1, 0] }), () => world.add({ box: [1, 1, 1] }, { layer: 'people' }), () => world.add({ box: [1, 1, 1] }, { motion: 'falling' }),
        () => world.addAll([{ shape: { ball: 1 } }, { shape: { ball: 1 }, mas: 3 }]), () => world.add({ mesh: [0, 0, 0, 1, 0, 0, 0, 0, 1] }), () => world.join(world.bodies[0], null, 'glue'), () => world.shape({ hull: [1, 2] }), () => world.vehicle(world.bodies[0], { wheels: [] }), () => { world.gravity = [0, NaN, 0]; },
        () => world.update(1 / 60, () => { throw Error('mine'); }), () => world.add({ box: [1, 1, 1] }, { moves: [1, 1, 1] }), () => world.shape({ heights: [1, 2, 3], columns: 2, rows: 2, spacing: 1 }),
      ];
      for (const one of wrong) out.push(await refusal(one));
      const ball = world.add({ ball: 0.5 }, { position: [0, 3, 0] });
      run(world, 1), out.push(ball.position[1] < 1 ? 'goes on' : 'stopped');
      const small = await createWorld({ bodies: 4 });
      out.push(await refusal(() => { for (let i = 0; i < 9; ++i) small.add({ ball: 0.1 }, { position: [i, 0, 0] }); }));
      world.dispose(), world.dispose(), out.push(await refusal(() => world.update(1 / 60)), await refusal(() => ball.position));
      return out;
    });
    const wants = [/gravty.*gravity/s, /two of the material a/, /1 to 4095/, /layer.*b/s, /wod.*wood/s, /box, ball/, /^option|^asset|^internal/, /people/, /falling|motion/, /addAll\[1\].*mas/s, /mesh|fall|surface/i, /'weld'/, /three numbers/, /wheel/i, /gravity/i, /mine/, /true or false/, /3 numbers.*need 4/s, /^goes on$/, /budget|bodies/i, /^disposed/, /^disposed/];
    got.forEach((text, i) => assert.match(text, wants[i], `${i}: ${text}`));
  });

  test('it runs in a worker', async () => {
    const fell = await run(() => new Promise((done, failed) => { const own = new Worker('/worker.js', { type: 'module' }); own.onmessage = (event) => done(event.data); own.onerror = (event) => failed(Error(event.message)); }));
    near(fell, 5.1, 0.3);
  });
});
