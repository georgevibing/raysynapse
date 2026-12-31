// SPDX-License-Identifier: MIT
// CPU/compiler contracts only. No browser, GPU, network or downloaded compiler.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { plainLoops, withoutIndents } from '../engine/device/plain-loops.mjs';
import { checkLoops } from './upscaling-wgsl.mjs';

const root = resolve(import.meta.dirname, '..');
const source = join(root, 'engine/device/shaders/upscaling/upscale-finish.slang');
const finish = readFileSync(source, 'utf8');
const stock = readFileSync(join(root, 'engine/device/shaders/resolve.slang'), 'utf8');
const compiler = process.env.SLANGC ?? join(root, 'out/tools/slang-2026.24/bin', process.platform === 'win32' ? 'slangc.exe' : 'slangc');
const folder = join(root, 'out/upscaling-finish-contracts');
const clean = code => code.replace(/\/\/[^\n]*|\/\*[\s\S]*?\*\//g, '').replace(/\s+/g, '');

function body(code, name) {
  const start = code.indexOf('{', code.indexOf(`${name}(`));
  assert.ok(start >= 0, `missing ${name}`);
  let depth = 1;
  for (let at = start + 1; at < code.length; ++at) {
    if (code[at] === '{') ++depth;
    else if (code[at] === '}' && --depth === 0) return code.slice(start + 1, at);
  }
  assert.fail(`unclosed ${name}`);
}

test('display lens retains the stock bounded pattern and visibility kernel', () => {
  for (const helper of ['opticsReach', 'opticsDisk'])
    assert.equal(clean(body(finish, helper)), clean(body(stock, helper)), `${helper} changes the established lens filter`);
  for (const name of ['OPTICS_SEARCH', 'OPTICS_TAPS', 'OPTICS_BACKGROUND'])
    assert.equal(finish.match(new RegExp(`${name}=(\\d+(?:\\.)?);`))?.[1], stock.match(new RegExp(`${name}=(\\d+(?:\\.)?);`))?.[1], name);
  assert.match(body(finish, 'opticsGather'), /lerp\(opticsReach\(d,tap\),opticsReach\(d,own\),behind\)/);
  assert.match(body(finish, 'opticsGather'), /sum\+=lerp\(center,sharpColor\(float2\(p\)\+\.5\),weight\)/);
  assert.doesNotMatch(body(finish, 'opticsGather'), /frame\.jitter|frame\.screen/);
});

function displayUnits(code) {
  const surface = clean(body(code, 'opticsSurface'));
  assert.ok(surface.includes('(float2(pixel)+.5)*float2(bridge.renderSize)/float2(bridge.outputSize)+frame.jitter.xy*float2(bridge.renderSize)'), 'motion lookup must match the stable sharp-depth bridge');
  assert.ok(surface.includes('sharp.Load(int3(pixel,0)).a'), 'depth must come from the physical sharp alpha');
  assert.ok(surface.includes('if(depth<=0.&&mv.w>0.)depth=mv.w;'), 'rotating sky keeps its finite motion-depth sentinel');
  assert.ok(surface.includes('mv.xy*float2(bridge.outputSize)'), 'UV motion must become display pixels');
  assert.ok(surface.includes('covered&&mv.z>0.'), 'teleports and invalid previous positions must not streak');
  assert.doesNotMatch(surface, /frame\.screen|viewSpaceToMeters/);
}
test('lens uses physical depth and output-pixel motion, including spatial fallback and sky', () => {
  displayUnits(finish);
  assert.throws(() => displayUnits(finish.replace('mv.xy*float2(bridge.outputSize)', 'mv.xy*float2(bridge.renderSize)')), /display pixels/);
  assert.throws(() => displayUnits(finish.replace('if(depth<=0. && mv.w>0.) depth=mv.w;', '')), /sky/);
  const color = clean(body(finish, 'sharpColor'));
  assert.ok(color.startsWith('float3value;if(bridge.fromFsr!=0u)value=sharp.Load(int3(int2(position),0)).rgb;else{'));
  assert.ok(color.includes('composedScene(p+int2(1,0))'), 'allocation-independent spatial route still reads the scene');
});

function metering(code) {
  const color = clean(body(code, 'finishColor'));
  const meter = color.indexOf('floatluminance=dot(value,float3(.2126,.7152,.0722));');
  const glow = color.indexOf('value+=opticalBloom(int2(position),bloomExposureScale)');
  assert.ok(meter >= 0 && glow > meter, 'exposure metering must precede local bloom');
  assert.ok(color.endsWith('returnfloat4(value,luminance);'), 'display alpha must stay the pre-bloom luminance');
  assert.ok(color.includes('frame.finishBloom.y<.5&&frame.reserved[0].y<=0.'), 'inspection and measurement must remain sharp');
}
test('local bloom preserves the meter, reflected edge kernel and sharp input', () => {
  metering(finish);
  assert.throws(() => metering(finish.replace('float luminance=dot(value,float3(.2126,.7152,.0722));', 'float luminance=0.;')), /metering/);
  const bloom = body(finish, 'opticalBloom');
  assert.match(bloom, /int2 size=int2\(bridge.outputSize\)/);
  assert.match(bloom, /bloomIndex\(pixel\.x\+x,size\.x\),bloomIndex\(pixel\.y\+y,size\.y\)/);
  assert.match(bloom, /bloomGain\(peak\)\*bloomWeight\(x\)\*bloomWeight\(y\)/);
  assert.match(bloom, /sharpColor\(float2\(p\)\+\.5\)/);
  assert.doesNotMatch(bloom, /opticsGather/);
  assert.doesNotMatch(finish, /WTexture|RWTexture|\.Store\(/, 'finish must never overwrite sharp RGB/depth or history');
});

test('linear bloom uses the stock prior GPU exposure and leaves direct display independent', () => {
  assert.match(finish, /\[\[vk::binding\(0,1\)\]\] StructuredBuffer<float4> exposureStates : register\(t4\)/);
  const adaptation = /float4 state=exposureStates\[0\];\s*if\(frame.temporal.w>0\. && state.w>0\. && frame.reserved\[1\].x>0\.\)\s*bloomExposureScale=state.y\/frame.reserved\[1\].x;/;
  assert.match(finish, adaptation);
  assert.match(stock, adaptation);
  assert.equal(clean(finish.match(adaptation)?.[0] ?? ''), clean(stock.match(adaptation)?.[0] ?? ''), 'invalid state, manual mode and cuts retain the stock exposure rule');
  assert.match(body(finish, 'psLinear'), /float bloomExposureScale=1\.;/);
  assert.match(body(finish, 'psDisplay'), /finishColor\(position.xy,1\.\)/);
  assert.doesNotMatch(body(finish, 'psDisplay'), /exposureStates/);
  assert.match(body(finish, 'opticalBloom'), /frame.ambientExposure.w\*bloomExposureScale/);
  assert.match(body(finish, 'finishColor'), /frame.finishBloom.x\*\.25\/bloomExposureScale/);
});

test('optional display shaders compile with a linear-only exposure binding and bounded gathers', {
  skip: !existsSync(compiler) ? 'Set SLANGC to the local compiler; nothing is downloaded' : false,
  timeout: 90000,
}, () => {
  mkdirSync(folder, { recursive: true });
  const started = Date.now();
  for (const [entry, stage] of [['vsBridge', 'vertex'], ['psDisplay', 'fragment'], ['psLinear', 'fragment']]) {
    for (const target of ['wgsl', 'hlsl']) {
      const file = join(folder, `${entry}.${target}`);
      const args = [source, '-stage', stage, '-entry', entry, '-target', target, '-matrix-layout-column-major', '-O2',
        ...(target === 'wgsl' ? ['-DWEB=1'] : []), '-o', file];
      const result = spawnSync(compiler, args, { cwd: root, encoding: 'utf8', timeout: Math.max(1, 85000 - (Date.now() - started)), maxBuffer: 8 * 1024 * 1024 });
      assert.ifError(result.error);
      assert.equal(result.status, 0, `${entry}/${target}\n${result.stdout}${result.stderr}`);
      assert.doesNotMatch(result.stderr, /warning\[/i, `${entry}/${target}: compiler warning`);
      if (target !== 'wgsl') {
        // HLSL emission is source validation, not a DXIL/Windows claim.
        const code = readFileSync(file, 'utf8');
        if (entry === 'psLinear') assert.match(code, /StructuredBuffer<float4\s*>\s+exposureStates_\d+\s*:\s*register\(t4\)/);
        else assert.doesNotMatch(code, /exposureStates/);
        continue;
      }
      const code = withoutIndents(plainLoops(readFileSync(file, 'utf8')));
      writeFileSync(file, code);
      const bindings = [...code.matchAll(/@binding\((\d+)\)\s*@group\((\d+)\)/g)]
        .map(([, binding, group]) => `${group}:${binding}`).sort();
      assert.deepEqual(bindings, stage === 'vertex' ? [] : ['0:0', '0:1', '0:2', '0:3', '0:4', ...(entry === 'psLinear' ? ['1:0'] : [])], `${entry}: resource contract`);
      assert.doesNotMatch(code, /texture_storage|var<storage,\s*read_write>/);
      assert.ok(checkLoops(code).every(count => count <= 16), `${entry}: all runtime gathers retain the compact bound`);
    }
  }
});

const cxx = process.env.CXX ?? 'clang++';
function run(command, args) {
  const result = spawnSync(command, args, { cwd: root, encoding: 'utf8', timeout: 25000, maxBuffer: 8 * 1024 * 1024 });
  assert.ifError(result.error);
  assert.equal(result.status, 0, `${command}: ${result.stdout}${result.stderr}`);
}

test('compiled temporal masks keep signed depth and sky decisions at every tap with grid scheduling on and off', {
  skip: !existsSync(compiler) ? 'Set SLANGC to the local compiler; nothing is downloaded' : false,
  timeout: 90000,
}, () => {
  mkdirSync(folder, { recursive: true });
  const code = readFileSync(join(root, 'engine/device/shaders/temporal.slang'), 'utf8');
  const tile = code.slice(code.indexOf('float3 supersample(')).match(/#if !defined\(WEB\)[\s\S]*?(?=\s+DETAIL_LOOP for)/)?.[0];
  assert.match(tile, /#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE/);
  const mask = name => `uint ${name}(Reconstruction r,uint2 priorDetail[25]) {
    float2 pixel=float2(1.),fine=float2(5.);
    int2 base=int2(-1);
    uint first=0u;
    bool reusable=true;
    ${tile}
    return validMask;
}`;
  const probe = join(folder, 'mask-probe.slang');
  writeFileSync(probe, `
struct Reconstruction { float2 anchor,outline; float nearest; bool open; };
bool before(float a,float b) { ${body(stock, 'before')} }
float4 unpackDetail(uint2 v) { ${body(code, 'unpackDetail')} }
uint detailIndex(int2 p,float2 size) { ${body(code, 'detailIndex')} }
bool fits(Reconstruction r,float depth) { ${body(code, 'fits')} }
${mask('fallback')}
#define RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE 1
${mask('scheduled')}
RWStructuredBuffer<uint2> result;
[numthreads(1,1,1)] void probe(uint3 id:SV_DispatchThreadID) {
    Reconstruction r;
    r.anchor=float2(2.);
    r.outline=float2(id.y<2u ? 1. : 0.);
    r.open=id.y==0u;
    r.nearest=id.y==2u ? 1. : 0.;
    float depths[10]={0.,-2.,.98,.99,1.,1.96,1.98,2.02,2.04,3.};
    uint2 taps[25];
    for(uint t=0;t<25;++t) taps[t]=uint2(0,f32tof16(t==id.x ? depths[id.z] : 2.)<<16u);
    result[id.x+25*(id.y+4*id.z)]=uint2(fallback(r,taps),scheduled(r,taps));
}`);
  run(compiler, [probe, '-stage', 'compute', '-entry', 'probe', '-target', 'cpp', '-O2', '-o', join(folder, 'mask-probe.hpp')]);
  const host = join(folder, 'mask-probe.cpp');
  writeFileSync(host, `#include "mask-probe.hpp"
#include <cstdio>
int main() {
    Vector<uint32_t,2> masks[1000]{};
    GlobalParams_0 inputs{{masks,1000}};
    ComputeVaryingInput groups{{0,0,0},{25,4,10}};
    probe(&groups,nullptr,&inputs);
    // Bits in order: open outline, closed outline, near-to-anchor interval, anchor alone.
    constexpr unsigned accepts[]={1,3,0,7,7,7,15,15,3,3};
    for(unsigned i=0;i<1000;++i) {
        unsigned mode=i/25%4, sample=i/100, tap=i%25;
        unsigned expected=0x1ffffffu ^ ((accepts[sample]>>mode & 1u) ? 0u : (1u<<tap));
        if(masks[i].x!=expected || masks[i].y!=expected) {
            std::fprintf(stderr,"sample %u mode %u tap %u expected %x off %x on %x\\n",sample,mode,tap,expected,masks[i].x,masks[i].y);
            return 1;
        }
    }
}`);
  const binary = join(folder, `mask-probe${process.platform === 'win32' ? '.exe' : ''}`);
  run(cxx, ['-std=c++17', '-O1', host, '-o', binary]);
  run(binary, []);
});

test('compiled finish applies one adapted local bloom and preserves the meter', {
  skip: !existsSync(compiler) ? 'Set SLANGC to the local compiler; nothing is downloaded' : false,
  timeout: 90000,
}, () => {
  mkdirSync(folder, { recursive: true });
  const probe = join(folder, 'finish-probe.slang');
  writeFileSync(probe, `#include "${source.replaceAll('\\', '/')}"
RWStructuredBuffer<float4> probeResult;
[numthreads(1,1,1)] void probe(uint3 id:SV_DispatchThreadID) {
    probeResult[0]=psLinear(float4(2.5,2.5,0,1));
}
`);
  const cppFile = join(folder, 'finish-probe.cpp');
  run(compiler, [probe, '-stage', 'compute', '-entry', 'probe', '-target', 'cpp', '-matrix-layout-column-major', '-O2', '-o', cppFile]);
  const cpp = readFileSync(cppFile, 'utf8');
  const symbol = name => {
    const found = cpp.match(new RegExp(`\\b${name}_\\d+\\b`));
    assert.ok(found, `CPU shader exposes ${name}`);
    return found[0];
  };
  const host = join(folder, 'finish-probe-host.cpp');
  writeFileSync(host, `#include "finish-probe.cpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using PixelValue=Vector<float,4>;
struct Picture final : ITexture {
    PixelValue value{};
    bool patterned=false;
    TextureDimensions GetDimensions(int=-1) override { TextureDimensions d{}; d.width=d.height=5; d.numberOfLevels=1; return d; }
    void Load(const int32_t* p,void* out,size_t bytes) override {
        if(p[0]<0||p[0]>=5||p[1]<0||p[1]>=5||p[2]||bytes!=sizeof(value)) std::abort();
        PixelValue sample=value;
        if(patterned) { const float scale=p[0]<2?.25f:1.f; sample.x*=scale; sample.y*=scale; sample.z*=scale; }
        std::memcpy(out,&sample,bytes);
    }
    void Sample(SamplerState,const float*,void*,size_t) override { std::abort(); }
    void SampleLevel(SamplerState,const float*,float,void*,size_t) override { std::abort(); }
};
int main() {
    ${symbol('Constants')} frame{}; ${symbol('BridgeConstants')} bridge{}; ${symbol('GlobalParams')} globals{};
    Picture color,motion,sharp; PixelValue output[1]{},states[2]{};
    bridge.${symbol('renderSize')}=Vector<uint32_t,2>(2,2);
    bridge.${symbol('outputSize')}=Vector<uint32_t,2>(5,5);
    bridge.${symbol('photometric')}=1; bridge.${symbol('fromFsr')}=1;
    frame.${symbol('reserved')}[1]=PixelValue(.25f,0,0,16);
    frame.${symbol('ambientExposure')}.w=1;
    frame.${symbol('finishBloom')}=PixelValue(1,0,1,0);
    frame.${symbol('temporal')}.w=1;
    frame.${symbol('optics')}=PixelValue(2,0,0,4);
    states[0]=PixelValue(0,.5f,0,1);
    color.value=PixelValue(4,4,4,999); sharp.value=PixelValue(1,1,1,5); motion.value=PixelValue(.4f,0,5,5);
    globals.${symbol('frame')}=&frame; globals.${symbol('bridge')}=&bridge;
    globals.${symbol('sceneColor')}.texture=&color; globals.${symbol('sceneMotion')}.texture=&motion;
    globals.${symbol('sharp')}.texture=&sharp;
    globals.${symbol('exposureStates')}={states,2}; globals.${symbol('probeResult')}={output,1};
    ComputeThreadVaryingInput thread{};
    const auto draw=[&] { probe_Thread(&thread,nullptr,&globals); };
    const auto check=[&](const char* name,float rgb,float meter) {
        const auto c=output[0];
        if(std::abs(c.x-rgb)>2e-5f||std::abs(c.y-rgb)>2e-5f||std::abs(c.z-rgb)>2e-5f||std::abs(c.w-meter)>2e-5f) {
            std::fprintf(stderr,"%s: %g,%g,%g meter=%g expected=%g,%g\\n",name,c.x,c.y,c.z,c.w,rgb,meter); std::exit(1);
        }
    };
    draw(); check("one bloom at previous GPU gain",10.f/9.f,1);
    sharp.value=PixelValue(.25f,.25f,.25f,5); draw(); check("dim highlight stays below the adapted knee",.25f,.25f);
    states[0].y=2; draw(); check("GPU gain moves a dim highlight above the knee",5.f/18.f,.25f);
    states[0].y=.5f; sharp.value=PixelValue(4,4,4,5); draw(); check("bright highlight blooms at the adapted gain",67.f/15.f,4);
    sharp.value=PixelValue(1,1,1,5);
    frame.${symbol('temporal')}.w=-1; draw(); check("manual mode or cut uses pre-exposure",67.f/65.f,1);
    frame.${symbol('temporal')}.w=1; states[0].w=0; draw(); check("invalid GPU state uses pre-exposure",67.f/65.f,1);
    states[0].w=1; frame.${symbol('reserved')}[1].x=0; draw(); check("zero pre-exposure remains finite",67.f/65.f,1);
    frame.${symbol('reserved')}[1].x=.25f;
    frame.${symbol('finishBloom')}.x=0; frame.${symbol('ambientExposure')}.w=2;
    draw(); check("finish gain applies once to colour and meter",2,2);
    bridge.${symbol('fromFsr')}=0; color.value=PixelValue(32,32,32,1);
    draw(); check("spatial input retains attachment decoding",4,4);
    bridge.${symbol('fromFsr')}=1; frame.${symbol('ambientExposure')}.w=1;
    sharp.value=PixelValue(1,-1,1,5); draw();
    if(output[0].x!=1||output[0].y!=0||output[0].z!=1||std::abs(output[0].w-.2848f)>1e-6f) {
        std::fprintf(stderr,"meter changed clamp/dot order\\n"); return 1;
    }
    sharp.value=PixelValue(1,1,1,5);
    sharp.patterned=true; frame.${symbol('optics')}.y=3; frame.${symbol('optics')}.z=2;
    draw();
    if(!(output[0].w<.999f&&output[0].w>.25f)) { std::fprintf(stderr,"probe did not exercise the optical gather\\n"); return 1; }
    return 0;
}
`);
  const binary = join(folder, `finish-probe-host${process.platform === 'win32' ? '.exe' : ''}`);
  run(cxx, ['-std=c++17', '-O1', host, '-o', binary]);
  run(binary, []);
});

const sharedTransport = readFileSync(join(root, 'engine/device/transport.cpp'), 'utf8');
const webTransport = readFileSync(join(root, 'engine/device/webgpu/transport.cpp'), 'utf8');
const webBridge = readFileSync(join(root, 'engine/device/webgpu/upscale-part.cpp'), 'utf8');

function webFinishOrder(shared, web, bridge) {
  const input = shared.slice(shared.indexOf('upscaling::PlanInput Pipeline::upscaleInput('), shared.indexOf('void Pipeline::selectViews('));
  assert.doesNotMatch(input, /localBloom\s*&&\s*effects\.exposure\.mode\s*==\s*ExposureMode::automatic/, 'local bloom with automatic exposure must allow FSR');
  assert.doesNotMatch(input, /weatherReserved\s*&&\s*effects\.weather\.precipitation/, 'precipitation must allow FSR finishing');
  assert.match(input, /else if \(foreground && \(compactBlur \|\| localBloom\)\)/, 'marked thin foreground keeps its stock lens fallback');
  assert.match(input, /else if \(localBloom && effects\.finish\.coverageBloom\)/, 'coverage bloom keeps its stock fallback');

  assert.match(web, /v\.hdr = image\(extent, HDR, ATTACH, "Camera light", 1, view\.samples\);/, 'camera colour attachment keeps unchanged usage');
  const encodeCall = 'upPart->encode(encoder, c, linear ? linearTarget : output, linear, images.write,';
  const resolveCall = '{.view = delivery.linear ? linearTarget : output, .keeps = false, .second = images.history[images.write].view},';
  assert.match(web.slice(web.indexOf('camera.post.record(')), /^camera\.post\.record\([^;]*\{\.view = delivery\.linear \? linearTarget : output, /);
  const dropsCall = 'falling->drops(shared(), recorder, outputSlot, images.write, airPlan.work.drops, loans, {{.view = feedback}}, {.view = linearTarget},';
  const encodeAt = web.indexOf(encodeCall), resolveAt = web.indexOf(resolveCall), dropsAt = web.indexOf(dropsCall);
  assert.ok(encodeAt > 0 && resolveAt > encodeAt && dropsAt > resolveAt && dropsAt < web.indexOf('mapping.record('),
    'FSR finish must be encoded before drops on linearTarget, matching temporal resolve');
  assert.match(web, /upPart->encode\(encoder, c, linear \? linearTarget : output, linear, images\.write,\s*linear \? exposures\[outputSlot\] : wgpu::BindGroup\{\}\);/);
  assert.match(web, /upPart->spatial\(encoder, packet\.upscale\.render, packet\.upscale\.output,\s*linear \? linearTarget : output, linear, images\.write,\s*linear \? exposures\[outputSlot\] : wgpu::BindGroup\{\}\);/);
  assert.doesNotMatch(web, /upPart->finish\(/, 'finish must stay inside encode, not run after drops');

  assert.match(bridge, /addRender\(async, displayProgram, finishKind\.pipeline, vertex, load\("upscale-finish-ps"\),\s*"upscale-finish-ps", "psDisplay", displayTarget\);/);
  assert.match(bridge, /addRender\(async, linearProgram, linearLayout, vertex, load\("upscale-finish-linear-ps"\),\s*"upscale-finish-linear-ps", "psLinear", linearTarget\);/);
  assert.match(bridge, /if \(linear\) pass\.SetBindGroup\(1, exposure\);/);
  assert.doesNotMatch(bridge, /CopyTextureToTexture|CopySrc/);
  const encode = body(bridge, 'Ticket encode');
  assert.match(encode, /if \(linear && !exposure\)/);
  assert.ok(encode.indexOf('fsr->encode(') > 0 && encode.indexOf('finish(encoder, images->finish[frameIndex], target, linear, exposure);') > encode.indexOf('fsr->encode('),
    'WebGPU encode must finish immediately after FSR');
}

test('WebGPU FSR encodes finish before drops on linearTarget, matching temporal resolve', () => {
  webFinishOrder(sharedTransport, webTransport, webBridge);
  assert.throws(() => webFinishOrder(sharedTransport,
    webTransport.replace('delivery.linear ? linearTarget : output', 'delivery.linear ? output : linearTarget'),
    webBridge), /linearTarget/);
  assert.throws(() => webFinishOrder(sharedTransport,
    webTransport.replace('loans, {{.view = feedback}}, {.view = linearTarget},', 'loans, {{.view = feedback}}, {.view = images.hdr.view},'), webBridge), /linearTarget/);
  assert.throws(() => webFinishOrder(sharedTransport, webTransport,
    webBridge.replace('finish(encoder, images->finish[frameIndex], target, linear, exposure);', '')), /finish immediately after FSR/);
  assert.throws(() => webFinishOrder(sharedTransport, webTransport,
    webBridge.replace('if (linear) pass.SetBindGroup(1, exposure);', '')));
});
