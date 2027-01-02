// Compile the actual vendor-free production policies and both disabled adapters.
// No card, DLL, interface SDK, network, or vendor license acceptance is needed.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '..');
const directory = join(root, 'raysynapse/device/d3d12/upscale');
const output = join(root, 'out/upscaling-vendors');

test('recording vendors exercise production lifecycle and refusal policy without a card', { timeout: 180000 }, () => {
  mkdirSync(output, { recursive: true });
  const windows = process.platform === 'win32';
  const executable = join(output, windows ? 'vendor-tests.exe' : 'vendor-tests');
  const sources = ['vendor-tests.cpp', 'amd-tests.cpp', 'amd.cpp', 'dlss.cpp', 'runtime.cpp'].map(name => join(directory, name));
  const compiler = process.env.CXX || (windows ? 'cl.exe' : 'c++');
  const args = windows
    ? ['/nologo', '/std:c++latest', '/EHsc', '/W4', '/WX', '/permissive-', '/utf-8', ...sources, `/Fe:${executable}`]
    : ['-std=c++23', '-O1', '-Wall', '-Wextra', '-Wpedantic', '-Werror', ...sources, '-o', executable];
  const compile = spawnSync(compiler, args, { cwd: output, encoding: 'utf8', timeout: 150000, maxBuffer: 8 * 1024 * 1024 });
  assert.ifError(compile.error);
  assert.equal(compile.status, 0, `Portable vendor compilation failed\n${compile.stdout}${compile.stderr}`);
  const run = spawnSync(executable, [], { cwd: root, encoding: 'utf8', timeout: 20000, maxBuffer: 1024 * 1024 });
  assert.ifError(run.error);
  assert.equal(run.status, 0, `${run.stdout}${run.stderr}`);
  assert.match(run.stdout, /Vendor contracts:.*passed/);
});

const interfaces = [
  {
    name: 'streamline.cmake', helper: 'streamline_header', variable: 'RAYSYNAPSE_STREAMLINE_INTERFACE_DIR', root: 'SL_ROOT',
    definitions: 'set(SL_VERSION "v2.14.16")',
    url: 'https://raw.githubusercontent.com/NVIDIA-RTX/Streamline/${SL_VERSION}/${path}',
    pins: [
      ['include/sl_appidentity.h', '1337385ac9867d66fa6beb34c750e79aaf25a74a156a47e83f24937299dade87'],
      ['include/sl_consts.h', '17de74afda2cb96204ff380464bed926f660d92015fe0304dff4e329509c88b9'],
      ['include/sl_core_api.h', '328dc3a2c1dee579c200ca97e2d5b1ec38c893be4ba2745ef5ad506af7172e81'],
      ['include/sl_core_types.h', 'f420cb052ce14489fc9fa0d933c3ed81a010deb01fa13b1aa8d45da1c5ba3234'],
      ['include/sl_device_wrappers.h', 'af7741305b1a468c3a83efaa2005ecd53d2ffd7aadb8ec6868c9dcb4a8a8e3a1'],
      ['include/sl_dlss.h', 'd2c8c61fa71794c8ba424cebce5b3079ebfab8e47ed98b4b00cf8b257ecfd6b5'],
      ['include/sl_dlss_d.h', '6e51cf9815301c597d0657970a668147e34a20db5a76d0af254ec11248f5c4fe'],
      ['include/sl_result.h', '2a0f6c12863bdc00b38910a5ec85d1f083c5671ee817a920afe626ac2a9100f7'],
      ['include/sl_struct.h', '28deda67ea1a74371dd4f33ff4842b7db03b2db007001da6db06f6982297928d'],
      ['include/sl_version.h', '2a43f565b45a07d4a4259dc61038ec93a7fb8ce7cb3509ea1fbeeb217f9a1ce8'],
      ['include/sl.h', 'e1e81a7428d15b30db37587e9469bd68a56d630d820a4accec0aee3b17e157dd'],
      ['license.txt', '7b6f23e7d6f3ad6292f9308d2b42cdc3d82ae4e9b2abb55f230279d83bedd43d'],
    ],
  },
  {
    name: 'amd.cmake', helper: 'fsr_signed_header', variable: 'RAYSYNAPSE_FSR_SIGNED_INTERFACE_DIR', root: 'AMD_ROOT',
    definitions: 'set(AMD_COMMIT "7539ae8b6568ad29ed78a753404351daf3b5cca7")',
    url: 'https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/${AMD_COMMIT}/Kits/FidelityFX/${path}',
    pins: [
      ['api/include/ffx_api.h', '4d9dcf243ef5efbf03340a02f16b51a22053243a22e8a9a0b3ce91c26982b4bf'],
      ['api/include/ffx_api_types.h', '53f07c113a9ba493f297656e4481b6539aed0afc9f3cc8da682aa477d270c46c'],
      ['api/include/dx12/ffx_api_dx12.h', 'c9afbc3c4c673723e9e5369a666f0ff54560543b5a93537f8ff453bf1c3bf530'],
      ['upscalers/include/ffx_upscale.h', '13091e7fe5fd9c82b1fb7c044b9f08f664d9653f599d2ea500738709236fca4d'],
    ],
  },
];

