// SPDX-License-Identifier: MIT
// Regression checks for RAYSYNAPSE_VULKAN, legacy RAYSYNAPSE_EXPERIMENTAL_VULKAN compatibility,
// stale-cache flips, installed SDK consumption and browser rejection. No builds or GPU.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';

const root = resolve(fileURLToPath(new URL('..', import.meta.url)));
const cmakePath = p => p.replaceAll('\\', '/');
const cmake = spawnSync('cmake', ['--version']).status === 0;
const genArgs = ['-G', 'Unix Makefiles', `-DCMAKE_MAKE_PROGRAM=${cmakePath(process.execPath)}`];

function read(rel) {
  return readFileSync(join(root, rel), 'utf8');
}

function runCmake(args, cwd) {
  return spawnSync('cmake', args, { cwd, encoding: 'utf8' });
}

test('Vulkan build configuration, compile definitions, Slang guard and API wording stay aligned', () => {
  const engineCmake = read('raysynapse/CMakeLists.txt');
  assert.match(engineCmake, /include\(cmake\/vulkan\.cmake\)/);
  assert.match(engineCmake, /_raysynapse_resolve_vulkan_option\(\)/);
  assert.doesNotMatch(engineCmake, /RaySynapse Vulkan is experimental/i);

  const deviceCmake = read('raysynapse/device/CMakeLists.txt');
  assert.doesNotMatch(deviceCmake, /(?:if|elseif)\([^\n)]*\bRAYSYNAPSE_EXPERIMENTAL_VULKAN\b/,
    'gate backend-only programs on the resolved option even in a fresh Vulkan build');
  assert.match(deviceCmake, /target_compile_definitions\(raysynapse-device PUBLIC RAYSYNAPSE_VULKAN=1 RAYSYNAPSE_EXPERIMENTAL_VULKAN=1\)/);
  assert.match(deviceCmake, /-DRAYSYNAPSE_VULKAN=ON/);

  const compileCmake = read('raysynapse/device/compile.cmake');
  assert.match(compileCmake, /function\(_raysynapse_is_vulkan\b/);
  assert.match(compileCmake, /-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=1/, 'preserve internal Slang guard so SPIR-V binaries stay unchanged');

  const sampleCmake = read('examples/vulkan/CMakeLists.txt');
  assert.match(sampleCmake, /^set\(RAYSYNAPSE_VULKAN ON\)/m);

  for (const rel of [
    'raysynapse/cmake/RaySynapseConfig.cmake.in',
    'raysynapse/device/stock.cmake.in',
    'raysynapse/device/device.hpp',
    'raysynapse/device/pipeline.hpp',
    'examples/installed/main.cpp',
  ]) {
    assert.doesNotMatch(read(rel), /experimental\s+(?:native\s+)?vulkan/i, `${rel} must not label Vulkan as experimental`);
  }
  assert.match(read('examples/installed/main.cpp'), /constexpr auto backend = "Vulkan";/);
});

test('RAYSYNAPSE_VULKAN and legacy RAYSYNAPSE_EXPERIMENTAL_VULKAN avoid stale cache drift across reconfigures', { skip: !cmake && 'needs CMake' }, () => {
  const dir = mkdtempSync(join(tmpdir(), 'raysynapse-vk-opt-'));
  const vulkanModule = cmakePath(join(root, 'raysynapse/cmake/vulkan.cmake'));
  const writeHarness = (src, prefix = '') => {
    mkdirSync(src, { recursive: true });
    writeFileSync(join(src, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.28)
project(VkOptionTest NONE)
${prefix}
include("${vulkanModule}")
_raysynapse_resolve_vulkan_option()
get_property(_resolved GLOBAL PROPERTY RAYSYNAPSE_VULKAN_RESOLVED)
message(STATUS "RESULT=\${RAYSYNAPSE_VULKAN}|PROP=\${_resolved}")
`);
  };
  const configure = (src, build, ...args) => {
    const res = runCmake(['-S', src, '-B', build, ...genArgs, ...args], dir);
    return {
      status: res.status,
      out: res.stdout + res.stderr,
      result: /-- RESULT=(ON|OFF)\|PROP=(ON|OFF)/.exec(res.stdout),
      cache: () => readFileSync(join(build, 'CMakeCache.txt'), 'utf8'),
    };
  };
  const expectVal = (res, expected, label) => {
    assert.equal(res.status, 0, `${label}: ${res.out}`);
    assert.ok(res.result, `${label}: missing RESULT line in ${res.out}`);
    assert.equal(res.result[1], expected, `${label}: RAYSYNAPSE_VULKAN`);
    assert.equal(res.result[2], expected, `${label}: RAYSYNAPSE_VULKAN_RESOLVED`);
    assert.doesNotMatch(res.out, /CMake Warning/i, `${label}: unexpected warning`);
  };

  try {
    const src = join(dir, 'src');
    writeHarness(src);

    // Clean defaults and primary ON do not add the legacy option to CMakeCache.txt.
    const def = configure(src, join(dir, 'b-default'));
    expectVal(def, 'OFF', 'default');
    assert.match(def.cache(), /^RAYSYNAPSE_VULKAN:BOOL=OFF\r?$/m);
    assert.doesNotMatch(def.cache(), /^RAYSYNAPSE_EXPERIMENTAL_VULKAN:/m);

    const primary = configure(src, join(dir, 'b-primary'), '-DRAYSYNAPSE_VULKAN=ON');
    expectVal(primary, 'ON', 'primary ON');
    assert.match(primary.cache(), /^RAYSYNAPSE_VULKAN:BOOL=ON\r?$/m);
    assert.doesNotMatch(primary.cache(), /^RAYSYNAPSE_EXPERIMENTAL_VULKAN:/m);

    // Matching pair succeeds and conflicting pairs fail cleanly.
    expectVal(configure(src, join(dir, 'b-both'), '-DRAYSYNAPSE_VULKAN=ON', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON'), 'ON', 'both ON');
    for (const [label, args] of [
      ['conflict ON/OFF', ['-DRAYSYNAPSE_VULKAN=ON', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF']],
      ['conflict OFF/ON', ['-DRAYSYNAPSE_VULKAN=OFF', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON']],
    ]) {
      const fail = configure(src, join(dir, 'b-' + label.replace(/\W+/g, '-')), ...args);
      assert.notEqual(fail.status, 0, label);
      assert.match(fail.out, /conflicts with legacy\s+RAYSYNAPSE_EXPERIMENTAL_VULKAN/);
    }

    // Stale-cache reconfigure matrix in one shared build directory.
    const flip = join(dir, 'b-flip');
    const r1 = configure(src, flip, '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON');
    expectVal(r1, 'ON', 'legacy ON');
    assert.match(r1.cache(), /^RAYSYNAPSE_VULKAN:BOOL=ON\r?$/m);
    assert.match(r1.cache(), /^RAYSYNAPSE_EXPERIMENTAL_VULKAN:BOOL=ON\r?$/m);
    expectVal(configure(src, flip), 'ON', 'plain reconfigure keeps ON');
    expectVal(configure(src, flip, '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF'), 'OFF', 'legacy ON -> legacy OFF');
    expectVal(configure(src, flip, '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON'), 'ON', 'legacy OFF -> legacy ON');
    expectVal(configure(src, flip, '-DRAYSYNAPSE_VULKAN=OFF'), 'OFF', 'legacy ON -> primary OFF');
    expectVal(configure(src, flip), 'OFF', 'plain reconfigure keeps OFF');
    expectVal(configure(src, flip, '-DRAYSYNAPSE_VULKAN=ON'), 'ON', 'primary OFF -> primary ON');
    expectVal(configure(src, flip, '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF'), 'OFF', 'primary ON -> legacy OFF');

    // Primary OFF -> legacy ON in a fresh build directory.
    const flip2 = join(dir, 'b-flip2');
    expectVal(configure(src, flip2, '-DRAYSYNAPSE_VULKAN=OFF'), 'OFF', 'primary OFF');
    expectVal(configure(src, flip2, '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON'), 'ON', 'primary OFF -> legacy ON');
    const conflictReconf = configure(src, flip2, '-DRAYSYNAPSE_VULKAN=OFF', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON');
    // Only primary changed (legacy stayed ON), so primary OFF wins cleanly.
    expectVal(conflictReconf, 'OFF', 'primary overrides unchanged legacy');
    const bothFlipConflict = configure(src, flip2, '-DRAYSYNAPSE_VULKAN=ON', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF');
    // Primary flipped OFF->ON while legacy stayed OFF (so only primary changed), now test simultaneous opposing flip.
    expectVal(bothFlipConflict, 'ON', 'primary ON after both OFF');

    // Simultaneous opposing change on reconfigure fails cleanly.
    const flip3 = join(dir, 'b-flip3');
    expectVal(configure(src, flip3), 'OFF', 'flip3 default');
    const simConflict = configure(src, flip3, '-DRAYSYNAPSE_VULKAN=ON', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF');
    assert.notEqual(simConflict.status, 0, 'simultaneous conflicting reconfigure');
    assert.match(simConflict.out, /conflicts with legacy\s+RAYSYNAPSE_EXPERIMENTAL_VULKAN/);

    // Subproject normal variable paths (like examples/vulkan and legacy callers).
    const subLegacy = join(dir, 'src-sub-legacy');
    const subLegacyBuild = join(dir, 'b-sub-legacy');
    writeHarness(subLegacy, 'set(RAYSYNAPSE_EXPERIMENTAL_VULKAN ON)');
    expectVal(configure(subLegacy, subLegacyBuild), 'ON', 'parent normal legacy ON');
    expectVal(configure(subLegacy, subLegacyBuild, '-DRAYSYNAPSE_VULKAN=OFF'), 'OFF', 'CLI primary OFF overrides parent normal legacy');
    expectVal(configure(subLegacy, subLegacyBuild), 'OFF', 'no oscillation on subsequent plain reconfigure');
    writeHarness(subLegacy, '');
    expectVal(configure(subLegacy, join(dir, 'b-sub-legacy-clean')), 'OFF', 'clean after removing legacy');

    const subRemove = join(dir, 'src-sub-remove');
    const subRemoveBuild = join(dir, 'b-sub-remove');
    writeHarness(subRemove, 'set(RAYSYNAPSE_EXPERIMENTAL_VULKAN ON)');
    expectVal(configure(subRemove, subRemoveBuild), 'ON', 'parent normal legacy ON before removal');
    writeHarness(subRemove, '');
    expectVal(configure(subRemove, subRemoveBuild), 'OFF', 'removing parent normal legacy resets to OFF');

    const subPrimary = join(dir, 'src-sub-primary');
    writeHarness(subPrimary, 'set(RAYSYNAPSE_VULKAN ON)');
    expectVal(configure(subPrimary, join(dir, 'b-sub-primary-1')), 'ON', 'parent normal RAYSYNAPSE_VULKAN ON');
    expectVal(configure(subPrimary, join(dir, 'b-sub-primary-2'), '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON'), 'ON', 'parent primary ON + legacy ON');
    const subConflict = configure(subPrimary, join(dir, 'b-sub-primary-3'), '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF');
    assert.notEqual(subConflict.status, 0, 'parent primary ON + legacy OFF conflicts');
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('Installed SDK find_package allows direct native Vulkan, rejects browser misuse and conflicting requests', { skip: !cmake && 'needs CMake' }, () => {
  const dir = mkdtempSync(join(tmpdir(), 'raysynapse-vk-sdk-'));
  try {
    const stubs = join(dir, 'stubs');
    mkdirSync(stubs, { recursive: true });
    writeFileSync(join(stubs, 'FindVulkan.cmake'), `set(Vulkan_FOUND TRUE)
if(NOT TARGET Vulkan::Vulkan)
    add_library(Vulkan::Vulkan INTERFACE IMPORTED)
endif()
`);
    writeFileSync(join(stubs, 'glmConfig.cmake'), `set(glm_FOUND TRUE)
if(NOT TARGET glm::glm)
    add_library(glm::glm INTERFACE IMPORTED)
endif()
`);

    const makeSdk = (name, backend, vulkanFlag) => {
      const prefix = join(dir, 'sdk-' + name);
      const cfgDir = join(prefix, 'lib/cmake/RaySynapse');
      const devDir = join(prefix, 'share/raysynapse/raysynapse/device');
      mkdirSync(cfgDir, { recursive: true });
      mkdirSync(join(devDir, 'programs'), { recursive: true });
      copyFileSync(join(root, 'raysynapse/device/compile.cmake'), join(devDir, 'compile.cmake'));
      copyFileSync(join(root, 'raysynapse/device/stage.cmake'), join(devDir, 'stage.cmake'));
      writeFileSync(join(cfgDir, 'RaySynapseTargets.cmake'), `if(NOT TARGET RaySynapse::device)
    add_library(RaySynapse::device INTERFACE IMPORTED)
endif()
`);
      const gen = join(dir, 'gen-' + name + '.cmake');
      writeFileSync(gen, `include(CMakePackageConfigHelpers)
set(RAYSYNAPSE_PACKAGE_VERSION "0.1.0-alpha.14")
set(_rs_modules "render;device")
set(_rs_data "share/raysynapse")
set(_rs_threads OFF)
set(RAYSYNAPSE_NEED_NLOHMANN_JSON OFF)
set(RAYSYNAPSE_VULKAN ${vulkanFlag})
set(backend "${backend}")
set(RAYSYNAPSE_EXPERIMENTAL_PANEL_GI OFF)
set(stock_groups "_raysynapse_stock(raysynapse-particle-shaders)\\n_raysynapse_stock(raysynapse-particle-interaction-shaders)\\n")
set(WEATHER_prefix "weather-")
configure_package_config_file("${cmakePath(join(root, 'raysynapse/cmake/RaySynapseConfig.cmake.in'))}"
    "${cmakePath(join(cfgDir, 'RaySynapseConfig.cmake'))}"
    INSTALL_DESTINATION "lib/cmake/RaySynapse" PATH_VARS _rs_data)
configure_file("${cmakePath(join(root, 'raysynapse/device/stock.cmake.in'))}"
    "${cmakePath(join(devDir, 'stock.cmake'))}" @ONLY)
`);
      const genRes = runCmake(['-P', gen], dir);
      assert.equal(genRes.status, 0, genRes.stdout + genRes.stderr);
      return prefix;
    };

    const vkSdk = makeSdk('vk', 'Vulkan', 'ON');
    const dxSdk = makeSdk('dx', 'D3D12', 'OFF');

    const consumer = join(dir, 'consumer');
    mkdirSync(consumer, { recursive: true });
    writeFileSync(join(consumer, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.28)
project(Consume NONE)
if(SIMULATE_EMSCRIPTEN)
    set(EMSCRIPTEN 1)
endif()
if(SIMULATE_WIN32)
    set(WIN32 1)
endif()
list(PREPEND CMAKE_MODULE_PATH "${cmakePath(stubs)}")
find_package(RaySynapse CONFIG REQUIRED COMPONENTS device)
_raysynapse_is_vulkan(_vk)
if(TEST_PARTICLES)
    function(raysynapse_stage_shaders target shaders)
        message(STATUS "STAGED=\${shaders}")
    endfunction()
    raysynapse_stage_particles(particles-check INTERACTIONS)
endif()
message(STATUS "BACKEND=\${RaySynapse_DEVICE_BACKEND}|IS_VULKAN=\${_vk}")
`);

    const consume = (label, prefix, ...args) => runCmake([
      '-S', consumer, '-B', join(dir, 'c-' + label), ...genArgs,
      `-DCMAKE_PREFIX_PATH=${cmakePath(prefix)}`,
      `-Dglm_DIR=${cmakePath(stubs)}`,
      ...args,
    ], dir);

    // Vulkan SDK works directly with no consent flag and zero warnings.
    for (const [label, extra] of [
      ['vk-direct', ['-DTEST_PARTICLES=ON']],
      ['vk-primary', ['-DRAYSYNAPSE_VULKAN=ON']],
      ['vk-legacy', ['-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON']],
    ]) {
      const r = consume(label, vkSdk, ...extra);
      const out = r.stdout + r.stderr;
      assert.equal(r.status, 0, `${label}: ${out}`);
      assert.match(out, /-- BACKEND=Vulkan\|IS_VULKAN=ON/);
      if (label === 'vk-direct') {
        assert.match(out, /-- STAGED=raysynapse-particle-shaders/);
        assert.match(out, /-- STAGED=raysynapse-particle-interaction-shaders/);
      }
      assert.doesNotMatch(out, /CMake Warning|experimental/i, `${label}: unexpected warning`);
    }

    // Vulkan SDK rejects browser misuse, explicit non-Vulkan requests and conflicting flags.
    for (const [label, extra, pattern] of [
      ['vk-emscripten', ['-DSIMULATE_EMSCRIPTEN=1'], /native Vulkan.*WebGPU/is],
      ['vk-off', ['-DRAYSYNAPSE_VULKAN=OFF'], /targets native Vulkan/i],
      ['vk-legacy-off', ['-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF'], /targets native Vulkan/i],
      ['vk-conflict', ['-DRAYSYNAPSE_VULKAN=ON', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF'], /conflicts with legacy/i],
    ]) {
      const r = consume(label, vkSdk, ...extra);
      assert.notEqual(r.status, 0, `${label} must fail`);
      assert.match(r.stdout + r.stderr, pattern, label);
    }

    // Non-Vulkan D3D12 SDK succeeds by default or with RAYSYNAPSE_VULKAN=OFF, rejects explicit Vulkan requests.
    for (const [label, extra] of [
      ['dx-direct', ['-DSIMULATE_WIN32=1']],
      ['dx-off', ['-DSIMULATE_WIN32=1', '-DRAYSYNAPSE_VULKAN=OFF']],
    ]) {
      const r = consume(label, dxSdk, ...extra);
      const out = r.stdout + r.stderr;
      assert.equal(r.status, 0, `${label}: ${out}`);
      assert.match(out, /-- BACKEND=D3D12\|IS_VULKAN=OFF/);
    }
    for (const [label, extra] of [
      ['dx-vk-on', ['-DSIMULATE_WIN32=1', '-DRAYSYNAPSE_VULKAN=ON']],
      ['dx-legacy-on', ['-DSIMULATE_WIN32=1', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON']],
    ]) {
      const r = consume(label, dxSdk, ...extra);
      assert.notEqual(r.status, 0, `${label} must fail`);
      assert.match(r.stdout + r.stderr, /built without Vulkan/i, label);
    }
    const dxParticles = consume('dx-particles', dxSdk, '-DSIMULATE_WIN32=1', '-DTEST_PARTICLES=ON');
    assert.notEqual(dxParticles.status, 0, 'non-Vulkan SDK must reject raysynapse_stage_particles');
    assert.match(dxParticles.stdout + dxParticles.stderr, /raysynapse_stage_particles requires RAYSYNAPSE_VULKAN/);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('Standalone compile.cmake supports RAYSYNAPSE_VULKAN, legacy alias and conflict detection', { skip: !cmake && 'needs CMake' }, () => {
  const dir = mkdtempSync(join(tmpdir(), 'raysynapse-vk-standalone-'));
  try {
    const isolated = join(dir, 'isolated');
    mkdirSync(isolated, { recursive: true });
    copyFileSync(join(root, 'raysynapse/device/compile.cmake'), join(isolated, 'compile.cmake'));
    const script = join(dir, 'check.cmake');
    writeFileSync(script, `include("${cmakePath(join(isolated, 'compile.cmake'))}")
_raysynapse_is_vulkan(_vk)
message(STATUS "IS_VULKAN=\${_vk}")
`);
    for (const [label, args, want] of [
      ['default', [], 'OFF'],
      ['primary', ['-DRAYSYNAPSE_VULKAN=ON'], 'ON'],
      ['legacy', ['-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON'], 'ON'],
      ['sdk-vk', ['-DRaySynapse_DEVICE_BACKEND=Vulkan'], 'ON'],
      ['sdk-dx', ['-DRaySynapse_DEVICE_BACKEND=D3D12', '-DRAYSYNAPSE_VULKAN=ON'], 'OFF'],
    ]) {
      const r = runCmake([...args, '-P', script], dir);
      assert.equal(r.status, 0, `${label}: ${r.stdout + r.stderr}`);
      assert.match(r.stdout, new RegExp(`-- IS_VULKAN=${want}`), label);
    }
    const fail = runCmake(['-DRAYSYNAPSE_VULKAN=ON', '-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=OFF', '-P', script], dir);
    assert.notEqual(fail.status, 0);
    assert.match(fail.stdout + fail.stderr, /conflicts with legacy\s+RAYSYNAPSE_EXPERIMENTAL_VULKAN/);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
