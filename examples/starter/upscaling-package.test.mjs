// SPDX-License-Identifier: MIT
// Optional portable shader distribution. Invented payloads; no server or build.
import assert from 'node:assert/strict';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { test } from 'node:test';
import { pathToFileURL } from 'node:url';
import { copyUpscalingShaders, packageWeb } from './package.mjs';
import { cutProgram, sameAfterPacking, shortNames, unpackGroup } from '../../packages/raysynapse/pack-shaders.mjs';
import { core } from '../../raysynapse/device/pack-upscaling.mjs';

const temporary = (t) => {
  const folder = realpathSync(mkdtempSync(join(tmpdir(), 'upscaling-package-')));
  t.after(() => rmSync(folder, { recursive: true, force: true, maxRetries: 5 }));
  return folder;
};

const marker = "Module['raysynapseUpscalePackedFormat'] = 2;";
const coreNames = () => [...core];

function portable(t, supported = true) {
  const project = temporary(t), built = join(project, 'out/web/player'), group = join(built, 'upscaling');
  mkdirSync(group, { recursive: true });
  const notice = 'Invented test notice. Copyright (C) 2026 Advanced Micro Devices, Inc.';
  const common = 'struct Sample_0 { value: f32, }; fn first_0(x_0: f32) -> f32 { let y_1 = x_0 + 1.0; return y_1; }';
  const compute = common + '@compute @workgroup_size(1) fn main() { let x_2 = first_0(2.0); }';
  const data = { format: 1, notice, files: Object.fromEntries(coreNames().map((name) => [name, compute])) };
  data.files['upscale-camera-scene.wgsl'] = common + '@fragment fn main() -> @location(0) vec4<f32> { return vec4<f32>(first_0(1.0)); }';
  data.files['upscale-camera-grid-scene.wgsl'] = common + '@fragment fn main() -> @location(0) vec4<f32> { return vec4<f32>(first_0(3.0) * 2.0); }';
  for (const [name, text] of [['index.html', '<html></html>'], ['game.js', supported ? marker : 'invented'], ['game.wasm', 'invented'], ['game.data', 'unchanged ordinary shader data']])
    writeFileSync(join(built, name), text);
  writeFileSync(join(group, 'shaders.json'), JSON.stringify(data));
  writeFileSync(join(group, 'NOTICE.txt'), notice);
  return { project, built, group, data };
}

test('portable browser shaders and notice survive packaging, incomplete payload preserves the last package', (t) => {
  const project = temporary(t), built = join(project, 'out/web/player'), group = join(built, 'upscaling');
  mkdirSync(group, { recursive: true });
  for (const name of ['index.html', 'game.js', 'game.wasm']) writeFileSync(join(built, name), name === 'index.html' ? '<html></html>' : 'invented');
  const notice = 'Invented test notice. Copyright (C) 2026 Advanced Micro Devices, Inc.';
  const names = [...coreNames(), 'upscale-camera-scene.wgsl', 'upscale-camera-blend-scene-lobes_1.wgsl'];
  const data = { format: 1, notice, files: Object.fromEntries(names.map((name) => [name, '// invented test shader'])) };
  writeFileSync(join(group, 'shaders.json'), JSON.stringify(data));
  writeFileSync(join(group, 'NOTICE.txt'), notice);
  writeFileSync(join(group, 'unrelated.dll'), 'invented forbidden leftover');
  const made = packageWeb(project, 'Portable Game'), zip = readFileSync(made.archive);
  assert.deepEqual(readdirSync(join(made.folder, 'upscaling')).sort(), ['NOTICE.txt', 'shaders.json']);
  assert.deepEqual(JSON.parse(readFileSync(join(made.folder, 'upscaling/shaders.json'), 'utf8')), data);
  assert.equal(readFileSync(join(made.folder, 'upscaling/NOTICE.txt'), 'utf8'), notice);
  delete data.files['fsr31-accumulate-wide.wgsl'];
  writeFileSync(join(group, 'shaders.json'), JSON.stringify(data));
  assert.throws(() => packageWeb(project, 'Portable Game'), /complete program set/);
  assert.deepEqual(readFileSync(made.archive), zip);
  assert(readFileSync(join(made.folder, 'upscaling/shaders.json'), 'utf8').includes('fsr31-accumulate-wide.wgsl'));
  rmSync(join(group, 'NOTICE.txt'));
  assert.throws(() => packageWeb(project, 'Portable Game'), /NOTICE.txt/);
  assert.deepEqual(readFileSync(made.archive), zip);
});

