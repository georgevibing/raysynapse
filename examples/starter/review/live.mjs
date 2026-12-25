// SPDX-License-Identifier: MIT
// Saves files in a project while ./dev runs and checks what the running game did with each.
//   node examples/starter/review/live.mjs <new project folder> [--web] [--out <folder>] [--budget <seconds>]
// It creates the project, starts ./dev, then saves game.json, models, the level, a sound, a shader and C++,
// good and broken. Every save must end as expected, and a save the game can take must reach the screen
// within the budget, 2 seconds unless given. --web needs Playwright. Set STARTER_PLAYWRIGHT to
// its folder if it is not installed here. With --out the browser run saves a picture per step.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { copyFileSync, mkdirSync, readFileSync, unlinkSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { createProject } from '../create.mjs';

const { values: options, positionals } = parseArgs({ allowPositionals: true,
  options: { web: { type: 'boolean' }, out: { type: 'string' }, budget: { type: 'string', default: '2' }, port: { type: 'string', default: '8431' } } });
if (positionals.length !== 1) throw Error('Name one new folder for the project. See the top of this file.');
const project = resolve(positionals[0]), budget = Number(options.budget);
const require = createRequire(import.meta.url);
const { Document, NodeIO } = await import('@gltf-transform/core');
const { KHRMaterialsTransmission } = await import('@gltf-transform/extensions');
const { PNG } = (await import('pngjs')).default;
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
if (options.out) mkdirSync(options.out, { recursive: true });

createProject(project);
const original = readFileSync(join(project, 'models/robot.glb'));
const yard = readFileSync(join(project, 'levels/yard.glb'));
const { KHRLightsPunctual } = await import('@gltf-transform/extensions');
// The level as Blender would save it again: a crate moved and the lamps brighter.
async function level(change) {
  const io = new NodeIO().registerExtensions([KHRLightsPunctual]), doc = await io.readBinary(new Uint8Array(yard));
  change(doc.getRoot());
  writeFileSync(join(project, 'levels/yard.glb'), await io.writeBinary(doc));
}

// A box with a checked texture and a clip that lifts it, for the texture and clip saves. With
// glass, its material lets 90% through (KHR_materials_transmission), the first lobe in the scene.
async function crate(path, { light = [250, 240, 200], dark = [70, 76, 88], lift = 0.3, glass = false } = {}) {
  const doc = new Document(), buffer = doc.createBuffer();
  const array = (type, data) => doc.createAccessor().setType(type).setArray(data).setBuffer(buffer);
  const image = new PNG({ width: 8, height: 8 });
  for (let i = 0; i < 64; ++i) image.data.set([...((i + (i >> 3)) % 2 ? light : dark), 255], i * 4);
  const material = doc.createMaterial('Paint').setRoughnessFactor(0.7).setMetallicFactor(0)
    .setBaseColorTexture(doc.createTexture('checks').setMimeType('image/png').setImage(PNG.sync.write(image)));
  const position = [], normal = [], uv = [], index = [];
  for (const [n, a, b] of [[[1, 0, 0], [0, 0, -1], [0, 1, 0]], [[-1, 0, 0], [0, 0, 1], [0, 1, 0]], [[0, 0, 1], [1, 0, 0], [0, 1, 0]],
    [[0, 0, -1], [-1, 0, 0], [0, 1, 0]], [[0, 1, 0], [1, 0, 0], [0, 0, -1]], [[0, -1, 0], [1, 0, 0], [0, 0, 1]]]) {
    const base = position.length / 3;
    for (const [s, t] of [[-1, -1], [1, -1], [1, 1], [-1, 1]]) {
      position.push(...[0, 1, 2].map((k) => (n[k] + a[k] * s + b[k] * t) * 0.5 + (k === 1 ? 0.5 : 0)));
      normal.push(...n);
      uv.push((s + 1) / 2, (1 - t) / 2);
    }
    index.push(base, base + 1, base + 2, base, base + 2, base + 3);
  }
  const mesh = doc.createMesh('Crate').addPrimitive(doc.createPrimitive().setMaterial(material).setIndices(array('SCALAR', new Uint16Array(index)))
    .setAttribute('POSITION', array('VEC3', new Float32Array(position))).setAttribute('NORMAL', array('VEC3', new Float32Array(normal)))
    .setAttribute('TEXCOORD_0', array('VEC2', new Float32Array(uv))));
  if (glass)
    material.setExtension('KHR_materials_transmission', doc.createExtension(KHRMaterialsTransmission)
      .createTransmission().setTransmissionFactor(0.9));
  const node = doc.createNode('Crate').setMesh(mesh);
  doc.createScene().addChild(node);
  const sampler = doc.createAnimationSampler().setInput(array('SCALAR', new Float32Array([0, 1, 2]))).setOutput(array('VEC3', new Float32Array([0, 0, 0, 0, lift, 0, 0, 0, 0])));
  doc.createAnimation('Bob').addSampler(sampler).addChannel(doc.createAnimationChannel().setTargetNode(node).setTargetPath('translation').setSampler(sampler));
  await new NodeIO().registerExtensions([KHRMaterialsTransmission]).write(path, doc);
}
async function robot(change) {
  const io = new NodeIO(), doc = await io.readBinary(new Uint8Array(original));
  change(doc.getRoot());
  writeFileSync(join(project, 'models/robot.glb'), await io.writeBinary(doc));
}
const edit = (file, change) => {
  const before = readFileSync(join(project, file), 'utf8'), after = change(before);
  assert.notEqual(after, before, `The check no longer finds its line in ${file}`);
  writeFileSync(join(project, file), after);
};
const json = (change) => edit('game.json', (text) => {
  const game = JSON.parse(text);
  change(game);
  return JSON.stringify(game, null, 2) + '\n';
});

