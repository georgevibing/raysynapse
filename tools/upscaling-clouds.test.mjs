// SPDX-License-Identifier: MIT
// Shader/compiler and CPU execution checks for high-cloud masks and FSR atmosphere sky.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '..');
const read = file => readFileSync(join(root, file), 'utf8');
const cloudShader = 'engine/device/shaders/upscaling/upscale-clouds.slang';
const skyShader = 'engine/device/shaders/sky.slang';
const folder = join(root, 'out/upscaling-clouds-contracts');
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
  const targetFlags = target === 'hlsl' ? ['-profile', 'sm_6_5'] : ['-DWEB=1'];
  run(compiler, [source, '-stage', stage, '-entry', entry, '-target', target, '-matrix-layout-column-major', '-O2',
    ...targetFlags, ...flags, '-I', 'engine', '-o', file]);
  return readFileSync(file, 'utf8');
}
function wgslBindings(code) {
  return [...code.matchAll(/@binding\((\d+)\)\s*@group\((\d+)\)\s*var(?:<([^>]+)>)?\s+(\w+)\s*:\s*([^;]+);/g)]
    .map(([, binding, group, address, name, type]) => ({ binding: Number(binding), group: Number(group), address, name, type }))
    .sort((a, b) => a.group - b.group || a.binding - b.binding);
}
function hlslRegisters(code) {
  return [...code.matchAll(/:\s*register\(([^)]+)\)/g)]
    .map(([, reg]) => reg.replace(/\s+/g, ''))
    .sort();
}

