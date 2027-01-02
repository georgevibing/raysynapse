// SPDX-License-Identifier: MIT
// CPU/compiler only. No browser, GPU, network or downloaded compiler.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import test from 'node:test';
import { plainLoops, withoutIndents } from '../raysynapse/device/plain-loops.mjs';
import { lacks, slangc } from './shader-tools.mjs';

const root = resolve(import.meta.dirname, '..');
// CI fetches these four commits by their whole names, because it has no history.
const base = 'e0e6088794d4ea7ba38fab0a3adea2e41a0d56f7', introduced = 'fb513d6b4a09eed270dbe3a8d06d7544438fc9bd';
// Include later tiled shadows and grid lighting in both sides. A pinned
// revision keeps the control independent of the current checkout.
const lighting = 'e170db0d7a5a19511d62850a2fb3cb3b5b9a432c';
// Later the coarse half of a position came from a function that all programs
// share. The control takes that function and the one call, and nothing else.
const halves = '1870641e1fb4ea672de267cacb7080d8a4fbfa7e';
// In these commits the library is in a folder with another name.
const then = 'engine', now = path => path.replace(`${then}/`, 'raysynapse/');
const folder = join(root, 'out/upscaling-camera-contracts');
const skip = lacks('Slang') || (!existsSync(join(root, '.git')) && 'The pinned base source is available only in a checkout');

function run(command, args, timeout = 20000) {
  const result = spawnSync(command, args, { cwd: root, encoding: 'utf8', timeout, maxBuffer: 16 * 1024 * 1024 });
  assert.ifError(result.error);
  assert.equal(result.status, 0, `${command} ${args.join(' ')}\n${result.stdout}${result.stderr}`);
  return result;
}
function bindings(code) {
  const slots = [...code.matchAll(/@binding\((\d+)\)\s*@group\((\d+)\)/g)]
    .map(([, binding, group]) => `${group}:${binding}`).sort();
  assert.ok(slots.length, 'the emitted camera has resource bindings');
  return slots;
}

test('absent camera WGSL equals the base; optional cameras apply bias with the same bindings', { skip, timeout: 290000 }, () => {
  const started = Date.now(), pinned = join(folder, 'base');
  rmSync(pinned, { recursive: true, force: true });
  mkdirSync(folder, { recursive: true });
  const paths = run('git', ['ls-tree', '-r', '--name-only', lighting, '--', `${then}/device/shaders`, `${then}/materials`, `${then}/render`])
    .stdout.trim().split('\n').filter(path => /\.(?:slang|inl)$/.test(path));
  assert.ok(paths.includes(`${then}/device/shaders/transport.slang`));
  for (const path of paths) {
    const file = join(pinned, now(path));
    mkdirSync(dirname(file), { recursive: true });
    writeFileSync(file, run('git', ['show', `${lighting}:${path}`]).stdout);
  }
  // Reverse the exact historical camera change in the control copy only.
  // Never strip branches based on the code currently under test.
  const patch = join(folder, 'camera.patch');
  run('git', ['diff', '--no-ext-diff', `--output=${patch}`, base, introduced, '--',
    ...['mesh', 'transport', 'sky'].map(name => `${then}/device/shaders/${name}.slang`)]);
  assert.match(readFileSync(patch, 'utf8'), /\+#ifdef UPSCALE_CAMERA/);
  run('git', ['apply', '--no-index', '--reverse', '-p2', '--directory=out/upscaling-camera-contracts/base/raysynapse', patch]);
  const types = join(pinned, 'raysynapse/device/shaders/types.slang');
  const [half] = run('git', ['show', `${halves}:${then}/device/shaders/types.slang`]).stdout.match(/^float3 halfPart\(float3 value\) \{[^]*?^\}$/m);
  writeFileSync(types, `${readFileSync(types, 'utf8')}\n${half}\n`);
  const camera = join(pinned, 'raysynapse/device/shaders/transport.slang'), code = readFileSync(camera, 'utf8');
  const packed = 'float3 coarse=f16tof32(f32tof16(clamp(i.position,-65000.,65000.)));';
  assert.equal(code.split(packed).length, 2, 'the control packs a position once');
  writeFileSync(camera, code.replace(packed, 'float3 coarse=halfPart(clamp(i.position,-65000.,65000.));'));
  const rows = [
    { name: 'scene', entry: 'psScene', flags: [] },
    { name: 'pages', entry: 'psScene', flags: ['SHADOW_PAGES', 'CENTER_PAGES'] },
    { name: 'baked', entry: 'psScene', flags: ['SHADOW_PAGES', 'CENTER_PAGES', 'BAKED_LIGHT'] },
    { name: 'grid', entry: 'psScene', flags: ['SHADOW_PAGES', 'CENTER_PAGES', 'DIFFUSE_GRID'] },
    { name: 'cut', entry: 'psCutDepth', flags: ['SHADOW_PAGES', 'CENTER_PAGES', 'CUT_DEPTH'] },
  ];
  const compile = (source, row, kind) => {
    const file = join(folder, `${row.name}-${kind}.wgsl`);
    const args = [join(source, 'raysynapse/device/shaders/transport.slang'), '-stage', 'fragment', '-entry', row.entry,
      '-target', 'wgsl', '-matrix-layout-column-major', '-O2', '-DWEB=1', '-DPHOTOMETRIC=1',
      ...row.flags.map(flag => `-D${flag}=1`), ...(kind === 'biased' ? ['-DUPSCALE_CAMERA=1'] : []),
      '-I', join(source, 'raysynapse'), '-o', file];
    const result = run(slangc, args, Math.max(1, 280000 - (Date.now() - started)));
    assert.doesNotMatch(result.stderr, /warning\[/i, `${row.name}/${kind}: compiler warning`);
    const code = withoutIndents(plainLoops(readFileSync(file, 'utf8')));
    writeFileSync(file, code);
    return code;
  };
  for (const row of rows) {
    const before = compile(pinned, row, 'base'), current = compile(root, row, 'ordinary'), biased = compile(root, row, 'biased');
    assert.equal(current, before, `${row.name}: absent-option emitted text differs from ${base} with lighting at ${lighting}`);
    assert.deepEqual(bindings(biased), bindings(current), `${row.name}: the bias changes resource slots`);
    assert.doesNotMatch(current, /textureSampleBias\(/, `${row.name}: ordinary camera acquired bias`);
    assert.ok([...biased.matchAll(/textureSampleBias\(/g)].length >= (row.entry === 'psScene' ? 3 : 1),
      `${row.name}: all ordinary material maps use camera mip bias`);
    assert.match(biased, /spare(?:_\d+)?\s*\[\s*(?:[iu]32\()?0(?:u)?\)?\s*\]\s*\.x/, `${row.name}: bias comes from the planner's existing uniform slot`);
  }
});