test('optional builds fetch only allowlisted hash-pinned MIT interfaces, never programs', () => {
  for (const entry of interfaces) {
    const cmake = readFileSync(join(directory, entry.name), 'utf8');
    assert.ok(cmake.includes(entry.definitions));
    assert.ok(cmake.includes(entry.url));
    const calls = [...cmake.matchAll(new RegExp(`^${entry.helper}\\(([^ ]+) ([a-f0-9]{64})\\)`, 'gm'))];
    assert.deepEqual(calls.map(match => [match[1], match[2]]), entry.pins);
    assert.equal((cmake.match(/file\s*\(\s*DOWNLOAD/gi) || []).length, 1);
    assert.match(cmake, /TLS_VERIFY ON/);
    assert.ok(
      /EXPECTED_HASH "SHA256=\$\{checksum\}"/.test(cmake) ||
      (/STATUS\s+\w+/.test(cmake) && /file\(SHA256 "\$\{file\}" actual\)/.test(cmake) && /actual STREQUAL checksum/.test(cmake)),
      `${entry.name} must verify SHA-256 of downloaded headers`,
    );
    assert.match(cmake, /file\(SHA256 "\$\{supplied\}" actual\)/);
    assert.doesNotMatch(cmake, /FetchContent|ExternalProject|\.dll["\s)]/i);
  }
  assert.match(readFileSync(join(directory, 'amd.cmake'), 'utf8'), /set\(AMD_VERSION "v2\.4\.0"\)/);
  const interfaceText = readFileSync(join(directory, 'vendor.hpp'), 'utf8');
  assert.doesNotMatch(interfaceText, /#include\s*[<"](?:sl\.|ffx_|windows\.h|d3d12\.h)/);
});

function cmakePath(path) { return `[==[${path.replaceAll('\\', '/')}]==]`; }
function runCmake(script, file) {
  writeFileSync(file, `cmake_minimum_required(VERSION 3.28)\n${script}\n`);
  const result = spawnSync('cmake', ['-P', file], { encoding: 'utf8', timeout: 5000 });
  assert.ifError(result.error);
  return result;
}

test('supplied interface folders fail closed and verified automatic caches need no download', () => {
  mkdirSync(output, { recursive: true });
  const temporary = mkdtempSync(join(output, 'interfaces-'));
  try {
    for (const entry of interfaces) {
      const source = readFileSync(join(directory, entry.name), 'utf8');
      const helper = source.match(new RegExp(`function\\(${entry.helper} path checksum\\)[\\s\\S]*?endfunction\\(\\)`))?.[0];
      assert.ok(helper);
      const fixture = join(temporary, entry.helper);
      const supplied = join(fixture, 'supplied');
      const cache = join(fixture, 'cache');
      const bytes = 'pinned MIT interface fixture\n';
      const hash = createHash('sha256').update(bytes).digest('hex');
      mkdirSync(supplied, { recursive: true });
      mkdirSync(cache, { recursive: true });
      const script = `${entry.definitions}\nset(${entry.root} ${cmakePath(cache)})\nset(${entry.variable} ${cmakePath(supplied)})\n${helper}\n${entry.helper}(interface.h ${hash})`;
      const invoke = value => runCmake(value, join(fixture, 'check.cmake'));
      let result = invoke(script);
      assert.notEqual(result.status, 0);
      assert.match(result.stderr, /Missing pinned/);
      assert.equal(existsSync(join(cache, 'interface.h')), false);
      writeFileSync(join(supplied, 'interface.h'), 'wrong hash\n');
      result = invoke(script);
      assert.notEqual(result.status, 0);
      assert.match(result.stderr, /Unexpected hash/);
      assert.equal(readFileSync(join(supplied, 'interface.h'), 'utf8'), 'wrong hash\n');
      assert.equal(existsSync(join(cache, 'interface.h')), false);
      writeFileSync(join(supplied, 'interface.h'), bytes);
      result = invoke(script);
      assert.equal(result.status, 0, result.stderr);
      assert.equal(readFileSync(join(cache, 'interface.h'), 'utf8'), bytes);
      // Reuse the automatic default cache with no offline-folder override.
      // This calls the real helper and must return before its network branch.
      result = invoke(script.replace(`set(${entry.variable} ${cmakePath(supplied)})`, `set(${entry.variable} "")`));
      assert.equal(result.status, 0, result.stderr);
      assert.equal(readFileSync(join(cache, 'interface.h'), 'utf8'), bytes);
    }
  } finally { rmSync(temporary, { recursive: true, force: true }); }
});

test('AMD notice extraction preserves the header notice verbatim', () => {
  mkdirSync(output, { recursive: true });
  const temporary = mkdtempSync(join(output, 'notice-'));
  try {
    const notice = 'This file is part of the FidelityFX SDK.\n\nCopyright (C) 2026 Advanced Micro Devices, Inc.\n \nPermission is hereby granted, free of charge.\nTHE SOFTWARE IS PROVIDED "AS IS".\n';
    mkdirSync(join(temporary, 'api/include'), { recursive: true });
    writeFileSync(join(temporary, 'api/include/ffx_api.h'), notice.split('\n').slice(0, -1).map(line => `// ${line}\n`).join('') + '\n#pragma once\n');
    const cmake = readFileSync(join(directory, 'amd.cmake'), 'utf8');
    const extraction = cmake.slice(cmake.indexOf('file(READ'), cmake.indexOf('set_property(TARGET'));
    const result = runCmake(`set(AMD_ROOT ${cmakePath(temporary)})\nset(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${cmakePath(temporary)})\n${extraction}`, join(temporary, 'notice.cmake'));
    assert.equal(result.status, 0, result.stderr);
    assert.equal(readFileSync(join(temporary, 'licenses/amd-fidelityfx-interface.txt'), 'utf8'), notice + '\n');
    const targets = readFileSync(join(directory, 'CMakeLists.txt'), 'utf8');
    assert.match(targets, /TARGET_FILE_DIR:\$\{target\}>\/licenses/);
    for (const target of ['raysynapse-upscale-tests', 'raysynapse-upscale-vendor-tests', 'raysynapse-upscale-proof'])
      assert.ok(targets.includes(`raysynapse_stage_upscale_notices(${target})`));
  } finally { rmSync(temporary, { recursive: true, force: true }); }
});
