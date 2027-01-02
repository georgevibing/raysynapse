// SPDX-License-Identifier: MIT
// Pathfinding with the finished package in real browsers. No GPU needed.
//   make npm
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/navigation.page.test.mjs
// RAYSYNAPSE_NAVIGATION_BROWSERS names others than chromium, such as chromium,firefox.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, beforeEach, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, RAYSYNAPSE_PACKAGE, RAYSYNAPSE_NAVIGATION_BROWSERS = 'chromium' } = process.env;
const skip = !PLAYWRIGHT_PATH || !RAYSYNAPSE_PACKAGE ? 'Set PLAYWRIGHT_PATH and RAYSYNAPSE_PACKAGE' : false;
const types = { '.js': 'text/javascript', '.wasm': 'application/wasm' };
// What docs/typescript.md tells a strict page to allow.
const policy = "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; style-src 'unsafe-inline'";
const page = '<!doctype html><title>Navigation</title><script type="module" src="game.js"></script>';
// A yard of 20 by 20 metres and a wall across it, with a gap of 2 metres in the middle.
const game = `
import * as navigation from './lib/navigation.js';
const { createMap } = navigation;
const floor = { positions: [-10, 0, -10, 10, 0, -10, -10, 0, 10, 10, 0, 10], indices: [0, 2, 3, 0, 3, 1] };
const yard = async (options) => {
  const map = await createMap(options);
  map.add(floor);
  map.block({ box: [9, 3, 0.4] }, { position: [-5.5, 1.5, 0] }), map.block({ box: [9, 3, 0.4] }, { position: [5.5, 1.5, 0] });
  map.finish();
  return map;
};
Object.assign(window, { navigation, createMap, yard, floor, refusal: async (run) => { try { await run(); } catch (error) { return error.code + ': ' + error.message; } return ''; } });
window.ready = true;
`;
const worker = `
import { createMap } from './lib/navigation.js';
const map = await createMap();
map.add({ positions: [-3, 0, -3, -3, 0, 3, 3, 0, 3, -3, 0, -3, 3, 0, 3, 3, 0, -3] });
map.finish();
postMessage(map.bake());
`;