test('missing referenced portable group fails and an absent option removes stale site payload', (t) => {
  const project = temporary(t), built = join(project, 'player'), site = join(project, 'site');
  mkdirSync(built); mkdirSync(join(site, 'upscaling'), { recursive: true });
  writeFileSync(join(site, 'upscaling/stale'), 'old');
  assert.equal(copyUpscalingShaders(built, site), false);
  assert(!existsSync(join(site, 'upscaling')));
  writeFileSync(join(built, 'viewer.js'), 'fetch("upscaling/shaders.json")');
  assert.throws(() => copyUpscalingShaders(built, site), /folder with the portable shaders/);
  rmSync(join(built, 'viewer.js'));
  assert.throws(() => copyUpscalingShaders(built, site, { required: true }), /folder with the portable shaders/);
  writeFileSync(join(project, 'CMakeCache.txt'), 'GAME_UPSCALING:BOOL=ON\n');
  assert.throws(() => copyUpscalingShaders(built, site), /folder with the portable shaders/);
  writeFileSync(join(project, 'CMakeCache.txt'), 'GAME_UPSCALING:BOOL=OFF\n');
  mkdirSync(join(built, 'upscaling'));
  writeFileSync(join(built, 'upscaling/shaders.json'), 'stale output from an earlier ON build');
  assert.equal(copyUpscalingShaders(built, site), false, 'a completed OFF build omits stale optional output');
  writeFileSync(join(built, 'viewer.js'), 'fetch("upscaling/shaders.json")');
  assert.throws(() => copyUpscalingShaders(built, site), /NOTICE.txt/, 'the actual compiled loader wins over an edited cache');
});

test('a compatible player packs optional declarations without a base group or changes to its programs', (t) => {
  const f = portable(t), original = readFileSync(join(f.group, 'shaders.json'));
  const made = packageWeb(f.project, 'Packed Game'), packed = JSON.parse(readFileSync(join(made.folder, 'upscaling/shaders.json'), 'utf8'));
  assert.equal(packed.format, 2);
  assert.equal(packed.notice, f.data.notice);
  assert.deepEqual(packed.shared, [], 'no ordinary or external base group is needed');
  assert.deepEqual(packed.files, Object.keys(f.data.files));
  const names = shortNames([Object.entries(f.data.files).flatMap(([name, text]) => cutProgram(name, text)[1]).join('\n')]);
  for (const [name, text] of unpackGroup(packed)) assert(sameAfterPacking(f.data.files[name], text, names), name);
  assert(JSON.stringify(packed).length < original.length, 'shared declarations are stored once');
  assert.deepEqual(readFileSync(join(f.group, 'shaders.json')), original, 'the build output stays unchanged');
  for (const name of ['game.js', 'game.data']) assert.deepEqual(readFileSync(join(made.folder, name)), readFileSync(join(f.built, name)), name);
  assert.deepEqual(readFileSync(join(made.folder, 'upscaling/NOTICE.txt')), readFileSync(join(f.group, 'NOTICE.txt')));
});

test('an older compiled loader keeps the exact compatible raw group', (t) => {
  const f = portable(t, false), original = readFileSync(join(f.group, 'shaders.json'));
  for (const script of ['invented', marker.replace('= 2', '= 1'), marker.replace('= 2', '= 20'), marker.replace('= 2', "= '2'")]) {
    writeFileSync(join(f.built, 'game.js'), script);
    const made = packageWeb(f.project, 'Older Game');
    assert.deepEqual(readFileSync(join(made.folder, 'upscaling/shaders.json')), original);
  }
});

test('a packing error or mismatched notice preserves the last complete package', (t) => {
  const f = portable(t), made = packageWeb(f.project, 'Last Game'), archive = readFileSync(made.archive), group = readFileSync(join(made.folder, 'upscaling/shaders.json'));
  const file = join(f.group, 'shaders.json');
  f.data.files['upscale-camera-scene.wgsl'] += ' fn missingBrace() {';
  writeFileSync(file, JSON.stringify(f.data));
  assert.throws(() => packageWeb(f.project, 'Last Game'), /could not pack portable shaders.*brace/i);
  f.data.notice += ' changed';
  writeFileSync(file, JSON.stringify(f.data));
  assert.throws(() => packageWeb(f.project, 'Last Game'), /matching notice/);
  assert.deepEqual(readFileSync(made.archive), archive);
  assert.deepEqual(readFileSync(join(made.folder, 'upscaling/shaders.json')), group);
});

test('packing works from the source layout restored beside a standalone game', async (t) => {
  const f = portable(t), renderer = join(f.project, '.raysynapse/renderer-test'), root = resolve(import.meta.dirname, '../..');
  // template/dev.mjs restores the complete pinned source archive, then imports
  // examples/starter/run.mjs there. Its tools retain this repository layout.
  for (const file of ['examples/starter/package.mjs', 'examples/starter/archive.mjs', 'examples/starter/upscale-runtime.mjs', 'examples/starter/errors.mjs', 'packages/raysynapse/pack-shaders.mjs', 'raysynapse/device/pack-upscaling.mjs', 'LICENSE']) {
    mkdirSync(dirname(join(renderer, file)), { recursive: true });
    cpSync(join(root, file), join(renderer, file));
  }
  const { packageWeb: restoredPackageWeb } = await import(pathToFileURL(join(renderer, 'examples/starter/package.mjs')));
  const made = restoredPackageWeb(f.project, 'Restored Game');
  assert.equal(JSON.parse(readFileSync(join(made.folder, 'upscaling/shaders.json'), 'utf8')).format, 2);
  assert.deepEqual(readFileSync(join(made.folder, 'game.data')), readFileSync(join(f.built, 'game.data')));
});