test('high-cloud shaders compile cleanly to WGSL and HLSL with exact host layouts', { skip, timeout: 155000 }, () => {
  const pictureWgsl = compile(cloudShader, 'cloud-picture', 'previousClouds', 'compute', 'wgsl', ['-DCLOUD_PICTURE=1']);
  const maskWgsl = compile(cloudShader, 'cloud-mask', 'cloudMask', 'fragment', 'wgsl');
  const pictureSlots = wgslBindings(pictureWgsl);
  assert.deepEqual(pictureSlots.map(({ group, binding }) => `${group}:${binding}`),
    ['0:0', '0:1', '0:2', '0:4', '0:5', '0:6', '0:7', '0:8', '0:9', '0:10']);
  assert.equal(pictureSlots[0].address, 'uniform');
  assert.equal(pictureSlots[1].address, 'uniform');
  assert.equal(pictureSlots[2].type, 'sampler');
  assert.equal(pictureSlots[3].type, 'sampler');
  assert.match(pictureSlots[9].type, /^texture_storage_2d<rgba16float, write>$/);
  assert.match(pictureWgsl, /@compute\s+@workgroup_size\(8, 8, 1\)/);

  const maskSlots = wgslBindings(maskWgsl);
  assert.deepEqual(maskSlots.map(({ group, binding }) => `${group}:${binding}`),
    ['0:0', '0:1', '0:2', '0:5', '0:6', '0:7']);
  assert.equal(maskSlots[0].address, 'uniform');
  assert.equal(maskSlots[1].address, 'uniform');
  assert.equal(maskSlots[2].type, 'sampler');
  for (const slot of maskSlots.slice(3)) assert.equal(slot.type, 'texture_2d<f32>');
  assert.match(maskWgsl, /@location\(0\)\s+\w+\s*:\s*vec2<f32>/);
  assert.doesNotMatch(maskWgsl, /textureStore|texture_storage/);

  const pictureHlsl = compile(cloudShader, 'cloud-picture', 'previousClouds', 'compute', 'hlsl', ['-DCLOUD_PICTURE=1']);
  const maskHlsl = compile(cloudShader, 'cloud-mask', 'cloudMask', 'fragment', 'hlsl');
  assert.deepEqual(hlslRegisters(pictureHlsl), ['b0', 'b1', 's0', 's1', 't0', 't1', 't2', 't3', 't4', 'u0']);
  assert.deepEqual(hlslRegisters(maskHlsl), ['b0', 'b1', 's0', 't0', 't1', 't2']);

  // The numbers of the shared table are those above.
  const host = read('engine/device/passes/upscale.hpp');
  assert.match(host, /return \{of, \{\.number = 5 \+ place, \.access = sample, \.place = place\}\};/);
  assert.match(host, /earlier\{sky, drift, cloud\(Resource::air, 0\), cloud\(Resource::fibres, 1\), cloud\(Resource::cells, 2\),\s*cloud\(Resource::wide, 3\), cloud\(Resource::optics, 4\), stores\(Resource::before, 10\)\}/);
  assert.match(host, /clouds\{sky, drift, cloud\(Resource::high, 0\), cloud\(Resource::before, 1\),\s*Read\{Resource::motion, \{\.number = 7,/);
  assert.match(host, /smooth\{\.number = 2, \.access = sampler\}, wrap\{\.number = 4, \.access = sampler, \.place = 1, \.repeats = true\}/);
  assert.match(host, /Step\{Program::drift, "upscale-cloud-picture", "previousClouds", "Upscale preceding cloud drift", bindings::earlier, bindings::filters\}/);
  assert.match(host, /Step\{Program::clouds, "upscale-cloud-mask", "cloudMask", "Upscale cloud masks", bindings::clouds, std::span\(bindings::filters\)\.first\(1\),/);
});

test('atmosphere FSR sky compiles cleanly to WGSL and HLSL reusing group 0 and states.mesh without s3', { skip, timeout: 155000 }, () => {
  const plainVsWgsl = compile(skyShader, 'plain-sky-vs', 'vsSky', 'vertex', 'wgsl', ['-DPHOTOMETRIC=1']);
  const plainPsWgsl = compile(skyShader, 'plain-sky-ps', 'psSky', 'fragment', 'wgsl', ['-DPHOTOMETRIC=1']);
  const atmoVsWgsl = compile(skyShader, 'atmo-sky-vs', 'vsSky', 'vertex', 'wgsl', ['-DUPSCALE_ATMOSPHERE=1']);
  const atmoPsWgsl = compile(skyShader, 'atmo-sky-ps', 'psSky', 'fragment', 'wgsl', ['-DUPSCALE_ATMOSPHERE=1']);
  assert.deepEqual(wgslBindings(plainPsWgsl).map(({ group, binding }) => `${group}:${binding}`), ['0:0', '0:2', '1:0']);
  assert.deepEqual(wgslBindings(atmoPsWgsl).map(({ group, binding }) => `${group}:${binding}`), ['0:0', '0:2', '0:11']);
  assert.doesNotMatch(plainPsWgsl, /atmosphereAtlas|atmosphereSky/);
  assert.doesNotMatch(atmoPsWgsl, /@group\(1\)/, 'atmosphere sky needs no second bind group');
  assert.equal(wgslBindings(plainVsWgsl).length, wgslBindings(atmoVsWgsl).length);

  const plainPsHlsl = compile(skyShader, 'plain-sky-ps', 'psSky', 'fragment', 'hlsl', ['-DPHOTOMETRIC=1']);
  const atmoVsHlsl = compile(skyShader, 'atmo-sky-vs', 'vsSky', 'vertex', 'hlsl', ['-DUPSCALE_ATMOSPHERE=1']);
  const atmoPsHlsl = compile(skyShader, 'atmo-sky-ps', 'psSky', 'fragment', 'hlsl', ['-DUPSCALE_ATMOSPHERE=1']);
  assert.deepEqual(hlslRegisters(plainPsHlsl), ['b0', 's0', 't1']);
  assert.deepEqual(hlslRegisters(atmoVsHlsl), ['b0', 'b1']);
  assert.deepEqual(hlslRegisters(atmoPsHlsl), ['b0', 's0', 't4,space1']);
  assert.doesNotMatch(atmoPsHlsl, /register\(s3\)/, 'states.mesh only provides s0..s2');
});

// Execute Slang's actual cloudMask shader on its CPU target. The one-pixel textures
// only supply data; no mask arithmetic or depth guard is reimplemented here.
function cpuCloudProbe(mutation = null) {
  const stem = mutation ? `cloud-${mutation}` : 'cloud-probe';
  let include = join(root, cloudShader);
  if (mutation) {
    include = join(folder, `${stem}-src.slang`);
    let source = read(cloudShader)
      .replaceAll('#include "../open-sky.slang"', `#include "${join(root, 'engine/device/shaders/open-sky.slang').replaceAll('\\', '/')}"`)
      .replaceAll('#include "../open-sky-high.slang"', `#include "${join(root, 'engine/device/shaders/open-sky-high.slang').replaceAll('\\', '/')}"`);
    if (mutation === 'no-depth') {
      assert.match(source, /if\(sceneMotion\.Load\(int3\(int2\(position\.xy\),0\)\)\.w<59400\.\) return 0\.;/);
      source = source.replace(/if\(sceneMotion\.Load\(int3\(int2\(position\.xy\),0\)\)\.w<59400\.\) return 0\.;/, '');
    } else if (mutation === 'fixed-scale') {
      assert.match(source, /float scale=max\(1e-4,skyBehind\(\)\);/);
      source = source.replace(/float scale=max\(1e-4,skyBehind\(\)\);/, 'float scale=1.;');
    }
    writeFileSync(include, source);
  }
  const source = join(folder, `${stem}.slang`);
  writeFileSync(source, `#include "${include.replaceAll('\\', '/')}"
RWStructuredBuffer<float4> probeResult;
[numthreads(1,1,1)] void probe(uint3 id:SV_DispatchThreadID) {
    float2 m=cloudMask(float4(.5,.5,0,1));
    probeResult[0]=float4(m,0,0);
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
    int width = 16, height = 16;
    TextureDimensions GetDimensions(int = -1) override { TextureDimensions d{}; d.width=width; d.height=height; d.numberOfLevels=1; return d; }
    void Load(const int32_t* p, void* out, size_t bytes) override {
        if(p[0] || p[1] || p[2] || bytes!=sizeof(value)) std::abort();
        std::memcpy(out,&value,bytes);
    }
    void Sample(SamplerState,const float*,void* out,size_t bytes) override {
        if(bytes!=sizeof(value)) std::abort();
        std::memcpy(out,&value,bytes);
    }
    void SampleLevel(SamplerState,const float*,float,void* out,size_t bytes) override {
        if(bytes!=sizeof(value)) std::abort();
        std::memcpy(out,&value,bytes);
    }
};
int main() {
    ${symbol('SkyFrame')} sky{}; ${symbol('CloudConstants')} clouds{}; ${symbol('GlobalParams')} globals{};
    Pixel currentHigh, beforeRead, motion; PixelValue output[1]{};
    sky.${symbol('screen')}=PixelValue(32,32,1.f/32,1.f/32);
    sky.${symbol('sun')}=PixelValue(0,1,0,0);
    sky.${symbol('sunLight')}=PixelValue(1,4,1,0);
    sky.${symbol('clock')}=PixelValue(0,0,0,1);
    clouds.${symbol('used')}=PixelValue(16,16,0,0);
    globals.${symbol('sky')}=&sky; globals.${symbol('clouds')}=&clouds;
    globals.${symbol('currentHigh')}.texture=&currentHigh;
    globals.${symbol('beforeRead')}.texture=&beforeRead;
    globals.${symbol('sceneMotion')}.texture=&motion;
    globals.${symbol('probeResult')}={output,1};
    ComputeThreadVaryingInput thread{};
    const auto eval=[&](PixelValue a, PixelValue b, float depth, float exposure) {
        sky.${symbol('clock')}.w=exposure;
        currentHigh.value=a; beforeRead.value=b; motion.value=PixelValue(0,0,depth,depth);
        probe_Thread(&thread,nullptr,&globals);
        return output[0];
    };
    const auto close=[](float a,float b){return std::abs(a-b)<1e-4f;};
    const auto expect=[&](const char* name, PixelValue got, float rx, float ry) {
        if(!close(got.x,rx)||!close(got.y,ry)) {
            std::fprintf(stderr,"%s: got (%g,%g), expected (%g,%g)\\n",name,got.x,got.y,rx,ry);
            std::exit(1);
        }
    };
    expect("clear sky/horizon stays unmasked", eval({0,0,0,0}, {0,0,0,0}, 60000.f, 1.f), 0.f, 0.f);
    expect("unchanged cloud on pure turn stays unmasked", eval({.2f,.25f,.3f,.4f}, {.2f,.25f,.3f,.4f}, 60000.f, 1.f), 0.f, 0.f);
    expect("surface pixel keeps its own mask", eval({.5f,.5f,.5f,.8f}, {0,0,0,0}, 12.5f, 1.f), 0.f, 0.f);
    expect("drifted cloud caps reactive at 0.9 and coverage at 1", eval({1.2f,1.2f,1.2f,.5f}, {0,0,0,.5f}, 60000.f, 1.f), .9f, 1.f);
    expect("opacity-only change masks proportionally", eval({.2f,.2f,.2f,.7f}, {.2f,.2f,.2f,.3f}, 60000.f, 1.f), .4f, .4f);
    // skyBehind() = 0.04 * exposure * 4 = 0.16 * exposure.
    const auto dim = eval({.08f,.08f,.08f,.3f}, {0,0,0,.3f}, 60000.f, 1.f);
    const auto bright = eval({8.f,8.f,8.f,.3f}, {0,0,0,.3f}, 60000.f, 100.f);
    expect("dim drift scales by skyBehind", dim, .5f, .5f);
    expect("exposure invariance across 100x exposure", bright, dim.x, dim.y);
    return 0;
}
`);
  const binary = join(folder, `${stem}-host${process.platform === 'win32' ? '.exe' : ''}`);
  run(cxx, ['-std=c++17', '-O1', host, '-o', binary]);
  return spawnSync(binary, [], { encoding: 'utf8', timeout: 10000 });
}

test('cloudMask CPU probe preserves clear sky/surfaces, detects drift and is exposure-invariant', { skip: cpuSkip, timeout: 210000 }, () => {
  mkdirSync(folder, { recursive: true });
  const good = cpuCloudProbe();
  assert.ifError(good.error);
  assert.equal(good.status, 0, good.stdout + good.stderr);
  const noDepth = cpuCloudProbe('no-depth');
  assert.ifError(noDepth.error);
  assert.equal(noDepth.status, 1);
  assert.match(noDepth.stderr, /surface pixel keeps its own mask/);
  const fixedScale = cpuCloudProbe('fixed-scale');
  assert.ifError(fixedScale.error);
  assert.equal(fixedScale.status, 1);
  assert.match(fixedScale.stderr, /dim drift scales by skyBehind|exposure invariance/);
});