// Each step saves something and names how the session must answer.
const updated = /On screen ([\d.]+) s after the save/, restarted = /Playing again ([\d.]+) s after the save/;
const refused = (reason) => new RegExp(`(?:${reason})[^]*keeps (?:what it had|running as it was)`);
const steps = [
  ['Sun, sky and a line of text in game.json', updated, () => json((game) => {
    game.scene.sun.light = [4.5, 2.2, 1.2];
    game.scene.sky = [0.55, 0.3, 0.25];
    game.text[0].words = 'Saved while playing';
    game.text[0].at = [60, 140];
  })],
  ['A material value in game.json', updated, () => json((game) => { game.materials = { 'robot.glb': { Shell: { colour: [0.1, 0.6, 0.9], roughness: 0.3 } } }; })],
  ['A material name the model does not have', refused('no material named "Hull"'), () => json((game) => { game.materials['robot.glb'].Hull = { roughness: 1 }; })],
  ['A misspelt setting in game.json', refused('no setting named "objekts"'), () => json((game) => {
    delete game.materials['robot.glb'].Hull;
    game.scene.objekts = [];
  })],
  ['game.json corrected', updated, () => json((game) => { delete game.scene.objekts; })],
  // The clip exists, so the import passes. The game would stop at the first step without the check.
  ['An action name with a typing mistake', refused('plays "walk" on robot\\.glb'), () => json((game) => { game.player.actions = { idle: 'Idle', walkk: 'Walk' }; })],
  ['The action name corrected', updated, () => json((game) => { game.player.actions = { idle: 'Idle', walk: 'Walk' }; })],
  ['The player model with another colour', updated, () => robot((file) => file.listMaterials().find((material) => material.getName() === 'Cream').setBaseColorFactor([0.8, 0.1, 0.5, 1]))],
  ['A damaged model', refused('could not be imported'), () => writeFileSync(join(project, 'models/robot.glb'), original.subarray(0, 3000))],
  ['The Walk clip renamed to Pace', refused('no clip named "Walk"'), () => robot((file) => file.listAnimations().find((clip) => clip.getName() === 'Walk').setName('Pace'))],
  ['The good model again', updated, () => writeFileSync(join(project, 'models/robot.glb'), original)],
  ['The level with a crate moved and brighter lamps', updated, () => level((root) => {
    root.listNodes().find((node) => node.getName() === 'Crate.000').setTranslation([-1.5, 0, 1]);
    for (const node of root.listNodes()) if (node.getExtension('KHR_lights_punctual')?.getType() === 'point') node.getExtension('KHR_lights_punctual').setIntensity(40);
  })],
  ['A damaged level', refused('levels/yard\\.glb was not imported'), () => writeFileSync(join(project, 'levels/yard.glb'), yard.subarray(0, 900))],
  ['A level with a spot cone Blender cannot make', refused('spot "Gate spot" has an inner cone'), () => level((root) => {
    root.listNodes().find((node) => node.getName() === 'Gate spot').getExtension('KHR_lights_punctual').setInnerConeAngle(0.6);
  })],
  ['The good level again', updated, () => writeFileSync(join(project, 'levels/yard.glb'), yard)],
  ['A new model with a texture and a clip, placed twice', updated, async () => {
    await crate(join(project, 'models/crate.glb'));
    json((game) => { game.scene.objects = [{ model: 'crate.glb', at: [-2, 0, -1], size: 1 }, { model: 'crate.glb', at: [2.5, 0, -2], turn: 30, size: 2 }]; });
  }],
  ['Its texture repainted', updated, () => crate(join(project, 'models/crate.glb'), { light: [230, 60, 60], dark: [250, 240, 200] })],
  ['Its clip lifted higher', updated, () => crate(join(project, 'models/crate.glb'), { light: [230, 60, 60], dark: [250, 240, 200], lift: 1.2 })],
  ['One crate moved', updated, () => json((game) => { game.scene.objects[0].at = [-3.5, 0, 0.5]; })],
  ['The crates removed', updated, () => {
    json((game) => { game.scene.objects = []; });
    unlinkSync(join(project, 'models/crate.glb'));
  }],
  ['A new greeting after removal', updated, () => json((game) => { game.text[0].words = 'Clear path'; })],
  // The first lobed material turns Quality::lobes on: the game starts the renderer again.
  ['A glass crate, the first lobed model', updated, async () => {
    await crate(join(project, 'models/glass.glb'), { glass: true });
    json((game) => { game.scene.objects = [{ model: 'glass.glb', at: [1.5, 0, -1.5], size: 1.2 }]; });
  }],
  ['A sound', updated, () => copyFileSync(join(project, 'sounds/copy.wav'), join(project, 'sounds/look.wav'))],
  ['A surface shader', updated, () => edit('shaders/toon.slang', (text) => text.replace('return s.color * (stepped', 'return float3(0.2, 1.0, 0.3) * (stepped'))],
  ['A shader that does not compile', refused('toon\\.slang'), () => edit('shaders/toon.slang', (text) => text + '\nthis is not slang;\n')],
  ['The shader corrected', updated, () => edit('shaders/toon.slang', (text) => text.replace('\nthis is not slang;\n', ''))],
  ['A shader that moves vertices', updated, () => edit('shaders/wobble.slang', (text) => text.replace('(.5 + .5 * sin(phase))', '(.2 + .8 * sin(phase))'))],
  ['C++ that draws every model with the toon shader', restarted, () => edit('main.cpp', (text) => text.replace('looks::apply(material, look,', 'looks::apply(material, looks::toon,'))],
  ['C++ that does not build', refused('oops'), () => edit('main.cpp', (text) => text.replace('time += seconds;', 'time += seconds; oops;'))],
  ['C++ corrected', restarted, () => edit('main.cpp', (text) => text.replace(' oops;', ''))],
];

