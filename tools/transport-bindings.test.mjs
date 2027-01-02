// SPDX-License-Identifier: MIT
// node --test tools/transport-bindings.test.mjs. No GPU or downloads.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { dxil, spirv, wgsl } from './staging/bindings.mjs';
import { lacks, slangc } from './shader-tools.mjs';

const root = resolve(import.meta.dirname, '..');
const source = join(root, 'raysynapse/device/shaders');
const read = file => readFileSync(join(source, file), 'utf8');

test('ARC-06 compiled WebGPU depth fragments preserve their bindings and biased sampling', t => {
  const windows = process.platform === 'win32', cxx = process.env.CXX || (windows ? 'cl.exe' : 'c++');
  const msvc = /(?:^|[\\/])(?:cl|clang-cl)(?:\.exe)?$/i.test(cxx);
  const out = join(root, 'out');
  mkdirSync(out, { recursive: true });
  const dir = mkdtempSync(join(out, 'depth-bindings-')), binary = join(dir, windows ? 'depth.exe' : 'depth');
  writeFileSync(join(dir, 'depth.cpp'), `#include "raysynapse/device/webgpu/depth-shaders.hpp"
#include <iostream>
int main() {
    using namespace raysynapse::webgpu::depthShaders;
    std::cout << opaque << '\\0' << cutouts<false>.data() << '\\0' << cutouts<true>.data();
}
`);
  const args = msvc ? ['/nologo', '/std:c++latest', '/EHsc', '/W4', '/WX', '/I' + root, 'depth.cpp', '/Fe:' + binary]
    : ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-I', root, 'depth.cpp', '-o', binary];
  const build = spawnSync(cxx, args, { cwd: dir, encoding: 'utf8' });
  if (build.error?.code === 'ENOENT' && process.env.RAYSYNAPSE_REQUIRE_SLANG !== '1') {
    rmSync(dir, { recursive: true });
    return t.skip('Provide a C++ compiler on PATH or set CXX');
  }
  assert.ifError(build.error);
  assert.equal(build.status, 0, build.stdout + build.stderr);
  const result = spawnSync(binary, [], { cwd: dir, encoding: 'utf8' });
  assert.equal(result.status, 0, result.stderr);
  const [opaque, masked, biased] = result.stdout.replaceAll('\r\n', '\n').split('\0');
  assert.equal(opaque, '@fragment fn psDepth() {}');
  for (const fragment of [masked, biased]) assert.deepEqual(wgsl(fragment), ['0:0', '0:1', '0:2', '1:0']);
  // The byte baseline is the ordinary inline program before extracting its recipe.
  assert.equal(createHash('sha256').update(masked).digest('hex'), '3a18dc36a69ec444a18964c2e61ebeb9a87b6098f22d34213a9636802076ad85');
  assert.equal(biased, masked
    .replace('cutaways: array<vec4<f32>, 8>', 'cutaways: array<vec4<f32>, 8>, gap: array<vec4<f32>, 5>, spare: array<vec4<f32>, 3>')
    .replace('textureSample(albedo, wrap, uv)', 'textureSampleBias(albedo, wrap, uv, frame.spare[0].x)'));
  rmSync(dir, { recursive: true });
});