for (const name of skip ? ['no browser'] : RAYSYNAPSE_NAVIGATION_BROWSERS.split(',')) describe(name, { skip }, () => {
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
    tab.setDefaultTimeout(10000);
    tab.on('console', (message) => logs.push(message.text()));
    tab.on('pageerror', (error) => logs.push('page error: ' + error.message));
    await tab.goto(`http://127.0.0.1:${server.address().port}/`);
    await tab.waitForFunction(() => window.ready).catch(() => assert.fail(logs.join('\n')));
  });

  test('a path goes through the gap, and says why it cannot', async () => {
    const got = await run(async () => {
      const map = await yard(), way = map.path([-8, 0, -5], { x: -8, y: 0, z: 5 }), later = map.find([-8, 0, -5], [-8, 0, 5]);
      map.update();
      const same = await later, shut = map.block({ height: 3, radius: 1.6 }, { position: [0, 1.5, 0] });
      const before = map.fresh(way);
      map.finish();
      return {
        way: { ...way, polygons: way.polygons.length }, same: same.length === way.length && same.is, fresh: [before, map.fresh(way)], shut: map.path([-8, 0, -5], [-8, 0, 5]).is, reaches: map.reaches([-8, 0, -5], [-8, 0, 5]),
        open: (map.remove(shut), map.finish(), map.path([-8, 0, -5], [-8, 0, 5]).is), nowhere: map.path([90, 0, 0], [0, 0, 1]).is, stats: map.stats, problems: map.problems,
      };
    });
    assert.equal(got.way.is, 'complete');
    assert.ok(got.way.length > 16.5 && got.way.length < 19, `${got.way.length} m`);
    assert.ok(got.way.corners.length >= 4 && got.way.corners.every(({ at, link }) => at.length === 3 && link === null) && got.way.polygons > 1 && got.way.seconds > 4);
    assert.ok(got.way.corners.some(({ at: [x, , z] }) => x > -1 && x < 0 && Math.abs(z) < 1), 'It bends at the end of the wall');
    assert.deepEqual([got.same, got.fresh, got.shut, got.reaches, got.open, got.nowhere], ['complete', [true, false], 'ends', false, 'complete', 'none']);
    assert.ok(got.stats.tiles > 0 && got.stats.waiting === 0 && got.stats.bytes > 1000);
    assert.deepEqual(got.problems, []);
  });

  test('questions about the ground', async () => {
    const got = await run(async () => {
      const map = await yard(), spot = map.nearest([-5, 1, -3]);
      let n = 0;
      return {
        spot, none: map.nearest([50, 0, 0]), hit: map.line(spot, [-5, 0, 3]), free: map.line(spot, [-4, 0, -3]).wall, wall: map.wall(spot, 5), slide: map.slide(spot, [-3, 0, 3]),
        random: map.random(() => [0.3, 0.6, 0.999999999999][n++ % 3]), anywhere: map.random() !== null, near: map.randomNear([0, 0, 5], 3), nowhere: map.randomNear([90, 0, 5], 3),
      };
    });
    assert.ok(got.spot.at[0] === -5 && Math.abs(got.spot.at[1]) < 0.06 && got.spot.polygon > 0 && got.spot.kind === 0, JSON.stringify(got.spot));
    assert.equal(got.none, null);
    assert.ok(got.hit.wall && Math.abs(got.hit.at[2] + 0.5) < 0.12 && got.hit.normal[2] < -0.99, JSON.stringify(got.hit));
    assert.equal(got.free, false);
    assert.ok(got.wall.wall && Math.abs(got.wall.distance - 2.5) < 0.12, JSON.stringify(got.wall));
    assert.ok(Math.abs(got.slide.at[0] + 3) < 0.05 && got.slide.at[2] < -0.4);
    assert.ok(got.random.at.length === 3 && got.anywhere);
    assert.ok(Math.hypot(got.near.at[0], got.near.at[2] - 5) <= 3 && got.nowhere === null);
  });

  test('kinds of ground, doors with keys and links', async () => {
    const got = await run(async () => {
      const map = await yard(), across = (who) => map.path([0, 0, -5], [0, 0, 5], who);
      const straight = across().length, mud = map.mark({ box: [30, 2, 1] }, 1, { position: [0, 0, 3] });
      map.finish();
      const dear = across({ price: [1, 5] }), never = across({ price: [1, Infinity] }).is;
      map.remove(mud);
      const door = map.door({ box: [2.6, 3, 0.4] }, { position: [0, 1.5, 0] }, 4);
      map.finish();
      const shut = [across().is, across({ keys: 1 }).is, across({ keys: 4 }).is, map.isOpen(door)];
      map.open(door, true);
      const open = [across().is, map.isOpen(door)];
      map.open(door, false);
      const ladder = map.link({ from: [-5, 0, -2], to: [-5, 0, 2], seconds: 2, kind: 3 });
      map.update();
      const over = across(), not = across({ links: 0 }).is;
      return { straight, dear: [dear.is, dear.length, dear.seconds], never, shut, open, over: [over.is, over.corners.findIndex(({ link }) => link?.number === ladder.number && link.type === 'link')], not, door };
    });
    assert.ok(Math.abs(got.straight - 10) < 0.05, `${got.straight} m`);
    assert.equal(got.dear[0], 'complete');
    assert.deepEqual([got.never, got.shut, got.open, got.over[0], got.not], ['ends', ['ends', 'ends', 'complete', false], ['complete', true], 'complete', 'ends']);
    assert.ok(got.over[1] > 0);
    assert.equal(got.door.type, 'door');
  });

  test('a crowd walks, crosses a link and arrives', async () => {
    const got = await run(async () => {
      const map = await yard(), crowd = map.crowd(), seen = new Set(), begun = [];
      const people = Array.from({ length: 12 }, (_, i) => crowd.add({ at: [i - 6, 0, -6], tag: i + 1, speed: 2 + (i % 3) }));
      crowd.go(people, [0, 0, 6]);
      const lone = crowd.add({ at: [-9, 0, -8], who: { links: 0 } });
      lone.go([-9, 0, 40]);
      map.link({ from: [-8, 0, -2], to: [-8, 0, 2], seconds: 0.5 });
      const climber = crowd.add({ at: [-8, 0, -4], speed: 3 });
      climber.go([-8, 0, 4], { stop: 0.2 }), climber.userData = 'hers';
      const first = people[3].at;
      for (let step = 0; step < 900; ++step) {
        map.update(), crowd.update(1 / 30);
        seen.add(people[0].doing);
        for (const { agent, link, seconds, to } of crowd.crossings) begun.push([agent === climber, link.type, seconds, to[2]]);
      }
      const after = { first, doing: people.map((one) => one.doing), z: people.map((one) => one.at[2]), tags: crowd.agents.map((one) => one.tag), seen: [...seen], begun, climber: [climber.doing, climber.at[2], climber.velocity, climber.facing, climber.left, climber.held] };
      const why = [lone.doing, lone.why];
      lone.stop(), lone.place([5, 0, 5]);
      const moved = [lone.doing, lone.at[0]];
      lone.remove();
      return { ...after, why, moved, gone: [lone.alive, climber.alive, crowd.agents.length, await refusal(() => lone.at)], same: crowd.agents[0] === people[0] };
    });
    assert.deepEqual(got.first, [-3, got.first[1], -6]);
    assert.ok(got.doing.every((one) => one === 'arrived') && got.z.every((z) => z > 3), JSON.stringify([got.doing, got.z]));
    assert.deepEqual(got.tags.slice(0, 12), Array.from({ length: 12 }, (_, i) => i + 1));
    assert.ok(got.seen.includes('going') && got.seen.includes('arrived'));
    assert.deepEqual([got.begun.length, got.begun[0]?.slice(0, 3)], [1, [true, 'link', 0.5]]);
    assert.ok(got.climber[0] === 'arrived' && Math.abs(got.climber[1] - 4) < 0.3 && got.climber[4] < 0.3);
    assert.deepEqual([got.why, got.moved[0], got.gone.slice(0, 3), got.same], [['stopped', 'unreachable'], 'standing', [false, true, 13], true]);
    assert.ok(Math.abs(got.moved[1] - 5) < 0.01);
    assert.match(got.gone[3], /^removed: /);
  });

  test('bodies that the game moves', async () => {
    const got = await run(async () => {
      const map = await yard(), crowd = map.crowd(), one = crowd.add({ at: [-4, 0, -4], driven: true });
      one.go([4, 0, -4]);
      let at = one.at;
      for (let step = 0; step < 300 && one.doing !== 'arrived'; ++step) {
        map.update(), crowd.update(1 / 60);
        at = at.map((n, k) => n + one.wanted[k] / 60);
        one.moved(at, one.wanted);
      }
      const friend = crowd.add({ at: [-4, 0, -4] });
      friend.follow(one, 2), friend.change({ speed: 5, acceleration: 20 });
      for (let step = 0; step < 240; ++step) map.update(), crowd.update(1 / 60);
      return { doing: one.doing, x: one.at[0], apart: friend.at[0] };
    });
    assert.equal(got.doing, 'arrived');
    assert.ok(Math.abs(got.x - 4) < 0.2 && Math.abs(got.apart - 2) < 0.5, JSON.stringify(got));
  });

  test('a dog, a giant, and somebody who crouches', async () => {
    const got = await run(async () => {
      const map = await yard({ body: { crouched: 1.1 }, others: [{ radius: 0.15, height: 0.7 }, { radius: 1.2, height: 3 }] });
      const across = (who) => map.path([0, 0, -5], [0, 0, 5], who).is, sizes = [across(), across({ body: 1 }), across({ body: 2 })];
      const bar = map.block({ box: [3, 1, 0.4] }, { position: [0, 1.9, 0] }); // Its lower side is at 1.4 m.
      map.finish();
      const low = [across(), across({ crouching: Infinity }), map.nearest([0, 0, 0]).low, map.nearest([0, 0, -5]).low];
      const crowd = map.crowd(), one = crowd.add({ at: [0, 0, -5] }), dog = crowd.add({ at: [0.5, 0, -5], who: { body: 1 } }), seen = new Set();
      one.go([0, 0, 5]), dog.go([0.5, 0, 5]);
      for (let step = 0; step < 600; ++step) map.update(), crowd.update(1 / 60), one.crouched && seen.add(Math.sign(one.at[2])), dog.crouched && seen.add('dog');
      return { sizes, low, seen: [...seen], there: [one.doing, dog.doing, one.crouched], wrong: await refusal(() => across({ body: 3 })), bar: bar.number };
    });
    assert.deepEqual(got.sizes, ['complete', 'complete', 'ends']);
    assert.deepEqual(got.low, ['complete', 'ends', true, false]);
    assert.deepEqual(got.there, ['arrived', 'arrived', false]);
    assert.deepEqual(got.seen, [-1, 1]);
    assert.match(got.wrong, /^option: .*Who::body is 3/);
  });

  test('jumps down from a crate, and up again if it can', async () => {
    const got = await run(async () => {
      const crate = { positions: Float32Array.from([-2, 1, -8, -2, 1, -5, 2, 1, -5, -2, 1, -8, 2, 1, -5, 2, 1, -8]) }, from = [0, 1, -6.5], to = [0, 0, -2];
      const made = async (body) => { const map = await yard({ body }); map.add(crate), map.finish(); return map; };
      const none = await made({}), down = await made({ jumpDown: 1.5 }), both = await made({ jumpDown: 1.5, jumpUp: 1.2 });
      const path = down.path(from, to), jump = path.corners.find(({ jumps }) => jumps), next = path.corners[path.corners.indexOf(jump) + 1];
      const ways = [none, down, both].map((map) => [map.path(from, to).is, map.path(to, from).is, map.stats.jumps > 0]);
      const never = down.path(from, to, { jumping: Infinity }).is, fresh = [down.fresh(path), down.fresh(path, { jumping: Infinity })];
      const crowd = down.crowd(), one = crowd.add({ at: from }), seen = [];
      one.go(to);
      for (let step = 0; step < 300; ++step) {
        down.update(), crowd.update(1 / 60);
        for (const { agent, link, top, seconds, along, from, to } of crowd.crossings) seen.push([agent === one, link, top > 0, seconds < 1, along(0).join() === from.join(), along(1).every((x, i) => Math.abs(x - to[i]) < 1e-3), along(0.2)[1] > to[1]]);
      }
      down.block({ box: [8, 1, 3] }, { position: [0, 0.5, -3.5] }), down.finish();
      return { ways, never, fresh, height: [jump.at[1], next.at[1], jump.top > 0, jump.link], seen, end: [one.doing, one.at[1]], later: down.fresh(path) };
    });
    assert.deepEqual(got.ways, [['ends', 'ends', false], ['complete', 'ends', true], ['complete', 'complete', true]]);
    assert.deepEqual([got.never, got.fresh, got.later], ['ends', [true, false], false]);
    assert.ok(Math.abs(got.height[0] - 1) < 0.06 && Math.abs(got.height[1]) < 0.06 && got.height[2] && got.height[3] === null, `${got.height}`);
    assert.deepEqual(got.seen, [[true, null, true, true, true, true, true]]);
    assert.ok(got.end[0] === 'arrived' && Math.abs(got.end[1]) < 0.06, `${got.end}`);
  });

  test('a save goes on in the next page', async () => {
    const saved = await run(async () => {
      const map = await yard(), crowd = map.crowd(), door = map.door({ box: [2.6, 3, 0.4] }, { position: [0, 1.5, 0] }), guard = crowd.add({ at: [0, 0, -8], tag: 7 });
      map.open(door, true), guard.go([0, 0, 8]);
      for (let step = 0; step < 60; ++step) map.update(), crowd.update(1 / 60);
      const state = { map: [...map.save()], crowd: [...crowd.save()], door: door.number, guard: guard.number, at: guard.at };
      for (let step = 0; step < 60; ++step) map.update(), crowd.update(1 / 60);
      return { ...state, later: guard.at, back: crowd.restore(Uint8Array.from(state.crowd)) && guard.at };
    });
    assert.deepEqual(saved.back, saved.at, 'The same object, where it was');
    await tab.reload();
    await tab.waitForFunction(() => window.ready);
    const got = await run(async (saved) => {
      const map = await yard(), crowd = map.crowd(), fine = [map.restore(Uint8Array.from(saved.map)), crowd.restore(Uint8Array.from(saved.crowd))];
      const door = { type: 'door', number: saved.door, map: map.id }, guard = crowd.agent(saved.guard), at = guard.at;
      for (let step = 0; step < 60; ++step) map.update(), crowd.update(1 / 60);
      return { fine, open: map.isOpen(door), tag: guard.tag, at, later: guard.at, damaged: [map.restore(Uint8Array.from(saved.map.slice(0, -3))), crowd.restore(new Uint8Array(9))], none: crowd.agent(999) };
    }, saved);
    assert.deepEqual(got, { fine: [true, true], open: true, tag: 7, at: saved.at, later: saved.later, damaged: [false, false], none: null });
  });

  test('a worker bakes the ground', async () => {
    const got = await run(async () => {
      const work = new Worker('worker.js', { type: 'module' });
      const baked = await new Promise((done, failed) => { work.onmessage = ({ data }) => done(data), work.onerror = (event) => failed(Error(event.message)); });
      const map = await createMap(), report = map.load(baked), other = await createMap({ body: { radius: 1 } });
      return { report, way: map.path([-2, 0, -2], [2, 0, 2]).length, broken: map.load(baked.slice(0, 40)), other: other.load(baked) };
    });
    assert.ok(got.report.ok && got.report.tiles > 0 && got.report.why === '' && Math.abs(got.way - Math.hypot(4, 4)) < 0.05, JSON.stringify(got));
    assert.ok(!got.broken.ok && !got.other.ok && got.other.why, JSON.stringify([got.broken, got.other]));
  });

  test('places with a scale, and the triangles of a mirror image', async () => {
    const got = await run(async () => {
      const at = async (scale) => {
        const map = await createMap();
        map.add({ positions: Float32Array.from([-1, 0, -1, -1, 0, 1, 1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0, -1]) }, { position: { x: 5, y: 2, z: 0 }, rotation: [0, Math.SQRT1_2, 0, Math.SQRT1_2], scale });
        map.finish();
        return [map.nearest([5, 2, 0], { side: 0.1 }) !== null, map.nearest([5, 2, 4.5], { side: 0.1 }) !== null, map.nearest([9.5, 2, 0], { side: 0.1 }) !== null];
      };
      return [await at(5), await at([5, 1, 1.5]), await at([-5, 1, 5])];
    });
    assert.deepEqual(got, [[true, true, true], [true, true, false], [true, true, true]]);
  });

  test('a lift between two floors, and a ship that turns', async () => {
    const got = await run(async () => {
      const plate = (x, z, y = 0) => ({ positions: [-x, y, -z, x, y, -z, -x, y, z, x, y, z], indices: floor.indices });
      const map = await createMap(), lift = map.platform({ position: [0, 0, 6.6] });
      map.add(plate(5, 5)), map.add(plate(5, 5), { position: [0, 4, 13.2] }), map.add(plate(1.5, 1.5), { on: lift });
      const low = map.link({ from: [0, 0, 4.5], to: [0, 0, -0.6], seconds: 0.5, toOn: lift }), high = map.link({ from: [0, 4, 8.7], to: [0, 0, 0.6], seconds: 0.5, toOn: lift });
      map.finish();
      const crowd = map.crowd(), one = crowd.add({ at: [2, 0, 0] }), step = (height) => { map.drive(lift, { position: [0, height, 6.6] }), map.update(), crowd.update(1 / 60); };
      const way = map.path([2, 0, 0], [0, 4, 14]), corner = way.corners.find(({ on }) => on);
      one.go([0, 4, 14]), step(4);
      for (let i = 0; i < 300; ++i) step(4);
      const waits = [one.doing, one.on, crowd.waiting(low), crowd.waiting(high)];
      for (let i = 0; i < 120; ++i) step(0);
      const aboard = one.on;
      for (let i = 0; i <= 120; ++i) step(i / 30);
      for (let i = 0; i < 400; ++i) step(4);
      const there = [one.doing, one.on, one.at[1] > 3.9, one.at[2]], moved = [corner.local[1], corner.at[1], map.now(corner)[1]];

      const ship = map.platform({ position: [100, 0, 0], rotation: [0, Math.SQRT1_2, 0, Math.SQRT1_2] });
      const loaded = map.load(map.bake(null, lift), ship), spot = map.nearest([100, 0, 0]), crate = map.block({ box: [1, 1, 1] }, { on: ship });
      map.finish();
      const blocked = map.nearest([100, 0, 0], { side: 0.2 }), sailor = crowd.add({ at: [1, 0, 1], on: ship }), turned = sailor.at;
      sailor.go([-1, 0, 1], { on: ship });
      for (let i = 0; i < 200; ++i) map.drive(ship, { position: [100 + i / 10, 0, 0], rotation: [0, 0, 0, 1] }), map.update(), crowd.update(1 / 60);
      const walked = [sailor.doing, sailor.at[0], sailor.at[2]], pose = map.pose(ship), corners = map.path(sailor.at, map.now({ on: ship, local: [1, 0, -1] })).corners.map(({ on }) => on.number === ship.number);
      map.remove(ship), map.update(), crowd.update(1 / 60);
      map.drive(ship, {});
      return { ids: [lift.number, ship.number], way: way.is, waits, aboard, there, moved, loaded: loaded.ok, on: spot.on, blocked, turned, walked, pose, corners, crate: crate.type, after: [sailor.on, map.nearest([120, 0, 1])], problems: map.problems };
    });
    const platform = (number) => ({ type: 'platform', number, map: got.on.map });
    assert.deepEqual([got.way, got.waits, got.aboard, got.there.slice(0, 3)], ['complete', ['waiting', null, 1, 0], platform(got.ids[0]), ['arrived', null, true]], JSON.stringify(got));
    assert.ok(Math.abs(got.there[3] - 14) < 0.3 && got.moved[0] === got.moved[1] && Math.abs(got.moved[2] - got.moved[0] - 4) < 1e-4, JSON.stringify(got.moved));
    assert.deepEqual([got.loaded, got.on, got.blocked, got.crate, got.after], [true, platform(got.ids[1]), null, 'obstacle', [null, null]]);
    assert.ok(Math.abs(got.turned[0] - 101) < 0.01 && Math.abs(got.turned[2] + 1) < 0.01, String(got.turned));
    assert.ok(got.walked[0] === 'arrived' && Math.abs(got.walked[1] - 118.9) < 0.2 && Math.abs(got.walked[2] - 1) < 0.2, String(got.walked));
    assert.ok(Math.abs(got.pose.position[0] - 119.9) < 1e-4 && got.pose.rotation[3] === 1 && got.corners.length > 1 && got.corners.every(Boolean));
    assert.ok(got.problems.length === 1 && got.problems[0].includes('platform'), String(got.problems));
  });

  test('birds fly over the wall, and a door shuts the air too', async () => {
    const got = await run(async () => {
      const map = await yard(), rooms = [{ low: [-10, 0, -10], high: [10, 8, 10] }], air = map.volume({ radius: 0.4, rooms });
      map.finish();
      const over = air.path([-8, 1, -5], { x: -8, y: 1, z: 5 }), later = air.find([-8, 1, -5], [-8, 1, 5]);
      map.update();
      const same = JSON.stringify(await later) === JSON.stringify(over), straight = air.line([-8, 1, -5], [-8, 1, 5]), slid = air.slide([-8, 1, -5], [-6, 1, 5]);
      const lid = map.door({ box: [20, 6, 0.4] }, { position: [0, 6, 0] }), gap = map.door({ box: [2, 3, 0.4] }, { position: [0, 1.5, 0] }), steps = (count) => { for (let i = 0; i < count; ++i) map.update(); };
      steps(60);
      const shut = [air.fresh(over), air.reaches([-8, 1, -5], [-8, 1, 5]), air.path([-8, 1, -5], [-8, 1, 5]).is];
      map.open(lid, true), steps(60);
      const open = [air.fresh(over), air.reaches([-8, 1, -5], [-8, 1, 5])], baked = air.bake();
      const other = map.volume({ radius: 0.4, rooms, built: false }), read = other.load(baked), again = JSON.stringify(other.path([-8, 1, -5], [-8, 1, 5])) === JSON.stringify(air.path([-8, 1, -5], [-8, 1, 5]));
      const bad = other.load(baked.slice(0, 40)), near = air.nearest([-5, 1, 0]), some = air.random([0, 4, 5], 3, () => 0.5), none = air.nearest([0, 50, 0]);

      const flock = air.flock(), birds = Array.from({ length: 12 }, (_, i) => flock.add({ at: [-8 + i, 1, -6], speed: 6, tag: i }));
      birds.forEach((bird, i) => bird.go([8 - i, 1, 6]));
      let highest = 0, closest = 9;
      for (let step = 0; step < 480; ++step) {
        map.update(), flock.update(1 / 60);
        const all = flock.flyers.map((bird) => bird.at);
        highest = Math.max(highest, ...all.map((at) => at[1]));
        all.forEach((a, i) => all.slice(i + 1).forEach((b) => { closest = Math.min(closest, Math.hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2])); }));
      }
      const there = birds.map((bird) => bird.doing), saved = flock.save();
      flock.go(birds.slice(0, 5), [0, 5, -6]);
      const left = birds[0].left;
      for (let step = 0; step < 480; ++step) map.update(), flock.update(1 / 60);
      const group = birds.slice(0, 5).map((bird) => [bird.doing, Math.hypot(bird.at[0], bird.at[1] - 5, bird.at[2] + 6) < 3]);
      const back = flock.restore(saved), home = birds[3].at, stats = air.stats;
      birds[2].remove();
      const count = flock.flyers.length, gone = [birds[2].alive, await refusal(() => birds[2].at), flock.flyer(birds[4].number) === birds[4]];
      const wrong = [await refusal(() => map.volume({ radius: 0.4 })), await refusal(() => map.volume({ radius: -1, rooms })), await refusal(() => flock.add({ at: [0, 1, 5], radius: 2 })), await refusal(() => air.path([0, NaN, 0], [0, 0, 0]))];
      const waiting = refusal(() => air.find([-8, 1, -5], [-8, 1, 5]));
      map.dispose();
      wrong.push(await waiting, await refusal(() => air.stats), await refusal(() => flock.update(1)));
      return { over, same, straight, slid, shut, open, read, again, bad, near, some, none, highest, closest, there, left, group, back, home, stats, count, gone, wrong };
    });
    const text = JSON.stringify(got);
    assert.ok(got.over.is === 'complete' && got.over.corners.length > 2 && got.over.length > 10 && got.over.length < 13 && got.same, text);
    assert.ok(got.straight.wall && Math.abs(got.straight.at[2] + 0.6) < 0.25 && got.straight.normal[2] === -1 && got.slid[0] > -6.1 && got.slid[2] < -0.5, text);
    assert.deepEqual([got.shut, got.open, got.read.ok, got.again, got.bad.ok, got.none], [[false, false, 'ends'], [true, true], true, true, false, null], text);
    assert.ok(Math.abs(got.near[2]) > 0.5 && got.near[1] > 0.3 && Math.hypot(got.some[0], got.some[1] - 4, got.some[2] - 5) <= 3, text);
    assert.ok(got.highest > 3.3 && got.closest > 0.7 && got.there.every((one) => one === 'arrived'), text);
    assert.ok(got.left > 10 && got.group.every(([doing, near]) => doing === 'arrived' && near) && got.back && Math.abs(got.home[2] - 6) < 0.3 && got.stats.cubes > 0 && got.stats.waiting === 0, text);
    assert.deepEqual([got.count, got.gone[0], got.gone[2]], [11, false, true]), assert.match(got.gone[1], /^removed: /);
    [/^option: .*rooms/, /^option: .*radius/, /^option: .*radius/, /^option: path: from takes 3 finite/, /^disposed: /, /^disposed: /, /^disposed: /].forEach((pattern, i) => assert.match(got.wrong[i], pattern));
  });

  test('mistakes say what to do', async () => {
    const got = await run(async () => {
      const map = await yard(), crowd = map.crowd(), other = await createMap(), door = map.door({ box: [1, 1, 1] });
      const all = [
        await refusal(() => createMap({ body: { radius: -1 } })), await refusal(() => createMap({ radius: 1 })), await refusal(() => map.add({ positions: [1, 2] })), await refusal(() => map.add({ positions: [0, 0, 0], indices: [0, 1, 2] })),
        await refusal(() => map.path([0, 0, NaN], [0, 0, 0])), await refusal(() => map.nearest([0, 0, 0], {}, { price: [-1] })), await refusal(() => crowd.add({ at: [0, 0, 0], radius: 3 })), await refusal(() => map.link({ from: [0, 0, 0], to: [1, 0, 0], kind: 40 })),
      ];
      other.remove(door), other.update();
      const problems = other.problems, waiting = refusal(() => other.find([0, 0, 0], [1, 0, 0]));
      other.dispose(), map.dispose();
      return { all, problems, waiting: await waiting, gone: [await refusal(() => map.update()), await refusal(() => crowd.update(1))] };
    });
    const expected = [/^option: .*radius/, /^option: createMap has no setting radius/, /^option: add: positions takes three numbers/, /^option: .*uses point 1/, /^option: path: from takes 3 finite numbers/, /^option: who.price takes/, /^option: .*Settings::others/, /^option: .*kind/];
    expected.forEach((pattern, i) => assert.match(got.all[i], pattern));
    assert.equal(got.problems.length, 1);
    assert.ok(logs.some((line) => line.startsWith('raysynapse/navigation:') && line.includes(got.problems[0])), logs.join('\n'));
    assert.match(got.waiting, /^disposed: /);
    assert.ok(got.gone.every((text) => text.startsWith('disposed: ')), String(got.gone));
  });

  test('a world in parts', async () => {
    const said = await run(async () => {
      const whole = await createMap();
      whole.add({ positions: [0, 0, 0, 96, 0, 0, 0, 0, 20, 96, 0, 20], indices: [0, 2, 3, 0, 3, 1] }), whole.finish();
      const part = (i) => ({ low: [i * 32, -10], high: [i * 32 + 32, 30] }), baked = [0, 1, 2].map((i) => whole.bake(part(i))), all = whole.bake().length;
      const map = await createMap(), from = [3, 0, 10], to = [90, 0, 10], steps = (count) => { for (let i = 0; i < count; ++i) map.update(); };
      const known = map.loadOverview(whole.bakeOverview(32)), first = map.load(baked[0]), away = map.path(from, to);
      const crowd = map.crowd(), agent = crowd.add({ at: from, speed: 20, acceleration: 80 }), walk = (count) => { for (let i = 0; i < count; ++i) map.update(), crowd.update(1 / 60); };
      agent.go(to), walk(240);
      const waits = [agent.doing, agent.why, agent.at[0]], beside = [map.loaded(from), map.loaded([50, 0, 10])];
      map.stream(baked[1]), map.stream(baked[2]);
      const waiting = map.stats.waiting;
      walk(480);
      const there = [agent.doing, agent.why], near = map.path(from, to);
      map.unload(part(1)), steps(60);
      const gone = map.path(from, to).is, none = map.stream(new Uint8Array(9)).why;
      return { sizes: baked.reduce((sum, one) => sum + one.length, 0) - all, known: known.ok, first: first.ok, away, waits, beside, waiting, there, near: [near.is, near.missing, near.rest, near.length], gone, none };
    });
    assert.ok(said.sizes >= 0 && said.sizes < 200 && said.known && said.first && said.waiting > 10);
    assert.equal(said.away.is, 'notLoaded'), assert.ok(said.away.missing[0] > 30 && said.away.missing[0] < 42 && Math.abs(said.away.length + said.away.rest - 87) < 4, JSON.stringify(said.away));
    assert.deepEqual(said.waits.slice(0, 2), ['stopped', 'notLoaded']), assert.ok(said.waits[2] > 25 && said.waits[2] < 40);
    assert.deepEqual([said.beside, said.there, said.gone], [[true, false], ['arrived', 'nothing'], 'notLoaded']);
    assert.deepEqual(said.near.slice(0, 3), ['complete', null, 0]), assert.ok(Math.abs(said.near[3] - 87) < 0.1);
    assert.match(said.none, /cut off or empty/);
  });

  test('a drawing shows the ground, and the crowd with where it goes', async () => {
    const got = await run(async () => {
      const map = await yard(), crowd = map.crowd(), sheets = [], to = { eye: [0, 5, 0], put: (records, words, channel) => sheets.push([channel, records.length, words.length]) };
      crowd.add({ at: [-8, 0, -5] }).go([-8, 0, 5]);
      for (let i = 0; i < 30; ++i) map.update(), crowd.update(1 / 60);
      map.draw(to), map.draw(to, { channel: 'near', eye: [-9, 0, -9], distance: 2 }), crowd.draw(to), map.crowd().draw(to, { channel: 'nobody' });
      const air = map.volume({ radius: 0.4, rooms: [{ low: [-10, 0, -10], high: [10, 8, 10] }] }), flock = air.flock();
      map.finish(), flock.add({ at: [-8, 1, -5] }).go([-8, 1, 5]), flock.update(1 / 60), air.draw(to), flock.draw(to, { channel: 'birds' });
      return { sheets, wrong: await refusal(() => map.draw(to, { distanse: 1 })) };
    });
    const [all, near, people, nobody, air, birds] = got.sheets;
    assert.ok(air[0] === 'volume' && air[1] > 48 * 20 && birds[0] === 'birds' && birds[1] >= 48, String([air, birds]));
    assert.ok(all[0] === 'navigation' && all[1] > 48 * 20 && all[1] % 48 === 0, String(all));
    assert.ok(near[0] === 'near' && near[1] < all[1], String(near));
    assert.ok(people[0] === 'crowd' && people[1] >= 48, String(people));
    assert.ok(!nobody || nobody[1] === 0);
    assert.match(got.wrong, /distanse.*distance/);
  });
});
