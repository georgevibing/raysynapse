// SPDX-License-Identifier: MIT
// Shader/compiler and CPU execution checks; attachment validation still runs in the browser.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '..');
const read = file => readFileSync(join(root, file), 'utf8');
const shader = 'engine/device/shaders/upscaling/upscale-masks.slang';
const folder = join(root, 'out/upscaling-blend-masks-contracts');
const compiler = process.env.SLANGC ?? join(root, 'out/tools/slang-2026.24/bin', process.platform === 'win32' ? 'slangc.exe' : 'slangc');
const skip = !existsSync(compiler) ? 'Set SLANGC to the local compiler; nothing is downloaded' : false;
const cxx = process.env.CXX ?? 'clang++';
const cpuSkip = skip || (spawnSync(cxx, ['--version'], { encoding: 'utf8' }).status !== 0 ? 'A local C++ compiler is needed for shader CPU execution' : false);

function run(command, args) {
  const result = spawnSync(command, args, { cwd: root, encoding: 'utf8', timeout: 50000, maxBuffer: 8 * 1024 * 1024 });
  assert.ifError(result.error);
  assert.equal(result.status, 0, `${command}: ${result.stdout}${result.stderr}`);
  assert.doesNotMatch(result.stdout + result.stderr, /\bwarning\b/i, `${command}: compiler warning`);
  return result;
}
function compile(source, name, entry, stage, target = 'wgsl', flags = []) {
  mkdirSync(folder, { recursive: true });
  const file = join(folder, `${name}.${target}`);
  run(compiler, [source, '-stage', stage, '-entry', entry, '-target', target, '-matrix-layout-column-major', '-O2',
    '-DWEB=1', ...flags, '-I', 'engine', '-o', file]);
  return readFileSync(file, 'utf8');
}
function bindings(code) {
  return [...code.matchAll(/@binding\((\d+)\)\s*@group\((\d+)\)\s*var(?:<([^>]+)>)?\s+(\w+)\s*:\s*([^;]+);/g)]
    .map(([, binding, group, address, name, type]) => ({ binding: Number(binding), group: Number(group), address, name, type }))
    .sort((a, b) => a.binding - b.binding);
}

