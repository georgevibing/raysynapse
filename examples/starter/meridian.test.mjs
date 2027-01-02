// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';

const example = resolve(import.meta.dirname, '../meridian');
const read = file => readFileSync(file, 'utf8');
test('Meridian owns content and one optional material hook', () => {
  const sources = readdirSync(example, {recursive:true}).filter(p => p.endsWith('.slang'));
  assert.deepEqual(sources, ['silk.slang']);
  const hook = read(join(example, sources[0]));
  assert(hook.trim().split('\n').length < 40);
  assert.match(hook, /void materialVertex\(/);
  const externalPass = /setTargets|createRenderPipeline|RenderTarget|PassEncoder|CommandEncoder|customPass|beginRenderPass|ID3D12|WGPUDevice/i;
  assert.doesNotMatch(read(join(example, 'main.cpp')) + hook, externalPass);
  assert.match('encoder.beginRenderPass()', externalPass);
});

test('quality() of the starter reserves every part of the sun shadows that shadows() asks for', () => {
  const starter = read(resolve(import.meta.dirname, 'template/raster.hpp'));
  const body = name => starter.slice(starter.indexOf(name)).split('\n}\n')[0];
  const reserved = body('inline raysynapse::gpu::Quality quality(const raysynapse::materials::Environment& sky)');
  const asked = body('inline void shadows(raysynapse::gpu::Pipeline& pipeline)').match(/setSunCascades\(([^;]+)\);/)[1];
  const fields = { cascades: 'sunCascades', sunDistance: 'sunDistance', sunReach: 'sunReach' };
  const names = [...asked.matchAll(/level\(\)\.(\w+)/g)].map(m => m[1]);
  assert.deepEqual(names, Object.keys(fields));
  for (const name of names) assert(reserved.includes(`q.${fields[name]} = level().${name};`), name);
});

test('Generate each lighting choice into an existing marked project without Blender', t => {
  const dir = mkdtempSync(join(tmpdir(), 'meridian-'));
  t.after(() => rmSync(dir, {recursive:true, force:true}));
  for (const name of ['.raysynapse','shaders','levels','host']) mkdirSync(join(dir, name));
  for (const name of ['.raysynapse/meridian','levels/meridian.glb']) writeFileSync(join(dir, name), '');
  const starter = read(resolve(import.meta.dirname, 'template/raster.hpp'));
  assert.match(starter, /History::automatic, true, 320, true\}/);
  const generate = name => execFileSync(process.execPath, [join(example, 'create.mjs'), dir, name, '--reuse-level']);
  for (const name of ['off','mirror','mist','return','glass']) {
    generate(name);
    const table = read(join(dir, 'raster.hpp'));
    const build = read(join(dir, 'CMakeLists.txt'));
    assert.equal(JSON.parse(read(join(dir, 'game.json'))).level, 'meridian.glb');
    assert.equal(table.includes('glass = true'), name !== 'off');
    assert.equal(table.includes('flags = true'), name !== 'off');
    assert.equal(read(join(dir, 'looks.hpp')).includes('"silk"'), name !== 'off');
    assert(build.includes('raysynapse_stage_lobes(game)'));
    assert.equal(build.includes('raysynapse_stage_reflections(game)'), ['mirror','return'].includes(name));
    assert.equal(table.includes('4,1024,94,0,0,true,'), ['mirror','return'].includes(name));
    assert.equal(build.includes('raysynapse_stage_ambient_occlusion(game)'), ['mist','return'].includes(name));
    assert.equal(build.includes('raysynapse_stage_indirect_light(game)'), name === 'return');
    assert.equal(table.includes('fx.indirect = 1; fx.bounceRadius = 8;'), name === 'return');
    assert.equal(build.includes('raysynapse_stage_material(game NAME silk'), name !== 'off');
    assert.equal(build.includes('silk.slang VERTEX OCCLUSION)'), ['mist','return'].includes(name));
    assert.equal(table.includes('16,.006f'), name === 'mist');
    assert.equal(table.includes('output.hdr = false'), name === 'off');
    // Smooth edges and contact shadows: Medium and High keep what the starter sets last, whatever it adds there.
    assert(build.includes('raysynapse_stage_contact_shadows(game)'));
    assert(build.includes('raysynapse_stage_ray_shadows(game)'));
    const last = source => [...source.matchAll(/^    \{.*?(\w+::\w+,.*)\}/gm)].map(row => row[1].replaceAll(' ', ''));
    assert.deepEqual(last(table), name === 'off' ? [] : last(starter));
    assert.match(read(join(dir,'host/hud.hpp')), /for \(const auto& line : lines\)/);
    assert.equal(/\{Preset::high, Scale::native, /.test(read(join(dir,'host/resolution.hpp'))), name !== 'off', 'off draws plain pixels');
  }
  assert.throws(() => generate('all'), /glass\|mist/);
});
