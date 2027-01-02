// SPDX-License-Identifier: MIT
// node --test tools/shader-includes.test.mjs. No GPU or SDK is needed.
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {copyFileSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {delimiter, dirname, join} from 'node:path';
import test from 'node:test';
import {fileURLToPath} from 'node:url';
import {lacks, slangc} from './shader-tools.mjs';

const compiler = fileURLToPath(new URL('../raysynapse/device/compile.cmake', import.meta.url)).replaceAll('\\', '/');
const skip = lacks('CMake', 'Ninja', 'Slang');
if (slangc) process.env.PATH = dirname(slangc) + delimiter + process.env.PATH; // CMake looks for it there.

test('Ninja rebuilds only shaders using a changed nested include on all three targets', {skip}, () => {
  const root = mkdtempSync(join(tmpdir(), 'shader include '));
  const run = (...args) => {
    const result = spawnSync('cmake', args, {cwd: root, encoding: 'utf8'});
    assert.equal(result.status, 0, result.stdout + result.stderr);
  };
  try {
    writeFileSync(join(root, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.28)
project(Rebuild NONE)
include("${compiler}")
foreach(name IN ITEMS constant included)
    raysynapse_shader(output "\${CMAKE_CURRENT_BINARY_DIR}/shaders" "\${name}"
        "\${CMAKE_CURRENT_SOURCE_DIR}/\${name}.slang" fragmentMain fragment)
    add_custom_target(\${name} ALL DEPENDS "\${output}")
endforeach()
`);
    writeFileSync(join(root, 'constant.slang'), 'float4 fragmentMain():SV_Target0{return float4(1,0,0,1);}\n');
    writeFileSync(join(root, 'included.slang'),
      '#include "values.slang"\nfloat4 fragmentMain():SV_Target0{return float4(r,0,0,1);}\n');
    mkdirSync(join(root, 'shared'));
    writeFileSync(join(root, 'values.slang'), '#include "shared/red.slang"\n');
    const red = join(root, 'shared/red.slang');
    for (const format of ['wgsl', 'spv', 'dxil']) {
      const file = name => join(root, format, 'shaders', name + '.' + format);
      const time = name => statSync(file(name), {bigint: true}).mtimeNs;
      const build = () => run('--build', format, '-j', '2');
      writeFileSync(red, 'static const float r = .5;\n');
      run('-S', '.', '-B', format, '-G', 'Ninja', '-DEMSCRIPTEN=' + (format === 'wgsl' ? 'ON' : 'OFF'), '-DRAYSYNAPSE_VULKAN=' +
        (format === 'spv' ? 'ON' : 'OFF'));
      build();
      const constant = time('constant'), first = readFileSync(file('included'));
      writeFileSync(red, 'static const float r = .25;\n');
      build();
      assert.notDeepEqual(readFileSync(file('included')), first);
      const changed = time('included');
      build();
      assert.equal(time('included'), changed);
      assert.equal(time('constant'), constant);
    }
  } finally {
    rmSync(root, {recursive: true, force: true});
  }
});

test('native Ninja pin upgrade reuses unchanged stock shaders', {skip}, () => {
  const root = mkdtempSync(join(tmpdir(), 'shader pin '));
  const exec = (...args) => spawnSync('cmake', args, {cwd: root, encoding: 'utf8'});
  const run = (...args) => {
    const r = exec(...args);
    assert.equal(r.status, 0, r.stdout + r.stderr);
  };
  const seed = dir => {
    for (const sub of ['device/shaders', 'materials', 'render']) mkdirSync(join(dir, 'raysynapse', sub), {recursive: true});
    copyFileSync(compiler, join(dir, 'raysynapse/device/compile.cmake'));
    const s = join(dir, 'raysynapse/device/shaders');
    writeFileSync(join(s, 'constant.slang'), 'float4 fragmentMain():SV_Target0{return float4(1,0,0,1);}\n');
    writeFileSync(join(s, 'included.slang'), '#include "values.slang"\n#ifndef SCALE\n#define SCALE 1.0\n#endif\nfloat4 fragmentMain():SV_Target0{return float4(r*SCALE,0,0,1);}\n');
    writeFileSync(join(s, 'values.slang'), '#include "red.slang"\n');
    writeFileSync(join(s, 'red.slang'), 'static const float r = .5;\n');
  };
  try {
    const v1 = join(root, 'pin v1'), v2 = join(root, 'pin v2');
    seed(v1);
    seed(v2);
    writeFileSync(join(root, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.28)
project(PinUpgrade NONE)
set(RAYSYNAPSE_ROOT "" CACHE PATH "")
set(SHADER_FLAG "-DSCALE=1.0" CACHE STRING "")
include("\${RAYSYNAPSE_ROOT}/raysynapse/device/compile.cmake")
raysynapse_shader(cOut "\${CMAKE_CURRENT_BINARY_DIR}/shaders" constant "\${RAYSYNAPSE_ROOT}/raysynapse/device/shaders/constant.slang" fragmentMain fragment)
raysynapse_shader(iOut "\${CMAKE_CURRENT_BINARY_DIR}/shaders" included "\${RAYSYNAPSE_ROOT}/raysynapse/device/shaders/included.slang" fragmentMain fragment "\${SHADER_FLAG}")
add_custom_target(shaders ALL DEPENDS "\${cOut}" "\${iOut}")
`);
    for (const format of ['spv', 'dxil']) {
      const file = name => join(root, format, 'shaders', name + '.' + format);
      const time = name => statSync(file(name), {bigint: true}).mtimeNs;
      const cfg = (ver, flag = '-DSCALE=1.0') => ['-S', '.', '-B', format, '-G', 'Ninja',
        '-DRAYSYNAPSE_VULKAN=' + (format === 'spv' ? 'ON' : 'OFF'),
        '-DRAYSYNAPSE_STABLE_SHADER_INPUTS=ON',
        '-DRAYSYNAPSE_ROOT=' + ver.replaceAll('\\', '/'), '-DSHADER_FLAG=' + flag];
      const build = () => run('--build', format, '-j', '2');
      const red = join(v2, 'raysynapse/device/shaders/red.slang');
      writeFileSync(red, 'static const float r = .5;\n');
      run(...cfg(v1));
      build();
      const c0 = time('constant'), cb0 = readFileSync(file('constant')), i0 = time('included'), b0 = readFileSync(file('included'));
      run(...cfg(v2));
      build();
      assert.equal(time('constant'), c0);
      assert.equal(time('included'), i0);
      writeFileSync(red, 'static const float r = .25;\n');
      build();
      const b1 = readFileSync(file('included'));
      assert.notDeepEqual(b1, b0);
      assert.equal(time('constant'), c0);
      rmSync(red);
      let fail = exec(...cfg(v2));
      if (fail.status === 0) fail = exec('--build', format, '-j', '2');
      assert.notEqual(fail.status, 0);
      assert.match(fail.stdout + fail.stderr, /red\.slang/);
      writeFileSync(red, 'static const float r = .75;\n');
      run(...cfg(v2));
      build();
      const b2 = readFileSync(file('included'));
      assert.notDeepEqual(b2, b1);
      assert.deepEqual(readFileSync(file('constant')), cb0);
      const c2 = time('constant'), i2 = time('included');
      run(...cfg(v2, '-DSCALE=2.0'));
      build();
      assert.notDeepEqual(readFileSync(file('included')), b2);
      assert.notEqual(time('included'), i2);
      assert.equal(time('constant'), c2);
    }
  } finally {
    rmSync(root, {recursive: true, force: true});
  }
});