test('all mask entries compile without warnings and use the existing host layouts without sampling their mask target', { skip, timeout: 155000 }, () => {
  const snapshot = compile(shader, 'snapshot', 'snapshot', 'compute', 'wgsl', ['-DUPSCALE_SNAPSHOT=1']);
  const composite = compile(shader, 'composite', 'composite', 'fragment');
  const reactive = compile(shader, 'reactive', 'reactive', 'fragment');
  for (const code of [snapshot, composite]) {
    const slots = bindings(code);
    assert.deepEqual(slots.map(({ group, binding }) => `${group}:${binding}`), ['0:0', '0:1', '0:2', '0:3', '0:4']);
    assert.equal(slots[0].address, 'uniform');
    assert.equal(slots[4].address, 'uniform');
    assert.equal(slots[1].type, 'texture_2d<f32>');
    assert.equal(slots[2].type, 'texture_2d<f32>');
    assert.doesNotMatch(code, /sampler|textureSample|reactiveCoverage/);
  }
  assert.match(bindings(snapshot)[3].type, /^texture_storage_2d<rgba16float, write>$/);
  assert.equal(bindings(composite)[3].type, 'texture_2d<f32>');
  assert.deepEqual(bindings(reactive), [], 'conservative coverage needs no sampled images');
  assert.match(snapshot, /@compute\s+@workgroup_size\(8, 8, 1\)/);
  assert.match(snapshot, /textureStore\(\(beforeWrite_\d+\),[^;]*composedScene_\d+\([^;]*textureLoad\(\(sceneMotion_\d+\)[^;]*\.w/);
  for (const code of [composite, reactive]) {
    assert.match(code, /@location\(0\) output_\d+ : vec2<f32>/);
    assert.doesNotMatch(code, /textureStore|texture_storage/);
  }
  const host = read('engine/device/passes/upscale.hpp');
  const slot = (name, number) => assert.match(host, new RegExp(`\\b${name}\\{Resource::${name}, \\{\\.number = ${number}, `), name);
  [['frame', 0], ['colour', 1], ['motion', 2], ['before', 3]].forEach(([name, number]) => slot(name, number));
  assert.match(host, /snapshot\{frame, colour, motion, stores\(Resource::before, 3\)\}/);
  assert.match(host, /composite\{frame, colour, motion, before\}/);
  assert.match(host, /sizes\{rhi::Slot\{\.number = 4, \.access = uniform,/);
  assert.match(host, /return \{of, \{\.number = number, \.access = store, \.format = rhi::Format::rgba16f\}\};/);
  assert.match(host, /Step\{Program::snapshot, "upscale-snapshot", "snapshot", "Upscale composite snapshot", bindings::snapshot, bindings::sizes\}/);
  for (const [name, table] of [['composite', 'composite'], ['coverage', 'coverage']])
    assert.match(host, new RegExp(`Step\\{Program::${name}, [^}]*bindings::${table}, [\\s\\S]*?Resource::mask,\\s*rhi::Format::rg8, rhi::Blend::most\\}`));
  assert.doesNotMatch(host, /Read\{Resource::mask|mask\{Resource::mask/, 'the mask-writing pass never binds its attachment for sampling');
  assert.match(read('engine/device/webgpu/scene-pass.cpp'), /const BlendState masks\{\.color = \{BlendOperation::Max/);
  assert.match(read('engine/device/upscaling.cmake'), /if\(name STREQUAL "upscale-snapshot"\)\s+set\(flags -DUPSCALE_SNAPSHOT=1\)/);
});

// Execute Slang's actual shared functions on its CPU target. The one-pixel
// textures below only supply data; no scene or mask arithmetic is reimplemented.
function cpuProbe(withoutCoverage = false) {
  const stem = withoutCoverage ? 'negative' : 'probe';
  let include = join(root, shader);
  if (withoutCoverage) {
    include = join(folder, 'no-coverage.slang');
    const source = read(shader);
    assert.match(source, /float coverage=sceneMotion\.Load\(int3\(p,0\)\)\.w!=before\.a \? 1\. : 0\.;/);
    writeFileSync(include, source.replace('#include "upscale-bridge.slang"', `#include "${join(root, 'engine/device/shaders/upscaling/upscale-bridge.slang').replaceAll('\\', '/')}"`)
      .replace(/float coverage=sceneMotion\.Load\(int3\(p,0\)\)\.w!=before\.a \? 1\. : 0\.;/, 'float coverage=0.;'));
  }
  const source = join(folder, `${stem}.slang`);
  writeFileSync(source, `#include "${include.replaceAll('\\', '/')}"
RWStructuredBuffer<float4> probeResult;
[numthreads(1,1,1)] void probe(uint3 id:SV_DispatchThreadID) {
    probeResult[0]=float4(composedScene(int2(0)),sceneMotion.Load(int3(0)).w);
    probeResult[1]=float4(composite(float4(.5,.5,0,1)),reactive(float4(0)));
}
`);
  const cpp = compile(source, stem, 'probe', 'compute', 'cpp');
  const symbol = name => {
    const found = cpp.match(new RegExp(`\\b${name}_\\d+\\b`));
    assert.ok(found, `CPU shader exposes ${name}`);
    return found[0];
  };
  const host = join(folder, `${stem}-host.cpp`);
  writeFileSync(host, `#include "${stem}.cpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using PixelValue = Vector<float, 4>;
struct Pixel final : ITexture {
    PixelValue value{};
    TextureDimensions GetDimensions(int = -1) override { TextureDimensions d{}; d.width=d.height=d.numberOfLevels=1; return d; }
    void Load(const int32_t* p, void* out, size_t bytes) override {
        if(p[0] || p[1] || p[2] || bytes!=sizeof(value)) std::abort();
        std::memcpy(out,&value,bytes);
    }
    void Sample(SamplerState,const float*,void*,size_t) override { std::abort(); }
    void SampleLevel(SamplerState,const float*,float,void*,size_t) override { std::abort(); }
};
int main() {
    ${symbol('Constants')} frame{}; ${symbol('BridgeConstants')} bridge{}; ${symbol('GlobalParams')} globals{};
    Pixel color,motion,before; PixelValue output[2]{};
    frame.${symbol('clear')}=PixelValue(.4f,.8f,1.2f,0); frame.${symbol('reserved')}[1].w=4;
    bridge.${symbol('renderSize')}=Vector<uint32_t,2>(1,1); bridge.${symbol('photometric')}=1;
    globals.${symbol('frame')}=&frame; globals.${symbol('bridge')}=&bridge;
    globals.${symbol('sceneColor')}.texture=&color; globals.${symbol('sceneMotion')}.texture=&motion;
    globals.${symbol('beforeRead')}.texture=&before; globals.${symbol('probeResult')}={output,2};
    ComputeThreadVaryingInput thread{};
    const auto check=[&](const char* name,PixelValue scene,float depth,PixelValue previous,PixelValue expected,float reactive,float coverage) {
        color.value=scene; motion.value=PixelValue(7,-3,11,depth); before.value=previous;
        probe_Thread(&thread,nullptr,&globals);
        const auto close=[](float a,float b){return std::abs(a-b)<.00001f;};
        if(!close(output[0].x,expected.x)||!close(output[0].y,expected.y)||!close(output[0].z,expected.z)||!close(output[0].w,depth)||
           !close(output[1].x,reactive)||!close(output[1].y,coverage)||!close(output[1].z,.9f)||!close(output[1].w,1.f)) {
            std::fprintf(stderr,"%s: rgb/depth=%g,%g,%g,%g mask=%g,%g\\n",name,output[0].x,output[0].y,output[0].z,output[0].w,output[1].x,output[1].y); std::exit(1);
        }
    };
    check("unchanged exposed opaque",{8,4,2,.25f},3,{2,1,.5f,3},{2,1,.5f,3},0,0);
    check("opaque alpha is not depth",{8,4,2,.8f},3,{2,1,.5f,3},{2,1,.5f,3},0,0);
    check("clear is already exposed",{4,2,1,.25f},0,{1.3f,1.1f,1.15f,0},{1.3f,1.1f,1.15f,0},0,0);
    check("equal-color new transparent surface",{8,4,2,.25f},4,{2,1,.5f,3},{2,1,.5f,4},.9f,1);
    check("relative bright radiance change",{16,4,2,1},3,{2,1,.5f,3},{4,1,.5f,3},.5f,.5f);
    bridge.${symbol('photometric')}=0;
    check("nonphotometric color is unscaled",{8,4,2,1},5,{8,4,2,5},{8,4,2,5},0,0);
    return 0;
}
`);
  const binary = join(folder, `${stem}-host${process.platform === 'win32' ? '.exe' : ''}`);
  run(cxx, ['-std=c++17', '-O1', host, '-o', binary]);
  return spawnSync(binary, [], { encoding: 'utf8', timeout: 10000 });
}

test('actual shader functions preserve canonical exposed RGB/depth and equal-color coverage; removing depth coverage fails', { skip: cpuSkip, timeout: 210000 }, () => {
  mkdirSync(folder, { recursive: true });
  const good = cpuProbe();
  assert.ifError(good.error);
  assert.equal(good.status, 0, good.stdout + good.stderr);
  const negative = cpuProbe(true);
  assert.ifError(negative.error);
  assert.equal(negative.status, 1);
  assert.match(negative.stderr, /equal-color new transparent surface/, 'the numerical case catches coverage omitted from the shader');
});
