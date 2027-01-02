// SPDX-License-Identifier: MIT
// node --test tools/focus-bindings.test.mjs. No GPU, graphics SDK or downloads.
// Check the slots the compiler emits. A driver run must still verify the bound views.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { dxil, spirv, wgsl } from './staging/bindings.mjs';
import { lacks, slangc } from './shader-tools.mjs';

const root = resolve(import.meta.dirname, '..');

function cmake(...args) {
  const result = spawnSync('cmake', args, { cwd: root, encoding: 'utf8', timeout: 180000 });
  assert.ifError(result.error);
  assert.equal(result.status, 0, `cmake ${args.join(' ')}\n${result.stdout}${result.stderr}`);
}

function checkFormats(dir) {
  // Sampled focus shares and stencil are unsigned, but the views have
  // different widths. Storage images must retain their exact formats.
  const unknown = 0, rgba16f = 2, rgba32ui = 30, rgba16ui = 31;
  for (const [name, slot, scalar, ms, sampled, format] of [
    ['focus-ps', '0:5', 'u32', 0, 1, unknown],
    ['outline-find-ps', '0:2', 'u32', 0, 1, unknown],
    ['outline-find4-ps', '0:2', 'u32', 1, 1, unknown],
    ['focus-half', '0:6', 'f32', 0, 2, rgba16f],
    ['focus-half', '0:7', 'u32', 0, 2, rgba16ui],
  ]) {
    const file = join(dir, `${name}.spv`);
    const check = data => {
      const image = spirv(data).types.get(slot);
      assert.ok(image, `ARC-06 ${file} missing image at ${slot}`);
      const { formatOffset, ...actual } = image;
      assert.deepEqual(actual, { scalar, dim: 1, ms, sampled, format },
        `ARC-06 ${file} image type or format mismatch at ${slot}`);
      return formatOffset;
    };
    const data = readFileSync(file);
    const offset = check(data);
    // Recreate the bad sampled format, or strip a required storage format.
    const wrong = Buffer.from(data);
    wrong.writeUInt32LE(sampled === 1 ? rgba32ui : unknown, offset);
    assert.throws(() => check(wrong), /image type or format mismatch/);
    check(data);
  }
}

for (const [backend, extension, inspect] of [
  ['D3D12', 'dxil', data => dxil(data, { typedTexturesOnly: true })],
  ['Vulkan', 'spv', data => spirv(data).slots], ['WebGPU', 'wgsl', wgsl],
]) {
  const direct = backend === 'D3D12';
  const skip = lacks('CMake', 'Ninja', 'Slang') || (direct && process.platform !== 'win32' && 'Run the DXIL check on Windows with DXC');
  const checks = backend === 'Vulkan' ? 'focus and outline bindings, sampled formats and storage formats' : 'focus bindings';
  test(`ARC-06 ${backend} validates emitted ${checks}`, { skip }, () => {
    const out = join(root, 'out');
    mkdirSync(out, { recursive: true });
    const dir = mkdtempSync(join(out, 'focus-bindings-'));
    cmake('-S', 'tools/staging/focus', '-B', dir, '-G', 'Ninja', `-DRAYSYNAPSE_NODE=${process.execPath}`, `-DSLANGC=${resolve(slangc)}`);
    cmake('--build', dir, '--target', backend, '--parallel', '1');
    if (backend === 'Vulkan') checkFormats(join(dir, 'shaders'));

    const staged = join(dir, `focus-half.${extension}`);
    const slots = name => {
      copyFileSync(join(dir, 'shaders', `focus-${name}.${extension}`), staged);
      return inspect(readFileSync(staged)).sort();
    };
    const shares = direct ? 'u1' : '0:7';
    const checkHalf = actual => {
      assert.ok(actual.includes(shares), `ARC-06 ${staged} missing shares binding ${shares}. Stage focus-half.`);
      assert.deepEqual(actual, direct ? ['b0', 't0', 't1', 'u0', 'u1'] : ['0:0', '0:1', '0:2', '0:6', '0:7'],
        `ARC-06 ${staged} must bind the focus frame, picture, depth, colour and shares.`);
    };
    checkHalf(slots('half'));
    // A valid reduction kernel has one output. Stage it under the wrong name.
    const wrong = slots('level');
    assert.deepEqual(wrong, direct ? ['t0', 'u0'] : ['0:1', '0:6'], `ARC-06 ${backend} focus-level bindings`);
    assert.throws(() => checkHalf(wrong), /missing shares binding/);
    checkHalf(slots('half'));
    rmSync(dir, { recursive: true });
  });
}
