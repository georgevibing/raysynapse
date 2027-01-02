// SPDX-License-Identifier: MIT
// Portable packaged-lock parser and invented file fixtures, without vendor code.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';

test('packaged provider JSON feeds the native identity contract and refuses malformed files', { timeout: 180000 }, () => {
  const root = resolve(import.meta.dirname, '..'), directory = join(root, 'raysynapse/device/d3d12/upscale');
  const output = join(root, 'out/upscaling-vendors/runtime-locks');
  mkdirSync(output, { recursive: true });
  const windows = process.platform === 'win32', binary = join(output, windows ? 'runtime-tests.exe' : 'runtime-tests');
  const sources = ['runtime-json-tests.cpp', 'runtime-json.cpp', 'runtime.cpp'].map(name => join(directory, name));
  const args = windows
    ? ['/nologo', '/std:c++latest', '/EHsc', '/W4', '/WX', '/permissive-', '/utf-8', ...sources, `/Fe:${binary}`]
    : ['-std=c++23', '-O1', '-Wall', '-Wextra', '-Wpedantic', '-Werror', ...sources, '-o', binary];
  const compile = spawnSync(process.env.CXX || (windows ? 'cl.exe' : 'c++'), args,
    { cwd: output, encoding: 'utf8', timeout: 150000, maxBuffer: 8 * 1024 * 1024 });
  assert.ifError(compile.error); assert.equal(compile.status, 0, compile.stdout + compile.stderr);
  const run = spawnSync(binary, [output], { cwd: root, encoding: 'utf8', timeout: 20000, maxBuffer: 1024 * 1024 });
  assert.ifError(run.error); assert.equal(run.status, 0, run.stdout + run.stderr);
  assert.match(run.stdout, /Packaged runtime locks:.*passed/);
});