test('the camera composes feature code before psScene and passes its selected field to output', () => {
  const entry = read('transport.slang');
  const ps = entry.indexOf('Result psScene(');
  assert.ok(ps > 0);
  for (const [module, symbol] of [
    ['light', 'LightSample psLight('], ['geometry', 'Varying vsScene('], ['visibility', 'float sunRays('],
    ['air', 'float reflectConfidence('], ['surface', 'void psCutDepth('], ['lighting', 'bool cameraField('],
    ['occlusion', 'float3 occlusionScale('], ['output', 'void writeHistory('],
  ]) {
    const file = 'transport-' + module + '.slang';
    assert.ok(entry.slice(0, ps).includes('#include "' + file + '"'), file);
    assert.ok(read(file).includes(symbol), symbol);
    assert.ok(!entry.includes(symbol), 'duplicate ' + symbol);
  }
  assert.ok(read('transport-panel.slang').includes('float3 panelReturn('));
  assert.match(read('transport-occlusion.slang'),
    /#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI\s+#include "panel-history.slang"\s+#ifdef DIFFUSE_GRID\s+#include "transport-panel.slang"/);
  const scene = entry.slice(ps);
  assert.match(entry, /#ifdef OCCLUSION\s+#include "transport-occlusion.slang"\s+#endif/);
  const lighting = read('transport-lighting.slang');
  assert.match(lighting, /float3 bounceSpecular\(/);
  assert.match(scene, /bounceSpecular\(s,v,bakedGlow\)/);
  assert.match(scene, /bounceSpecular\(s,v,field\.bounce\)/);
  assert.match(scene, /lightReceiver\(pixel,z,i\.position,v,parallel,facePlane,/);
  assert.match(scene, /ownsOcclusion\(s\)[^]*pointOcclusionScale\(pointView,s\)/);
  assert.match(scene, /bool search=cameraField\([^;]+\);[^]*if\(!search &&[^]*blockedSky=field.blockedSky/);
  assert.match(scene, /writeHistory\(o,[^;]+\);[^]*writeCoverage\(o,[^;]+blockedSky/);
});

for (const [backend, extension, inspect] of [
  ['D3D12', 'dxil', dxil], ['Vulkan', 'spv', data => spirv(data).slots], ['WebGPU', 'wgsl', wgsl],
]) {
  const direct = backend === 'D3D12';
  const skip = lacks('CMake', 'Ninja', 'Slang') || (direct && process.platform !== 'win32' && 'Run the DXIL check on Windows with DXC');
  test('ARC-06 ' + backend + ' grid camera requires the selected occlusion field', { skip, timeout: 180000 }, () => {
    const out = join(root, 'out');
    mkdirSync(out, { recursive: true });
    const dir = mkdtempSync(join(out, 'transport-bindings-'));
    const cmake = (args, failure) => {
      const result = spawnSync('cmake', args, { cwd: root, encoding: 'utf8', timeout: 180000 });
      assert.ifError(result.error);
      const log = result.stdout + result.stderr;
      if (failure) {
        assert.notEqual(result.status, 0, 'expected compiler rejection');
        assert.match(log, failure);
      } else assert.equal(result.status, 0, log);
    };
    const configure = enabled => cmake(['-S', 'tools/staging/transport', '-B', dir, '-G', 'Ninja',
      '-DRaySynapse_DEVICE_BACKEND=' + backend, '-DRAYSYNAPSE_NODE=' + process.execPath,
      '-DRAYSYNAPSE_EXPERIMENTAL_PANEL_GI=' + (enabled ? 'ON' : 'OFF'),
      '-DSLANGC=' + resolve(slangc)]);
    const build = failure => cmake(['--build', dir, '--target', 'compare', '--parallel', '1'], failure);
    const file = name => join(dir, 'cameras', name + '.' + extension);
    const plain = file('grid-physical-center-pages-ps');
    const shaded = file('grid-physical-occlusion-center-pages-ps');
    const panel = join(dir, 'transport-panel.slang');
    const stamp = path => statSync(path, { bigint: true }).mtimeNs;
    const field = direct ? '1:t5' : '0:13';
    const slots = direct ? 'b0 b1 s0 s1 s2 t0 t1 t2 t3 t4 t5 1:t0 1:t1 1:t2 1:t3 1:t5 1:t8 1:t9 1:t10'
      : '0:0 0:1 0:2 0:3 0:4 0:5 0:6 0:7 0:8 0:9 0:10 0:12 0:13 0:14 0:19 1:0 1:1 1:2';
    const check = bytes => {
      const actual = inspect(bytes).sort();
      assert.ok(actual.includes(field), 'missing occlusion field at ' + field);
      assert.deepEqual(actual, slots.split(' ').sort(), shaded);
    };
    for (const file of ['transport.slang', 'transport-occlusion.slang', 'transport-panel.slang'])
      copyFileSync(join(source, file), join(dir, file));
    configure(false);
    build();
    const stock = readFileSync(shaded);
    check(stock);
    assert.throws(() => check(readFileSync(plain)), /missing occlusion field/);
    // Ninja tracks the selected Slang includes. The ordinary program must ignore this file,
    // including an invalid edit while the option is off.
    const untouched = stamp(plain), original = stamp(shaded);
    writeFileSync(panel, '#error "panel edit test"\n');
    build();
    assert.equal(stamp(shaded), original);
    // Editing the history decoder must not invalidate an ordinary camera.
    // The panel module is still broken while the regular decoder recovers.
    const history = join(dir, 'transport-occlusion.slang');
    writeFileSync(history, '#error "history edit test"\n');
    build(/history edit test/);
    writeFileSync(history, read('transport-occlusion.slang'));
    build();
    assert.equal(stamp(plain), untouched);
    assert.notEqual(stamp(shaded), original);
    assert.deepEqual(readFileSync(shaded), stock);
    configure(true);
    build(/panel edit test/);
    const text = read('transport-panel.slang');
    writeFileSync(panel, text);
    build();
    const trial = readFileSync(shaded);
    check(trial);
    assert.notDeepEqual(trial, stock);
    const compiled = stamp(shaded);
    writeFileSync(panel, text + '\n// second edit\n');
    build();
    assert.notEqual(stamp(shaded), compiled);
    assert.deepEqual(readFileSync(shaded), trial);
    configure(false);
    build();
    assert.deepEqual(readFileSync(shaded), stock);
    assert.equal(stamp(plain), untouched);
    rmSync(dir, { recursive: true });
  });
}