let text = '', browser = null, page = null, failed = 0;
const session = spawn(process.execPath, ['dev.mjs', ...(options.web ? ['--web', '--port', options.port] : [])], { cwd: project, stdio: ['ignore', 'pipe', 'pipe'] });
for (const stream of [session.stdout, session.stderr]) stream.on('data', (part) => { text += part; process.stdout.write(part); });
const until = async (pattern, from, limit) => {
  for (const start = Date.now(); Date.now() - start < limit; await sleep(20)) {
    const match = text.slice(from).match(pattern);
    if (match) return match;
    if (session.exitCode !== null) throw Error('./dev stopped.');
  }
  throw Error(`Nothing matched ${pattern} in time.`);
};
const picture = async (name) => {
  if (!page || !options.out) return;
  await page.waitForTimeout(300);
  await page.screenshot({ path: join(options.out, name + '.png') });
};
const rows = [];
try {
  await until(/Save a model, a shader, a sound or game\.json/, 0, 1200000); // The first build compiles the renderer.
  if (options.web) {
    const playwright = (() => {
      for (const id of [process.env.STARTER_PLAYWRIGHT, '@playwright/test', 'playwright'].filter(Boolean)) {
        try {
          return require(id);
        } catch { /* Try the next. */ }
      }
      throw Error('Install Playwright or set STARTER_PLAYWRIGHT to its folder.');
    })();
    browser = await playwright.chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu'] });
    page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    page.on('pageerror', (error) => { console.log('The page reported', error.message); ++failed; });
    page.on('response', (response) => {
      if (response.status() >= 400 && response.url().includes('.pack')) {
        console.error('Could not reload a pack', response.url(), response.status());
        ++failed;
      }
    });
    await page.goto(`http://127.0.0.1:${options.port}/`);
    await page.waitForFunction(() => globalThis.game?.state === 'playing', null, { timeout: 120000 });
  }
  await sleep(1500);
  await picture('00-start');
  for (const [index, [label, expect, save]] of steps.entries()) {
    if (page && label.startsWith('A new model')) {
      await page.keyboard.down('Space');
      await page.waitForTimeout(100);
      await page.keyboard.up('Space');
      await page.keyboard.down('KeyD');
      await page.waitForTimeout(500);
      await page.keyboard.up('KeyD');
      await picture('spawn');
    }
    if (page && label.startsWith('A shader that moves')) {
      await page.keyboard.press('Digit3'); // The dissolve, then the wobble.
      await page.waitForTimeout(100);
      await page.keyboard.press('Digit3');
      await picture('wobble');
    }
    // A level save keeps the player where it is. The browser reports it.
    const where = async () => (await page.evaluate(() => globalThis.game.snapshot())).objects.find((object) => object.name === 'player').position;
    const before = page && label.includes('level') ? await where() : null;
    const mark = text.length;
    await save();
    let outcome = 'as expected', time = null;
    try {
      // Whatever the session says first decides the step.
      const said = await until(/On screen [\d.]+ s|Playing again [\d.]+ s|keeps (?:what it had|running as it was)|did not answer|did not come back|did not start/, mark, 120000);
      await sleep(50);
      const match = text.slice(mark).match(expect);
      if (!match) outcome = `UNEXPECTED: ${said[0]}`;
      else if (match[1]) {
        time = Number(match[1]);
        if (expect === updated && time > budget) outcome = `SLOW: over ${budget} s`;
      }
    } catch (error) {
      outcome = `UNEXPECTED: ${error.message}`;
    }
    if (before && outcome === 'as expected') {
      await sleep(300);
      const after = await where();
      if (after.some((x, i) => Math.abs(x - before[i]) > 1e-3)) outcome = `MOVED: the player went from ${before} to ${after}`;
    }
    if (outcome !== 'as expected') ++failed;
    rows.push({ label, time, outcome });
    await picture(String(index + 1).padStart(2, '0'));
    if (page && label.startsWith('A new greeting')) {
      // A new document must replay the current scene without requesting the deleted pack.
      await page.reload();
      await page.waitForFunction(() => globalThis.game?.state === 'playing', null, { timeout: 30000 });
      await picture('reopen');
    }
  }
} finally {
  await browser?.close();
  // Stop only what this check started: the session and the game it launched.
  if (process.platform === 'win32') spawnSync('taskkill', ['/pid', String(session.pid), '/t', '/f'], { stdio: 'ignore' });
  else session.kill('SIGINT');
}
console.log(`\n${options.web ? 'Browser' : 'Windows'} player, seconds from save to screen`);
for (const row of rows) console.log(`${row.time === null ? '    -' : row.time.toFixed(1).padStart(5)}  ${row.label}${row.outcome === 'as expected' ? '' : '  ' + row.outcome}`);
if (rows.length !== steps.length || failed) {
  console.error(`\n${failed || 'Some'} step(s) did not go as expected.`);
  process.exitCode = 1;
} else console.log(`\nAll ${steps.length} saves went as expected.`);
