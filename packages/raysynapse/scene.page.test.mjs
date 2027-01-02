// SPDX-License-Identifier: MIT
// What only a graphics card can answer: levels, fire, terrain, weather, a character that moves by a graph, debug shapes and the profiler.
//   make npm
//   RAYSYNAPSE_GPU=1 PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/scene.page.test.mjs
import assert from 'node:assert/strict';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { after, describe, test } from 'node:test';
import { Document, NodeIO } from '@gltf-transform/core';
import { near, pages, skip } from './page.mjs';

const without = skip || (process.env.RAYSYNAPSE_GPU ? false : 'Set RAYSYNAPSE_GPU=1 on a computer with a graphics card');
const starter = join(import.meta.dirname, '../../examples/starter/template');
const game = `
import { createRenderer } from './lib/index.js';
const wait = (ms) => new Promise((go) => setTimeout(go, ms)), canvas = document.querySelector('canvas');
const open = async (options) => {
  const errors = [], renderer = await createRenderer({ canvas, quality: 'medium', onError: (error) => errors.push(error.message), ...options });
  const floor = renderer.spawn(renderer.createShape('box', { size: [30, 1, 30], material: { base: [0.4, 0.4, 0.4, 1], roughness: 0.9 } }), { position: [0, -0.5, 0] });
  renderer.camera.position = [0, 2, 6], renderer.camera.target = [0, 1, 0];
  return { renderer, errors, floor };
};
// The mean light of a part of the picture, from 0 to 255.
const light = async (x, y, width, height) => {
  const small = new OffscreenCanvas(width, height).getContext('2d');
  await new Promise(requestAnimationFrame), small.drawImage(canvas, x, y, width, height, 0, 0, width, height);
  const { data } = small.getImageData(0, 0, width, height); let sum = 0;
  for (let i = 0; i < data.length; i += 4) sum += data[i] + data[i + 1] + data[i + 2];
  return sum / (data.length / 4 * 3);
};
Object.assign(window, { createRenderer, open, wait, light });
`;

// A white card on a head with two eyes and three joints of hair, and no clip. Its shape keys make it wider and flat.
async function puppet() {
  const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene(), joints = [];
  const add = (name, parent, at) => { const node = doc.createNode(name).setTranslation(at); parent.addChild(node), joints.push(node); return node; };
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const head = add('head', add('neck', scene, [0, 1, 0]), [0, 0.3, 0]);
  add('eye.L', head, [0.2, 0.2, 0.1]), add('eye.R', head, [-0.2, 0.2, 0.1]); // Far enough apart to count at this distance.
  add('hair.3', add('hair.2', add('hair.1', head, [0, 0.3, -0.3]), [0, -0.3, 0]), [0, -0.3, 0]);
  const at = [[-0.5, 0], [0.5, 0], [0.5, 1], [-0.5, 1]].map(([x, y]) => [x, y, 0]); // In the space of the head, as the skin has no matrices.
  const key = (name, move) => doc.createPrimitiveTarget(name).setAttribute('POSITION', accessor('VEC3', new Float32Array(at.flatMap(move))));
  const card = doc.createPrimitive().setAttribute('POSITION', accessor('VEC3', new Float32Array(at.flat()))).setAttribute('NORMAL', accessor('VEC3', new Float32Array(at.flatMap(() => [0, 0, 1]))))
    .setAttribute('JOINTS_0', accessor('VEC4', new Uint8Array(at.flatMap(() => [1, 0, 0, 0])))).setAttribute('WEIGHTS_0', accessor('VEC4', new Float32Array(at.flatMap(() => [1, 0, 0, 0]))))
    .setIndices(accessor('SCALAR', new Uint16Array([0, 1, 2, 0, 2, 3]))).setMaterial(doc.createMaterial('White').setDoubleSided(true).setMetallicFactor(0).setEmissiveFactor([1, 1, 1]));
  card.addTarget(key('mouthSmileLeft', ([x]) => [x > 0 ? 1 : 0, 0, 0])).addTarget(key('mouthSmileRight', ([x]) => [x < 0 ? -1 : 0, 0, 0])).addTarget(key('viseme_aa', ([, y]) => [0, y > 0 ? 0.5 : 0, 0]));
  scene.addChild(doc.createNode('Card').setMesh(doc.createMesh('Card').addPrimitive(card)).setSkin(joints.reduce((skin, joint) => skin.addJoint(joint), doc.createSkin())));
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-')), file = join(folder, 'puppet.glb');
  after(() => rmSync(folder, { recursive: true, force: true }));
  writeFileSync(file, await new NodeIO().writeBinary(doc));
  return file;
}
const drawn = without ? '' : await puppet();

