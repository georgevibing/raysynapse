// Source contracts only. Windows compilation, DXIL reflection and GPU debug
// validation remain separate required checks; this test does not claim them.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';

const device = resolve(import.meta.dirname, '..');
const read = (file) => readFileSync(resolve(device, file), 'utf8');
const header = read('upscaling/fsr31.hpp');
const callbacks = read('shaders/upscaling/fsr31-callbacks.slang');
const graph = read('passes/fsr31.hpp');
const bridge = read('d3d12/upscale-part.cpp');
const part = read('passes/upscale-view.hpp');
const clean = (text) => text.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');

const tables = new Map([...header.matchAll(/Binding\s+(\w+)\[\]\s*\{([^]*?)\};/g)].map(([, name, body]) =>
  [name, [...body.matchAll(/([tub])\((\w+),\s*(\d+)(?:,\s*(\w+))?\)/g)].map(([, kind, resource, slot, access]) =>
    ({ kind, resource, slot: Number(slot), access }))]));
const passes = [...header.matchAll(/\{Pass::(\w+),\s*"([^"]+)",\s*(\w+),\s*\{(\d+),(\d+),(\d+)\},\s*(true|false),\s*(true|false)\}/g)]
  .map(([, name, stem, table, x, y, z, sampler, reduction]) =>
    ({ name, stem, bindings: tables.get(table), workgroup: [x, y, z].map(Number), sampler: sampler === 'true', reduction: reduction === 'true' }));
const resources = new Map([...header.matchAll(/\{Resource::(\w+),\s*"[^"]+",\s*Format::(\w+),/g)].map(([, name, format]) => [name, format]));
const aliases = { newAccumulation: 'previousAccumulation', currentLuma: 'previousLuma', newColorHistory: 'previousColorHistory', newLumaHistory: 'previousLumaHistory', instability: 'farthestDepth', shadingPyramid: 'shadingMip0' };
const formats = { R8: 'r8Unorm', R16: 'r16Float', RG16: 'rg16Float', r32f: 'r32Float', rgba8: 'rgba8Unorm', rgba16f: 'rgba16Float' };

function logical(kind, name) {
  const camel = name.toLowerCase().replace(/_([a-z0-9])/g, (_, c) => c.toUpperCase());
  if (camel === 'farthestMip1') return 'farthestDepthMip1';
  if (['accumulation', 'lumaHistory', 'colorHistory'].includes(camel))
    return (kind === 'TEX' ? 'previous' : 'new') + camel[0].toUpperCase() + camel.slice(1);
  return camel;
}
function checkBindings(pass, shader) {
  assert.ok(pass.bindings, `${pass.stem}: missing shared table`);
  const actual = [];
  for (const [, macro, kind, name, slot] of shader.matchAll(/^#define (FSR31_(TEX|OUT|RW|READ)_([A-Z0-9_]+))\s+(\d+)\s*$/gm)) {
    const declaration = callbacks.split('\n').find((line) => line.startsWith(`${kind === 'TEX' ? 'FSR31_TEXTURE' : 'FSR31_STORE'}(${macro}) `))
      ?? callbacks.split('\n').find((line) => /^FSR31_DECLARE_/.test(line) && line.includes(`,${macro},`));
    assert.ok(declaration, `${pass.stem}: ${macro} has no resource declaration`);
    const expectedMacro = kind === 'TEX' ? 'FSR31_SRV' : kind === 'READ' ? 'FSR31_BUFFER_SRV' : 'FSR31_UAV';
    if (!declaration.startsWith('FSR31_DECLARE_'))
      assert.ok(declaration.includes(`${expectedMacro}(${macro})`), `${pass.stem}: ${macro} register class`);
    const resource = logical(kind, name);
    const item = { group: kind === 'TEX' ? 1 : 2, register: kind === 'TEX' || kind === 'READ' ? 't' : 'u', slot: Number(slot), resource };
    if (kind === 'OUT') {
      const format = declaration.match(/^FSR31_DECLARE_(R8|R16|RG16)\(/)?.[1] ?? declaration.match(/\[format\("([^"]+)"\)\]/)?.[1];
      assert.equal(formats[format], resources.get(aliases[resource] ?? resource), `${pass.stem}: ${resource} native store format`);
    }
    if (kind === 'RW' || kind === 'READ') {
      const format = resources.get(resource);
      assert.ok(declaration.includes(format === 'float4' ? 'float4' : 'uint'), `${pass.stem}: ${resource} buffer element`);
    }
    actual.push(item);
  }
  const expected = pass.bindings.map((b) => ({ group: b.kind === 't' ? 1 : 2,
    register: b.kind === 't' || b.access === 'readBuffer' ? 't' : 'u', slot: b.slot, resource: b.resource }));
  const sorted = (values) => values.toSorted((a, b) => JSON.stringify(a).localeCompare(JSON.stringify(b)));
  assert.deepEqual(sorted(actual), sorted(expected), `${pass.stem}: native register space/slot/resource differs from shared pass table`);
  assert.deepEqual(shader.match(/\[numthreads\((\d+),(\d+),(\d+)\)\]/)?.slice(1).map(Number), pass.workgroup, `${pass.stem}: dispatch group`);
  assert.equal(shader.includes('#define FSR31_LINEAR_SAMPLER 1'), pass.sampler, `${pass.stem}: sampler root`);
  assert.equal(shader.includes('#define FSR31_REDUCTION 1'), pass.reduction, `${pass.stem}: reduction root`);
  assert.ok(2 + (pass.reduction ? 2 : 0) + expected.length <= 64, `${pass.stem}: native root DWORD limit`);
}

test('all native pass registers, formats and workgroups match the shared graph contract', () => {
  assert.equal(passes.length, 9);
  assert.match(callbacks, /#define FSR31_SRV\(n\) : register\(FSR31_JOIN\(t,n\),space1\)/);
  assert.match(callbacks, /#define FSR31_UAV\(n\) : register\(FSR31_JOIN\(u,n\),space2\)/);
  assert.match(callbacks, /#define FSR31_BUFFER_SRV\(n\) : register\(FSR31_JOIN\(t,n\),space2\)/);
  assert.match(callbacks, /#define FSR31_TEXTURE\(n\) \[\[vk::binding\(n\+3,0\)\]\]/);
  assert.match(callbacks, /#define FSR31_STORE\(n\) \[\[vk::binding\(n\+12,0\)\]\]/);
  for (const pass of passes) checkBindings(pass, read(`shaders/upscaling/${pass.stem}.slang`));
  const declarations = read('shaders/upscaling/fsr31-interface.slang');
  assert.match(declarations, /ConstantBuffer<Fsr31Constants> fsr : register\(b0,space0\)/);
  assert.match(declarations, /ConstantBuffer<Fsr31ReductionConstants> reduction : register\(b1,space0\)/);
  assert.match(declarations, /SamplerState s_LinearClamp : register\(s0,space0\)/);
});

test('register contract rejects shifted slots, missing resources and wrong dispatch groups', () => {
  const pass = passes.find((p) => p.name === 'prepareInputs');
  const shader = read(`shaders/upscaling/${pass.stem}.slang`);
  assert.throws(() => checkBindings(pass, shader.replace('#define FSR31_TEX_COLOR 0', '#define FSR31_TEX_COLOR 9')), /register space\/slot\/resource/);
  assert.throws(() => checkBindings(pass, shader.replace('#define FSR31_TEX_DEPTH 2', '')), /register space\/slot\/resource/);
  assert.throws(() => checkBindings(pass, shader.replace('[numthreads(8,8,1)]', '[numthreads(16,8,1)]')), /dispatch group/);
});

function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  const open = source.indexOf('{', start);
  let depth = 1;
  for (let i = open + 1; i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    if (source[i] === '}' && --depth === 0) return clean(source.slice(open + 1, i));
  }
  assert.fail(`Unclosed ${signature}`);
}

function sharedPrograms(graphSource, bridgeSource, partSource) {
  const graphView = body(graphSource, 'class View');
  const bridgeView = body(bridgeSource, 'class Bridge final'), view = body(partSource, 'class Upscaler {');
  const prepareCall = /\b(?:build|signature|kernel|unfit|screen)\s*\(|\bfsr\.create\s*\(|\bShader\b|is_regular_file/;
  assert.doesNotMatch(view, prepareCall, 'the shared part of a view must borrow prepared programs');
  assert.doesNotMatch(graphView, prepareCall, 'a graph view must borrow prepared programs');
  assert.doesNotMatch(bridgeView, prepareCall, 'a bridge view must borrow prepared programs');
  assert.match(graphView, /const auto& kernel = programs\[step\.pass\];/);
  assert.match(bridgeView, /std::shared_ptr<const Shared> shared/);
  assert.match(bridgeView, /view\(shared->effects, shared->made, /);
  assert.match(view, /const Shared<Gpu>& shared;/);
  assert.match(view, /histories\.prepare\(gpu, shared\.fsr, asked\.render, asked\.output\)/);
  assert.match(view, /histories\.record\(gpu, recorder, shared\.fsr,/);
  assert.match(body(graphSource, 'class Programs'), /kernels\[unsigned\(info\.pass\)\] = gpu\.kernel\(/);
  assert.match(body(bridgeSource, 'class Shared final'), /made\.refused = unfit\(\*gpu\.gpu\.Get\(\), directory\);\s*if \(!made\.refused\) made\.fsr\.create\(owner, UpscaleFormatTier::narrow\);/);
  assert.match(body(bridgeSource, 'std::unique_ptr<UpscalePart> Shared::makeView('), /std::make_unique<Bridge>\(shared_from_this\(\)\)/);
}
test('all views borrow one immutable bridge and graph program set', () => {
  sharedPrograms(graph, bridge, part);
  // A refusal of the programs is that of each view, and it asks for no memory.
  assert.match(body(part, 'const Refusal& refusal()'), /return shared\.lost \? shared\.lost : shared\.refused \? shared\.refused : refused;/);
  assert.match(body(part, 'void progress('), /^\s*settle\(\);\s*if \(asked == Size\{\} \|\| refusal\(\) \|\| !shared\.sharpens \|\| !spatial\(\)[^;]*\)\s*return;/);
  assert.throws(() => sharedPrograms(graph, bridge.replace('view.progress(budget);', 'own.kernel(desc); view.progress(budget);'), part), /a bridge view must borrow prepared programs/);
  assert.throws(() => sharedPrograms(graph, bridge, part.replace('histories.prepare(gpu, shared.fsr, asked.render', 'gpu.kernel(desc); histories.prepare(gpu, shared.fsr, asked.render')), /the shared part of a view must borrow/);
});

test('idle release and unchanged spatial inputs return before retirement or allocation', () => {
  assert.match(body(bridge, 'void prepareSpatial('), /^\s*view\.use\(scene\);\s*$/);
  assert.match(body(bridge, 'void release('), /^\s*view\.release\(\);\s*$/);
  const upscaler = part.slice(part.indexOf('class Upscaler {'));
  assert.match(body(upscaler, 'void use('), /^\s*if \(scene == around\.lights\(\)\)\s*return;/, 'the same scene starts again');
  // Without a size there is nothing to retire, and the scene stays for the spatial filter.
  assert.match(body(upscaler, 'void release()'), /^\s*leave\(\);\s*asked = \{\}, refused = \{\};\s*$/);
  assert.match(body(upscaler, 'void leave()'), /^\s*next\.reset\(\);\s*histories\.release\(gpu\);\s*if \(now\)\s*retire\(\);\s*$/);
  assert.match(body(graph, 'void release(Gpu& gpu)'), /next\.reset\(\);\s*leave\(gpu\);/);
  assert.match(body(graph, 'void leave(Gpu& gpu)'), /^\s*if \(now\) \{[^]*\}\s*recording\.retire\(\);\s*$/);
});

test('native recording creates no resources, buffers, descriptors or programs', () => {
  for (const [source, signature] of [[graph, 'std::uint64_t record('], [bridge, 'Ticket encode('], [bridge, 'void spatial('],
    [part.slice(part.indexOf('class Upscaler {')), 'std::uint64_t encode('], [part, 'const auto lend = [&](Resource one']]) {
    assert.doesNotMatch(body(source, signature), /\bgpu\.(?:image|buffer|block|request|kernel|tables)\s*\(|\b(?:tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared)\s*\(|\.create\s*\(/);
  }
  const encode = body(graph, 'std::uint64_t record(');
  assert.match(encode, /return recording\.encode\(now->plan, loans\.scene, camera, begin, invoke, \[\] \{\}\);/);
  assert.match(encode, /if \(&step == &steps\.back\(\)\) \{\s*order\.rest\(recorder\);\s*recorder\.give\(lent\);/);
  assert.doesNotMatch(encode, /previous\s*(?:\^=|\+\+|=)|recording\.submitted\(/);
  // The constants of a frame lie in its own part of the upload, which its fence has freed.
  assert.match(encode, /constants = gpu\.write\(block, /);
  const effects = read('d3d12/effects.hpp'), transport = clean(read('d3d12/transport.cpp'));
  assert.match(body(effects, 'Source write(Block& block'), /block\.place = current \* block\.stride;/);
  const waits = transport.indexOf('context.wait(slot.serial)'), begins = transport.indexOf('effectContext->begin(flightIndex)');
  assert.ok(waits > 0 && waits < begins, 'a flight is written only after its last reader');
  assert.match(body(bridge, 'void submitted('), /^\s*view\.submitted\(ticket\.value\);\s*$/);
  assert.match(body(bridge, 'void discarded('), /^\s*view\.discarded\(ticket\.value\);\s*$/);
  assert.match(body(part, 'void submitted(std::uint64_t ticket)'), /if \(!histories\.submitted\(ticket\)\)\s*throw/);
  const discarded = body(part, 'void discarded(std::uint64_t ticket)');
  assert.match(discarded, /if \(!histories\.discarded\(ticket\)\)\s*throw/);
  assert.doesNotMatch(discarded, /submitted\(/);
  const recorder = clean(read('passes/reconstruction.hpp'));
  const dispatch = body(recorder, 'std::uint64_t encode(');
  assert.match(dispatch, /begin\(frame\);\s*for \(const auto &step : schedule\.steps\(\)\)\s*invoke\(step, history\.previous\);\s*finish\(\);/);
  assert.doesNotMatch(dispatch, /history\.submitted\(/);
  assert.match(body(recorder, 'bool submitted('), /if \(!discard\(value\)\)\s*return false;\s*history\.submitted\(nextAge\);/);
  assert.doesNotMatch(body(recorder, 'bool discard('), /history\./);
});

test('spatial fallback samples borrowed scene inputs independently of FSR allocation', () => {
  const spatial = body(bridge, 'void spatial(');
  assert.match(spatial, /view\.around\.spatial\(list, frame, render, output, \{\.view = target\}, linear, exposure\);/);
  assert.match(body(part, 'void spatial('), /if \(!lit\(\)\)\s*throw/);
  assert.match(part, /bool spatial\(\) const \{ return shared\.ready && !shared\.lost && around\.lit\(\); \}/);
  assert.doesNotMatch(spatial + body(part, 'void spatial('), /picture|histories|fsr\./);
  // It reads the picture of the scene where a finish reads the result, so it needs none of those images.
  assert.match(body(part, 'void spatial('), /bridge::prepare\(render, output, false, photometric\)/);
  assert.match(read('passes/upscale.hpp'), /read\.of == Resource::result && !area->fromFsr \? sources\[1\]/);
  const source = read('shaders/upscaling/upscale-bridge.slang');
  assert.match(source, /color\.rgb\s*\/=\s*frame\.reserved\[1\]\.w/);
  assert.match(source, /sceneMotion\.Load[^\n]+\.w==0\./);
});

test('optional cameras reuse ordinary roots and load biased programs only on demand', () => {
  const programs = clean(read('d3d12/scene-programs.cpp'));
  const camera = clean(read('d3d12/upscale-camera.cpp'));
  assert.match(programs, /if\s*\(quality\.photometric\s*&&\s*quality\.upscale\s*&&\s*quality\.sceneSamples\s*==\s*1\)\s*upscaleCameras\s*=\s*std::make_shared<UpscaleCameras>/);
  assert.doesNotMatch(camera, /CreateRootSignature|\bsignature\s*\(|tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap/);
  assert.match(body(programs, 'void ScenePrograms::create('), /const auto pixel = scaled \|\| program\.pixel\.empty\(\) \? nullptr : load\(program\.pixel\);/);
  assert.doesNotMatch(body(camera, 'void UpscaleCameras::remember('), /CreateGraphicsPipelineState|\bShader\s+\w+\s*\(/);
  assert.match(body(camera, 'void launch('), /entry\.requested\s*&&\s*!entry\.started/);
  assert.match(body(camera, 'void launch('), /Shader pixel\(recipe->pixel\)/);
  assert.match(camera, /desc\.pRootSignature\s*=\s*root\.Get\(\)/);
});
