// SPDX-License-Identifier: MIT
// Registered with portable CTest and make test's tools/*.test.mjs. No browser or GPU.
// Set UPSCALING_WGSL_DIR to inspect an existing set, or SLANGC for a local compiler.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { plainLoops, withoutIndents } from '../engine/device/plain-loops.mjs';
import { checkLoops, checkProgram, contracts } from './upscaling-wgsl.mjs';

const root = resolve(import.meta.dirname, '..'), contract = contracts(readFileSync(join(root, 'engine/device/upscaling/fsr31.hpp'), 'utf8'));
const compiler = process.env.SLANGC ?? join(root, 'out/tools/slang-2026.24/bin', process.platform === 'win32' ? 'slangc.exe' : 'slangc');
const supplied = process.env.UPSCALING_WGSL_DIR;
const folder = resolve(supplied || process.env.UPSCALING_WGSL_OUT || join(root, 'out/upscaling-contracts'));
const skip = !supplied && !existsSync(compiler) ? 'Set SLANGC or UPSCALING_WGSL_DIR for the 18 emitted-program checks; no compiler is downloaded' : false;

test('all 18 FSR programs have bounded loops and the C++ bindings/formats', { skip, timeout: 290000 }, () => {
  mkdirSync(folder, { recursive: true });
  const started = Date.now(), records = [];
  for (const tier of ['narrow', 'wide']) for (const pass of contract.passes) {
    const file = join(folder, `${pass.stem}-${tier}.wgsl`);
    if (!supplied) {
      const args = [join(root, `engine/device/shaders/upscaling/${pass.stem}.slang`), '-stage', 'compute', '-entry', 'main', '-target', 'wgsl', '-matrix-layout-column-major', '-O2', '-DWEB=1', ...(tier === 'wide' ? ['-DFSR31_WIDE=1'] : []), '-o', file];
      const result = spawnSync(compiler, args, { encoding: 'utf8', timeout: Math.max(1, 280000 - (Date.now() - started)), maxBuffer: 8 * 1024 * 1024 });
      assert.ifError(result.error);
      assert.equal(result.status, 0, `${file}\n${result.stdout}${result.stderr}`);
      assert.doesNotMatch(result.stderr, /warning\[/i, `${file}: warnings cannot hide an unsupported format`);
      writeFileSync(file, withoutIndents(plainLoops(readFileSync(file, 'utf8'))));
    }
    const code = readFileSync(file, 'utf8');
    assert.equal(code, withoutIndents(plainLoops(code)), `${file}: run plain-loops.mjs before inspecting`);
    if (pass.stem === 'fsr31-prepare-reactivity')
      assert.match(code, /\* \(vec2<f32>\(UpscaleSize_0\(\)\) \/ vec2<f32>\(RenderSize_0\(\)\)\)/, `${file}: two steps put a lock one row off on some browsers`);
    records.push({ file: `${pass.stem}-${tier}.wgsl`, ...checkProgram(code, pass, tier, contract.resources) });
  }
  writeFileSync(join(folder, 'contracts.json'), JSON.stringify(records, null, 2) + '\n');
  assert.equal(records.length, 18);
});

const forLoop = (condition = 'i_1 < i32(9)', step = 'i_1 = i_1 + i32(1)', body = '') => `fn main() {
var i_0 : i32 = i32(0);
for(var i_1 : i32 = i_0; ${condition}; ${step}) { ${body} }
}`;

test('loop proof rejects dynamic bounds, wrapping counters and mutations', () => {
  assert.deepEqual(checkLoops(forLoop()), [9]);
  assert.throws(() => checkLoops(forLoop('i_1 < fsr.renderSize.x')), /fixed integer/);
  assert.throws(() => checkLoops(forLoop('i_1 <= i32(2147483647)')), /wrap/);
  assert.throws(() => checkLoops(forLoop(undefined, 'i_1 = i_1 - i32(1)')), /positive/);
  assert.throws(() => checkLoops(forLoop(undefined, undefined, 'i_1 = i32(0);')), /counter/);
  assert.throws(() => checkLoops(forLoop(undefined, undefined, 'i_1--;')), /counter/);
  assert.throws(() => checkLoops(forLoop('i_1 < i32(2147483646)', 'i_1 = i_1 + i32(64)').replace('i32(0)', 'i32(2147483640)')), /wrap/);
  assert.throws(() => checkLoops(forLoop(undefined, undefined, 'change(&i_1);')), /counter/);
  assert.throws(() => checkLoops(forLoop().replace('var i_0 : i32 = i32(0);', 'var i_0 : i32 = input; if(flag) { i_0 = i32(0); }')), /dominate/);
  assert.throws(() => checkLoops(forLoop().replace('var i_0 : i32 = i32(0);', 'var i_0 : i32 = i32(0); i_0--;')), /counter/);
  assert.throws(() => checkLoops('fn main(){loop { work(); }}'), /guard/);
  assert.throws(() => checkLoops('fn main(){while(true) { work(); }}'), /while/);
  assert.throws(() => checkLoops('fn main(){while true { work(); }}'), /while/);
});

test('residual Slang loops are proved even when they can exit early', () => {
  const code = `fn main() {
var i_0 : i32 = i32(0);
loop {
var live : bool;
if((i_0 < i32(4))) { live = flag; } else { live = false; }
if(live) {} else { break; }
if(stop) { return; }
var next : i32 = i_0 + i32(1);
i_0 = next;
}}
`;
  assert.deepEqual(checkLoops(code), [4]);
  assert.throws(() => checkLoops(code.replace('if(stop) { return; }', 'if(stop) { continue; }')), /continue/);
  assert.throws(() => checkLoops(code.replace('i_0 = next;', 'if(flag) { i_0 = next; }')), /unconditional/);
  assert.throws(() => checkLoops(code.replace('i_0 = next;', 'next = i32(0); i_0 = next;')), /temporary/);
});

test('binding proof catches wrong access, format, slot and omitted resources', () => {
  const pass = { stem: 'fixture', bindings: [{ kind: 'u', resource: 'farthestDepth', binding: 0 }], workgroup: [8, 8, 1] };
  const fields = Array.from({ length: 10 }, (_, i) => `@align(16) padding${i} : vec4<f32>,`).join('\n');
  const code = `struct Constants { ${fields}
@align(16) sceneAttachmentSize : vec2<i32>, paddingLast : vec2<i32>, @align(16) end : vec4<f32>, };
@binding(0) @group(0) var<uniform> fsr : Constants;
@binding(12) @group(0) var output : texture_storage_2d<r16float, write>;
@compute @workgroup_size(8, 8, 1) fn main() {}
`;
  assert.equal(checkProgram(code, pass, 'narrow', contract.resources).bindings, 2);
  assert.equal(checkProgram(code.replace('@binding(12) @group(0) var', '@group(0) @binding( 12)var'), pass, 'narrow', contract.resources).bindings, 2);
  assert.throws(() => checkProgram(code.replace(fields, ''), pass, 'narrow', contract.resources), /uniform byte size/);
  assert.throws(() => checkProgram(code.replace('};', 'extra : array<vec4<f32>,1>, };'), pass, 'narrow', contract.resources), /unparsed uniform/);
  assert.throws(() => checkProgram(code.replace('end :', '@size(32) end :'), pass, 'narrow', contract.resources), /unparsed uniform/);
  assert.throws(() => checkProgram(code.replace('r16float, write', 'r16float, read_write'), pass, 'narrow', contract.resources), /write-only/);
  assert.throws(() => checkProgram(code.replace('r16float, write', 'rgba32float, write'), pass, 'narrow', contract.resources), /bindings\/formats/);
  assert.throws(() => checkProgram(code.replace('@binding(12) @group(0)', '@binding(13) @group(0)'), pass, 'narrow', contract.resources), /bindings\/formats/);
  assert.throws(() => checkProgram(code.replace(/@binding\(12\) @group\(0\)[^;]+;/, ''), pass, 'narrow', contract.resources), /bindings\/formats/);
  const bufferPass = { ...pass, bindings: [{ kind: 'b', resource: 'locks', binding: 0, access: 'readBuffer' }] };
  const bufferCode = code.replace('var output : texture_storage_2d<r16float, write>', 'var<storage, read> output : array<u32>');
  assert.equal(checkProgram(bufferCode, bufferPass, 'narrow', contract.resources).bindings, 2);
  assert.throws(() => checkProgram(bufferCode.replace('array<u32>', 'array<vec4<f32>>'), bufferPass, 'narrow', contract.resources), /bindings\/formats/);
});
