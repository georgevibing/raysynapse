// SPDX-License-Identifier: MIT
// A browser may answer with several hundred kilobytes when the driver refuses a shader. Such a message once went over
// the memory of the game. This sends some through the bridge between WebGPU and WebAssembly, in Node and without a
// graphics card. It needs em++ in the path. RAYSYNAPSE_REQUIRE_EMSDK=1 fails without it instead of skipping.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';

const source = fileURLToPath(new URL('../raysynapse/device/webgpu/brief-tests.cpp', import.meta.url)), shell = process.platform === 'win32';
const missing = spawnSync('em++', ['--version'], { shell }).status !== 0;
const skip = missing && !process.env.RAYSYNAPSE_REQUIRE_EMSDK ? 'em++ is not in the path' : false;

test('a long message of the browser stays out of the memory of the game', { skip }, () => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-messages-')), program = join(folder, 'messages.cjs');
  try {
    // The stack that Emscripten gives a program that does not ask for more.
    const built = spawnSync('em++', ['-std=c++23', '-O2', '-Wall', '-Wextra', source, '--use-port=emdawnwebgpu', '-sENVIRONMENT=node',
      '-sSTACK_SIZE=65536', '-o', program], { shell, encoding: 'utf8', timeout: 600000 });
    assert.equal(built.status, 0, built.stderr);
    const ran = spawnSync(process.execPath, [program], { encoding: 'utf8', timeout: 60000 });
    assert.equal(ran.status, 0, ran.stdout + ran.stderr);
    assert.match(ran.stdout, /long messages: ok/);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});
