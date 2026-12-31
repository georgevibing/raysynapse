// SPDX-License-Identifier: MIT
// CPU/compiler checks. GPU attachment validation and motion review run in the player.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { plainLoops, withoutIndents } from '../engine/device/plain-loops.mjs';

const root = resolve(import.meta.dirname, '..');
const read = file => readFileSync(join(root, file), 'utf8');
const compiler = process.env.SLANGC ?? join(root, 'out/tools/slang-2026.24/bin', process.platform === 'win32' ? 'slangc.exe' : 'slangc');
const folder = join(root, 'out/upscaling-blend-camera-contracts');
const skip = !existsSync(compiler) ? 'Set SLANGC to the local compiler; nothing is downloaded' : false;
const slots = code => [...code.matchAll(/@binding\((\d+)\)\s*@group\((\d+)\)/g)]
  .map(([, binding, group]) => `${group}:${binding}`).sort();
const outputs = code => [...(code.match(/struct Result_\d+\s*\{([\s\S]*?)\}/)?.[1] ?? '').matchAll(/@location\((\d+)\)/g)]
  .map(([, location]) => Number(location));

function compile(name, flags) {
  mkdirSync(folder, { recursive: true });
  if (flags.includes('MATERIAL'))
    writeFileSync(join(folder, 'host-material.slang'), `#include "${join(root, 'examples/kit-check/kept-seen.slang').replaceAll('\\', '/')}"\n`);
  const file = join(folder, `${name}.wgsl`);
  const args = ['engine/device/shaders/transport.slang', '-stage', 'fragment', '-entry', 'psScene',
    '-target', 'wgsl', '-matrix-layout-column-major', '-O2', '-DWEB=1', '-DPHOTOMETRIC=1',
    ...flags.map(flag => `-D${flag}=1`), '-I', 'engine', '-I', folder, '-o', file];
  const result = spawnSync(compiler, args, { cwd: root, encoding: 'utf8', timeout: 50000, maxBuffer: 8 * 1024 * 1024 });
  assert.ifError(result.error);
  assert.equal(result.status, 0, `${name}: ${result.stdout}${result.stderr}`);
  assert.doesNotMatch(result.stderr, /warning\[/i, `${name}: compiler warning`);
  const code = withoutIndents(plainLoops(readFileSync(file, 'utf8')));
  writeFileSync(file, code);
  return code;
}

test('only optional blended camera pipelines add max-combined masks and retain opaque motion', () => {
  const source = read('engine/device/webgpu/scene-pass.cpp');
  const block = source.match(/if \(recipe\.transparent\) \{([\s\S]*?)\n    \}/)?.[1];
  assert.ok(block, 'the mask attachment is conditional on the blended pipeline');
  assert.match(block, /colors\.push_back\(TextureFormat::RG8Unorm\)/);
  assert.match(block, /upscaleBlend = true/);
  assert.match(block, /invalidateMotion = false/);
  assert.match(source, /const BlendState masks\{\.color = \{BlendOperation::Max/);
  assert.match(source, /transparent && program\.upscaleBlend && i == 2\)\s+colors\[i\]\.blend = &masks/);
  assert.match(source, /else if \(transparent && i != 0\)\s+colors\[i\]\.writeMask = ColorWriteMask::None/);
  assert.match(source, /held\.modules\[recipe\.transparent \? 1 : 0\]/, 'opaque and blend modules never share an output layout');
  assert.match(source, /pipeline\(biasedRecipe\.program\(recipe\.parts\), recipe\.transparent/);
  const staging = read('engine/device/compile.cmake');
  assert.match(staging, /entry STREQUAL "psScene" AND NOT "-DSCATTER=1" IN_LIST ARGN/);
  assert.match(staging, /_engine_camera_profile\(UPSCALE_BLEND upscale-camera-blend- -DUPSCALE_CAMERA=1 -DUPSCALE_BLEND=1\)/);
  assert.match(read('engine/device/stage.cmake'), /_engine_camera_variants\(UPSCALE_BLEND \$\{blendGroup\} \$\{blended\}\)/);
});

test('a browser program that compiles later keeps every setting of Program', () => {
  const settings = read('engine/device/webgpu/scene-pass.hpp').match(/struct Program \{([\s\S]*?)\n\};/)[1]
    .split('\n').map(line => line.match(/(\w+)(?: = [^;]+|\{\})?;/)?.[1]).filter(Boolean);
  assert.ok(settings.length > 20 && settings.includes('layer') && settings.includes('bias'), settings.join(' '));
  const check = source => {
    const recipe = source.match(/struct Recipe \{([\s\S]*?)\n\};/)[1];
    const back = recipe.match(/return \{([\s\S]*?)\};/)[1].split(',').map(value => value.trim().replace('.c_str()', ''));
    // `with` stands for `parts`, which a camera program chooses when it starts.
    assert.deepEqual(back.map(name => name === 'with' ? 'parts' : name), settings);
    for (const name of settings)
      assert.match(recipe, new RegExp(`\\b${name}\\(of\\.${name}\\b`), `Recipe forgets ${name}`);
  };
  const source = read('engine/device/webgpu/scene-pass.cpp');
  check(source);
  assert.throws(() => check(source.replace(', layer(of.layer)', '')), /Recipe forgets layer/);
  assert.throws(() => check(source.replace('upscaleBlend, layer};', 'upscaleBlend};')), assert.AssertionError);
});

test('main upscaling preserves receiver motion without changing traced glass or virtual-camera history', () => {
  const source = read('engine/device/shaders/transport-output.slang');
  const trace = source.indexOf('if(traceGlass) {');
  const guard = source.indexOf('if(frame.spare[0].y<=0. || frame.occlusion.y==-2.) {');
  const reflected = source.indexOf('if(currentReflection) {', guard);
  const virtual = source.indexOf('// Virtual colour already carries its own positive axial depth.');
  assert.ok(trace > 0 && trace < guard && guard < reflected && reflected < virtual);
  assert.match(source.slice(trace, guard), /o\.motion=opaqueMotion/);
  assert.match(source.slice(guard, virtual), /#ifdef UPSCALE_CAMERA\s+\}\s+#endif\s+#endif/);
  assert.match(source.slice(virtual), /o\.motion\.w=-o\.motion\.w/);
});

test('compiled masks cover normal and emitter fragments; opaque and scattering outputs retain their layouts',
  { skip, timeout: 290000 }, () => {
    for (const [name, flags] of [['surface', []], ['transmission', ['LOBES', 'LOBE_PACKED', 'OCCLUSION']], ['behind', ['MATERIAL', 'BEHIND']]]) {
      const ordinary = compile(`${name}-ordinary`, flags);
      const opaque = compile(`${name}-opaque`, [...flags, 'UPSCALE_CAMERA']);
      const blend = compile(`${name}-blend`, [...flags, 'UPSCALE_CAMERA', 'UPSCALE_BLEND']);
      assert.deepEqual(outputs(ordinary), [0, 1]);
      assert.deepEqual(outputs(opaque), [0, 1]);
      assert.deepEqual(outputs(blend), [0, 1, 2]);
      assert.deepEqual(slots(blend), slots(opaque), `${name}: masks add no sampled/storage bindings`);
      assert.doesNotMatch(ordinary, /reactiveCoverage|spare_\d+\[i32\(0\)\]\.y/);
      assert.match(blend, /@location\(2\) reactiveCoverage_\d+ : vec2<f32>/);
      const contributions = [...blend.matchAll(/(?:source|o)_\d+\.reactiveCoverage_\d+ = vec2<f32>\(min\([^\n]*0\.89999997615814209f/g)];
      assert.equal(contributions.length, 2, `${name}: direct coverage and emitter coverage each cap reactivity at 0.9`);
      assert.match(opaque, /spare_\d+\[i32\(0\)\]\.y/);
    }
    const scattering = compile('scatter-opaque', ['LOBES', 'LOBE_PACKED', 'SCATTER', 'UPSCALE_CAMERA']);
    assert.deepEqual(outputs(scattering), [0, 1, 2, 3]);
    assert.doesNotMatch(scattering, /reactiveCoverage/);
  });