for (const name of without ? ['no graphics card'] : ['chromium']) describe(name, { skip: without }, () => {
  const { logs, run } = without ? {} : pages(name, game, { timeout: 75000, args: ['--enable-unsafe-webgpu', '--enable-gpu', '--ignore-gpu-blocklist', ...(process.platform === 'darwin' ? ['--use-angle=metal'] : [])], files: { 'yard.glb': join(starter, 'levels/yard.glb'), 'robot.glb': join(starter, 'models/robot.glb'), 'puppet.glb': drawn } });
  test('every quality level fills the display, and low and medium scale up a smaller scene', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open(), out = { errors }, box = canvas.getBoundingClientRect();
      renderer.start(), await renderer.ready;
      for (const level of ['low', 'high', 'medium']) {
        renderer.setQuality(level), await wait(700);
        const { temporal, width, height } = renderer.stats;
        out[level] = [temporal.scale, width - Math.round(box.width * devicePixelRatio), height - Math.round(box.height * devicePixelRatio), temporal.width / width];
      }
      await renderer.dispose();
      return out;
    });
    for (const [level, scale, share] of [['low', 'percent50', 0.5], ['medium', 'percent67', 0.67], ['high', 'native', 1]])
      assert.deepEqual(got[level].slice(0, 3), [scale, 0, 0], level), near(got[level][3], share, 0.01, level);
    assert.deepEqual(got.errors, []);
  });
  test('a level has its nodes, lamps, cameras and sun, is solid, and leaves', async () => {
    const got = await run(async () => {
      const { renderer, errors, floor } = await open(), { createWorld, LevelBodies } = await import('./lib/physics.js');
      floor.remove(), renderer.start(), await renderer.ready;
      const level = await renderer.loadLevel('./yard.glb'), world = await createWorld(), solid = new LevelBodies(world, level);
      Object.assign(renderer.camera, level.view('Overview')), await wait(300);
      const crate = level.find('Crate.000'), out = { nodes: level.nodes.length, lights: level.lights.length, cameras: level.cameras, sun: level.sun !== null, notes: level.notes, bodies: world.bodies.length, spawn: level.having('spawn').length, back: level.nodeOf(crate.object) === crate, ground: world.ray([0, 5, 0], [0, -10, 0])?.tag };
      out.ground = level.nodes[out.ground]?.name, out.none = await refusal(() => level.view('nope'));
      level.remove(), out.left = [level.alive, renderer.objects.length, crate.object.alive], out.errors = errors;
      await renderer.dispose();
      return out;
    });
    assert.ok(got.nodes === 31 && got.lights === 5 && got.sun && got.bodies > 15 && got.spawn === 1, JSON.stringify(got));
    assert.deepEqual([got.cameras, got.notes, got.back, got.ground, got.left, got.errors], [['Overview', 'Gate view'], [], true, 'Ground', [false, 0, false], []]);
    assert.match(got.none, /Overview, Gate view/), assert.deepEqual(logs, []);
  });
  test('a fire burns, shines and goes out', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open({ lighting: { radiance: [0.02, 0.02, 0.03], clear: [0, 0, 0, 1] }, effects: { environmentScale: 0.02, exposure: { mode: 'manual' } } }); // Else the exposure adapts to the dark.
      renderer.start(), await renderer.ready, await wait(500);
      const middle = () => light(270, 120, 100, 100), dark = await middle(), lamp = renderer.addLight({ position: [0, 0.6, 0], range: 8, intensity: [4, 1.6, 0.4] });
      const fire = renderer.addFire({ lower: [-0.7, 0, -0.7], upper: [0.7, 2, 0.7], sources: [{ a: [-0.3, 0.2, 0], b: [0.3, 0.2, 0], radius: 0.12 }], lamps: [lamp] });
      const until = async (done) => { for (let i = 0; i < 300 && !await done(); ++i) await wait(100); }; // A busy machine lights it later. 30 seconds at most.
      await until(async () => renderer.stats.fires?.drawn === 1 && await middle() > dark + 15);
      const out = { dark, burning: await middle(), stats: renderer.stats.fires, typo: await refusal(() => renderer.addFire({ lowr: [0, 0, 0] })) };
      fire.remove(), lamp.remove(), await until(async () => Math.abs(await middle() - dark) < 5), out.after = await middle(), out.alive = fire.alive, out.errors = errors;
      await renderer.dispose();
      return out;
    });
    assert.ok(got.burning > got.dark + 15 && Math.abs(got.after - got.dark) < 5, JSON.stringify(got));
    assert.ok(got.stats.drawn === 1 && got.stats.technique !== 'off', JSON.stringify(got.stats));
    assert.deepEqual([got.alive, got.errors], [false, []]), assert.match(got.typo, /lowr.*lower/);
  });
  test('terrain has the heights that it was given, also for physics, and can be dug', async () => {
    const got = await run(async () => {
      const { renderer, errors, floor } = await open(), { createWorld } = await import('./lib/physics.js'), n = 65, height = (x, z) => 2 * Math.sin(x * 0.2) * Math.cos(z * 0.15);
      floor.remove(), renderer.start(), await renderer.ready;
      const ground = await renderer.createTerrain({ columns: n, rows: n, metres: Float32Array.from({ length: n * n }, (_, i) => height(i % n, Math.floor(i / n))), origin: [-32, 0, -32], material: { base: [0.3, 0.5, 0.2, 1] } });
      renderer.camera.position = [0, 12, 24], renderer.camera.target = [0, 0, 0], await wait(500);
      const world = await createWorld(), hit = (world.add({ heights: ground.heights(), columns: n, rows: n, spacing: ground.spacing }, { position: ground.origin, motion: 'still' }), world.ray([5, 20, -7], [0, -40, 0]));
      const out = { height: [ground.height(5, -7), height(37, 25)], ray: ground.raycast([5, 20, -7], [0, -1, 0]).position[1], physics: hit.at[1], outside: ground.height(99, 0), seen: renderer.raycast([5, 20, -7], [0, -1, 0]).object === ground.object };
      ground.edit(30, 30, 5, 5, new Float32Array(25).fill(-3)), out.dug = ground.height(0, 0), out.wrong = await refusal(() => ground.edit(62, 62, 9, 9, new Float32Array(81)));
      ground.remove(), out.left = [ground.alive, renderer.objects.length], out.errors = errors;
      await renderer.dispose();
      return out;
    });
    near(got.height[0], got.height[1], 1e-3), near(got.ray, got.height[1], 1e-3), near(got.physics, got.height[1], 0.01), near(got.dug, -3, 1e-3);
    assert.deepEqual([got.outside, got.seen, got.left, got.errors], [null, true, [false, 0], []]), assert.match(got.wrong, /outside/);
  });
  test('a robot moves by its graph, and the profiler and the memory list tell of it', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open({ trackMemory: true }), { createGraph } = await import('./lib/animation.js'), model = await renderer.load('./robot.glb'), object = renderer.spawn(model);
      const clip = (name) => model.clips.find((one) => one.name.toLowerCase().includes(name)).name, graph = await createGraph(model, { parameters: [{ name: 'speed' }], layers: [{ name: 'body', states: [{ name: 'move', x: 'speed', samples: [{ clip: clip('idle'), at: 0 }, { clip: clip('walk'), at: 1 }] }] }] }), hero = graph.animator();
      const places = [], all = () => model.joints.map((joint) => object.joint(joint).position);
      renderer.profiler.start();
      renderer.start((seconds) => renderer.profiler.measure('Move', () => { hero.set('speed', 1).update(seconds).apply(object), renderer.profiler.count('Robots', 1); }));
      await renderer.ready;
      for (let i = 0; i < 8; ++i) await wait(110), places.push(all());
      const report = renderer.profiler.report(), memory = renderer.memory(), out = { apart: Math.max(...places.flatMap((now) => now.map((p, joint) => Math.hypot(...p.map((x, i) => x - places[0][joint][i]))))), frames: report.frames, game: report.game.map((one) => one.name), robots: report.counters.Robots, trace: JSON.parse(renderer.profiler.trace()).traceEvents?.length ?? 0, csv: renderer.profiler.csv().split('\\n')[0], tracked: memory.tracked, bytes: memory.bytes, uses: memory.uses.length };
      renderer.profiler.stop(), out.errors = errors, await renderer.dispose();
      return out;
    });
    assert.ok(got.apart > 0.01, `A joint moves: ${got.apart}`), assert.ok(got.frames > 20 && got.game.includes('Move') && got.robots > 0 && got.trace > 100, JSON.stringify(got));
    assert.match(got.csv, /^frame,ms,.*Robots/), assert.ok(got.tracked && got.bytes > 1e7 && got.uses > 5), assert.deepEqual(got.errors, []);
  });
  test('rain wets the ground, stays off what is dry by choice, and turns to snow', async () => {
    const got = await run(async () => {
      const { renderer, errors, floor } = await open({ pipeline: { openSky: true, weather: true } }), { weather, openSky, groundWater } = renderer.effects, out = {};
      renderer.camera.position = [0, 3, 6], renderer.camera.target = [0, 0, 0];
      openSky.tier = 'low', openSky.sun = [0.3, 0.8, 0.4], renderer.skyFollowsWeather = true;
      let clock = 0, pace = 0;
      renderer.start((seconds) => { weather.seconds = clock += seconds, renderer.settleGround(seconds * pace); });
      await renderer.ready, await wait(800);
      const state = () => renderer.stats.weather, until = async (done) => { for (let i = 0; i < 100 && !done(); ++i) await wait(100); return done(); };
      // Clouds are worked out over many frames, and a slow machine draws few: wait until the ground looks the same for a second.
      const settled = async () => {
        let last = -99, now = await light(200, 250, 240, 80);
        for (let same = 0, i = 0; i < 80 && (same < 4 || renderer.stats.openSky.cloudsComing); ++i) await wait(250), last = now, now = await light(200, 250, 240, 80), same = Math.abs(now - last) < 1.5 ? same + 1 : 0;
        return now;
      };
      out.dry = [state().drops, state().bytes < 1000, state().reason, renderer.inspectWeather().length], out.driest = groundWater.wetness;
      weather.precipitation = 10, weather.temperature = 12, weather.wind = [3, 1], pace = 60;
      out.falls = await until(() => state().drops > 1000 && state().sheltered), out.wet = await until(() => groundWater.wetness > 0.9), out.numbers = state().numbers.visibility;
      renderer.effects.exposure.mode = 'manual', pace = 0, groundWater.puddles = 0;
      const soaked = out.soaked = await settled();
      floor.weathers = false, out.kept = await settled() - soaked, floor.weathers = true;
      weather.temperature = -4, pace = 600, out.snows = await until(() => groundWater.snowWater > 5), pace = 0, out.white = await settled() - soaked;
      weather.precipitation = 0, await wait(700), out.after = state().drops;
      out.wrong = await refusal(() => { renderer.settleGround(-1); }), out.errors = errors;
      await renderer.dispose();
      return out;
    });
    console.log('weather', JSON.stringify(got));
    assert.deepEqual([got.dry, got.driest], [[0, true, '', 0], 0]);
    assert.ok(got.falls && got.wet && got.snows && got.after === 0, JSON.stringify(got));
    assert.ok(got.numbers > 1000 && got.numbers < 20000, `one sees ${got.numbers} m in heavy rain`);
    assert.ok(got.kept > 3, `a dry floor is brighter than a soaked one by ${got.kept}`), assert.ok(got.white > 15, `snow is brighter by ${got.white}`);
    assert.match(got.wrong, /^option: settleGround/), assert.deepEqual(got.errors, []);
  });
  test('one sky with its weather becomes another', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open({ pipeline: { openSky: true, weather: true } }), { effects } = renderer, out = {};
      const fair = { sky: { sun: [0.6, 0.6, 0], clouds: { cover: 0.3 } } }, wet = { sky: { sun: [0, 0.6, 0.6] }, weather: { temperature: 9, precipitation: 20 }, ground: { wetness: 1, puddles: 0.5 } };
      effects.openSky.tier = 'low', renderer.skyFollowsWeather = true;
      renderer.start((seconds) => { effects.weather.seconds = effects.openSky.time += seconds; });
      await renderer.ready;
      const at = (...shares) => {
        effects.openSky.time = effects.weather.seconds = 7;
        renderer.blendSky(fair, wet, ...shares);
        const { openSky: { sun, clouds, tier, time }, weather: { precipitation, seconds }, groundWater: { wetness, puddles } } = effects;
        return { up: [...sun], cover: clouds.cover, precipitation, wetness, puddles, kept: [tier, time, seconds] };
      };
      out.first = at(0), out.half = at(0.5), out.clouds = at(0.9, 0.1), out.last = at(1), out.follows = renderer.skyFollowsWeather;
      await wait(700), out.drops = renderer.stats.weather.drops, out.said = renderer.inspectWeather();
      out.wrong = await refusal(() => { renderer.blendSky(fair, wet, 1.2); }), out.errors = errors;
      await renderer.dispose();
      return out;
    });
    console.log('blend', JSON.stringify(got));
    const { first, half, clouds, last } = got;
    near(first.cover, 0.3, 1e-6), assert.deepEqual([first.precipitation, first.wetness, last.precipitation, last.wetness, last.puddles], [0, 0, 20, 1, 0.5]);
    assert.ok(last.cover > 0.9, `rain closes the clouds, and ${last.cover} of the sky has one`); // The weather asked for them.
    assert.ok(half.cover > first.cover && half.cover < last.cover && half.precipitation > 0 && half.precipitation < 20 && half.up[0] > 0.3 && half.up[2] > 0.3, JSON.stringify(half));
    assert.ok(clouds.cover > half.cover && clouds.precipitation < half.precipitation, 'the clouds can go ahead of the rain');
    for (const { kept } of [first, half, clouds, last]) assert.deepEqual(kept, ['low', 7, 7]);
    assert.ok(got.drops > 1000 && !got.follows), assert.deepEqual([got.said, got.errors], [[], []]), assert.match(got.wrong, /^option: blendSky/);
  });
  test('a face smiles, speaks and looks, and hair follows the head', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open({ lighting: { radiance: [0, 0, 0], clear: [0, 0, 0, 1] }, effects: { environmentScale: 0, exposure: { mode: 'manual' } } });
      const model = await renderer.load('./puppet.glb'), hero = renderer.spawn(model), other = renderer.spawn(model, { position: [40, 0, 0] }), side = () => light(370, 100, 50, 50), top = () => light(300, 52, 40, 26);
      let words = null, turning = 0;
      renderer.start((seconds) => { if (words) hero.face.mouth(words); hero.rotation = [0, Math.sin(turning / 2), 0, Math.cos(turning / 2)]; });
      await renderer.ready;
      hero.face.blinking.every = 0, hero.face.gaze.restless = 0;
      const facing = (name) => { const [x, y, z, w] = hero.joint(name).rotation; return 2 * (x * z + w * y); };
      const out = { names: hero.face.names, joints: model.joints.length }; await wait(400);
      out.side = [await side()], out.top = [await top()];
      hero.face.set('mouthSmile', 1, 0.1), await wait(500), out.side.push(await side()), out.smile = [hero.face.amount('mouthSmileLeft'), other.face.amount('mouthSmileLeft')];
      hero.face.clear(0.1), words = new Float32Array(15), words[10] = 1, await wait(500), out.side.push(await side()), out.top.push(await top());
      words = null, await wait(500), out.top.push(await top());
      hero.face.look([10, 1.6, 10]), await wait(1500), out.head = facing('head'), out.eye = facing('eye.L'), out.looking = hero.face.looking;
      hero.face.lookAhead(), await wait(1200), out.ahead = facing('head');
      const swing = hero.swing([{ joint: 'hair.1', collides: false }]), hangs = hero.joint('hair.3').position; await wait(300);
      out.chains = swing.chains, out.rest = Math.hypot(...hero.joint('hair.3').position.map((x, i) => x - hangs[i]));
      swing.wind = [6, 0, 0], await wait(900), out.blown = hero.joint('hair.3').position[0] - hangs[0], out.wind = swing.wind, out.air = [swing.air, (swing.air = 0, swing.air)];
      out.typo = [await refusal(() => hero.face.set('mouthSmyle', 1)), await refusal(() => hero.swing([{ joint: 'hair1' }])), await refusal(() => hero.face.mouth([1, 2])), await refusal(() => renderer.spawn(renderer.createShape('box')).face)];
      hero.setFace({ expressions: { proud: { mouthSmileLeft: 0.5 } }, neck: null }), hero.face.set('proud', 1, 0), await wait(200), out.proud = hero.face.amount('proud');
      hero.remove(), out.gone = await refusal(() => hero.face.blink()), out.errors = errors;
      await renderer.dispose();
      return out;
    });
    assert.deepEqual([got.names.includes('mouthSmileLeft'), got.joints, got.smile, got.looking, got.chains, got.wind, got.air, got.proud, got.errors], [true, 8, [1, 0], true, 1, [6, 0, 0], [1.6, 0], 1, []], JSON.stringify(got));
    assert.ok(got.side[1] > got.side[0] + 40 && got.side[2] < got.side[0] + 10, `The smile shows and goes: ${got.side}`), assert.ok(got.top[1] > got.top[0] + 40 && got.top[2] < got.top[0] + 10, `The mouth opens and shuts: ${got.top}`);
    assert.ok(got.head > 0.1 && got.eye > got.head + 0.1 && Math.abs(got.ahead) < 0.03, `The eyes go further than the head: ${got.head}, ${got.eye}, ${got.ahead}`);
    assert.ok(got.rest < 0.02 && got.blown > 0.05, `The hair hangs and blows: ${got.rest}, ${got.blown}`);
    assert.match(got.typo[0], /mouthSmile/), assert.match(got.typo[1], /hair\.1/), assert.match(got.typo[2], /15 numbers/), assert.match(got.typo[3], /joints|animated|skeleton/i), assert.match(got.gone, /^removed/), assert.deepEqual(logs, []);
  });
  test('particles, debug shapes and picture layers draw, and a ray passes what is not pickable', async () => {
    const got = await run(async () => {
      const { renderer, errors, floor } = await open({ lighting: { radiance: [0.02, 0.02, 0.03], clear: [0, 0, 0, 1] }, effects: { environmentScale: 0.02 } }), { createParticles } = await import('./lib/particles.js'), particles = await createParticles(renderer);
      let each = () => {};
      renderer.start((seconds) => { each(), particles.update(seconds); });
      await renderer.ready, await wait(500);
      const middle = () => light(270, 130, 100, 100), out = { dark: await middle() }, start = performance.now();
      const until = async (done) => { let now; for (let i = 0; i < 40 && !done(now = await middle()); ++i) await wait(100); return now; }; // What draws for the first time loads its shaders.
      each = () => renderer.debug.sphere([0, 1, 0], 0.8, { fill: 1, color: [1, 1, 1] }), out.debug = await until((now) => now > out.dark + 15), out.took = Math.round(performance.now() - start), each = () => {}, await wait(200), out.none = await middle();
      const glow = await particles.plume({ count: 200, origin: [0, 0.6, 0], radius: 0.4, brightness: 4, keys: [{ at: 0, color: [1, 0.6, 0.2, 1], size: 0.4 }] });
      await wait(400), out.glow = await middle(), glow.remove();
      renderer.effects.finish.layer = 'normals', out.layer = await until((now) => now > out.dark + 60), renderer.effects.finish.layer = 'finished';
      const down = () => renderer.raycast([0, 5, 0], [0, -1, 0])?.object === floor;
      out.picks = [down(), (floor.pickable = false, down()), (floor.pickable = true, down())], out.errors = errors;
      await renderer.dispose();
      return out;
    });
    for (const part of ['debug', 'glow', 'layer']) assert.ok(got[part] > got.dark + 15, `${part}: ${JSON.stringify(got)}`);
    console.log('debug took', got.took), near(got.none, got.dark, 5), assert.deepEqual([got.picks, got.errors], [[true, false, true], []]);
  });
});
