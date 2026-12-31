// SPDX-License-Identifier: MIT
// Native D3D12 + WebGPU cloud mask transition, lifecycle and ordering contracts.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';

const device = resolve(import.meta.dirname, '..');
const read = file => readFileSync(resolve(device, file), 'utf8');
const clean = text => text.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
const nativeBridge = read('d3d12/upscale-part.cpp');
const cloudMask = read('d3d12/upscale/cloud-mask.hpp');
const vendorBridge = read('d3d12/upscale/vendor-part.cpp');
const webBridge = read('webgpu/upscale-part.cpp');
const nativeTransport = clean(read('d3d12/transport.cpp'));
const webTransport = clean(read('webgpu/transport.cpp'));
const bridgePlan = clean(read('passes/upscale-bridge.hpp'));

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
const state = name => ({ compute: 'NON_PIXEL_SHADER_RESOURCE', pixel: 'PIXEL_SHADER_RESOURCE', writable: 'UNORDERED_ACCESS', drawing: 'RENDER_TARGET' }[name] ?? name.replace('D3D12_RESOURCE_STATE_', ''));

function transitions(source, initial) {
  const current = { ...initial };
  for (const [, resource, before, after] of source.matchAll(/transition\(list, \*(\w+(?:->\w+)?)(?:\.Get\(\))?, (\w+), (\w+)\)/g)) {
    assert.equal(current[resource], state(before), `${resource} enters a transition in the wrong state`);
    current[resource] = state(after);
  }
  return current;
}

const noAlloc = /\b(?:tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared)\s*\(|\.create\s*\(/;

test('native shared cloud pass keeps snapshot/motion states balanced and allocates nothing while recording', () => {
  const record = body(cloudMask, 'bool record(');
  const initial = { snapshot: 'NON_PIXEL_SHADER_RESOURCE', motion: 'RENDER_TARGET' };
  assert.deepEqual(transitions(record, initial), initial);
  assert.throws(() => transitions(record.replace('transition(list, *snapshot, writable, pixel);', ''), initial), /wrong state/);
  assert.notDeepEqual(transitions(record.replace('transition(list, *motion, pixel, drawing);', ''), initial), initial);
  for (const fn of ['bool prepare(', 'bool record('])
    assert.doesNotMatch(body(cloudMask, fn), noAlloc);
  assert.match(cloudMask, /static constexpr UINT STRIDE = 512, SLOTS = 9;/);
  assert.match(body(cloudMask, 'AllocResult allocate('), /uploadBytes = UINT64\(FRAME_COUNT\) \* STRIDE;[\s\S]*?upload = context\.tryBuffer\(uploadBytes/);
  const create = body(cloudMask, 'void create(');
  assert.match(create, /cloudMask = shader\("upscale-cloud-mask\.dxil"\)[\s\S]*?auto cloudDraw = maskTemplate;[\s\S]*?maskProgram = build\(gpu, cloudDraw\)/);
  assert.match(create, /cloudPicture = shader\("upscale-cloud-picture\.dxil"\)[\s\S]*?pictureProgram = build\(gpu, desc/);

  // Built-in FSR owns the shared type with identical heap base, MAX blend and zero record-time allocations.
  assert.match(nativeBridge, /CLOUD_BASE = 16, CLOUD_SLOTS = CloudMask::SLOTS;/);
  assert.match(body(nativeBridge, 'class Shared final'), /merge\.BlendOp = merge\.BlendOpAlpha = D3D12_BLEND_OP_MAX;[\s\S]*?clouds\.create\(gpu, directory, draw\);[\s\S]*?BlendEnable = FALSE/);
  assert.match(body(nativeBridge, 'void prepare('), /next->clouds\.allocate\(\*context,[\s\S]*?next->clouds\.bindStatic\(\*context->gpu\.Get\(\), next->heap, CLOUD_BASE/);
  for (const fn of ['bool prepareClouds(', 'bool clouds('])
    assert.doesNotMatch(body(nativeBridge, fn), noAlloc);
  assert.match(body(nativeBridge, 'bool clouds('), /cloudMask\.record\(/);

  // Vendor bridge shares the same cloud-mask type for AMD only, keeping cloud slots disjoint from reflections (15..20).
  const cloudBase = Number(vendorBridge.match(/constexpr UINT CLOUD_BASE = (\d+);/)?.[1]);
  assert.ok(cloudBase >= 21, `vendor CLOUD_BASE (${cloudBase}) must lie above reflection descriptors 15..20`);
  assert.match(body(vendorBridge, 'class Programs'), /merge\.BlendOp = merge\.BlendOpAlpha = D3D12_BLEND_OP_MAX;[\s\S]*?clouds\.create\(gpu, directory, draw\);[\s\S]*?BlendEnable = FALSE/);
  const prepVendor = body(vendorBridge, 'void prepareVendor(');
  assert.match(prepVendor, /const bool wantSnapshot = amd && compositeSnapshot;/);
  assert.match(prepVendor, /if \(wantSnapshot\) \{[\s\S]*?next->clouds\.allocate\(context,/);
  assert.match(prepVendor, /if \(wantSnapshot\) \{[\s\S]*?srv\(inputs\.reflection\.Get\(\), 20\);[\s\S]*?next->clouds\.bindStatic\(\*context\.gpu\.Get\(\), next->heap, CLOUD_BASE/);
  assert.match(prepVendor, /wantSnapshot \? CLOUD_BASE \+ FRAME_COUNT \* CloudMask::SLOTS : 11/);
  const vPrep = body(vendorBridge, 'bool prepareClouds(');
  const vClouds = body(vendorBridge, 'bool clouds(');
  assert.doesNotMatch(vPrep, noAlloc);
  assert.doesNotMatch(vClouds, noAlloc);
  assert.match(vPrep, /if \(selection\.provider == UpscaleActive::dlss\) return true;[\s\S]*?return cloudMask\.prepare\(/);
  assert.match(vClouds, /if \(selection\.provider == UpscaleActive::dlss\) return false;[\s\S]*?return cloudMask\.record\(/);
});

test('both backends and vendor bridge treat inactive clouds as ready and commit previous state only on submit', () => {
  assert.match(body(cloudMask, 'bool prepare('), /if \(!in\.active\) return true;/, 'd3d12 shared: inactive clouds must not stall clear open-sky or low-clouds-only');
  assert.match(body(cloudMask, 'void submitted('), /if \(recorded\) \{ before = pending; valid = true; recorded = false; \}/);
  assert.match(body(cloudMask, 'void discarded('), /recorded = false;/);
  assert.doesNotMatch(body(cloudMask, 'void discarded('), /before =/);
  assert.match(body(cloudMask, 'void reset('), /valid = recorded = false;/);
  for (const [label, source] of [['d3d12-fsr', nativeBridge], ['d3d12-vendor', vendorBridge]]) {
    assert.match(body(source, 'void submitted('), /cloudMask\.submitted\(\);/, label);
    assert.match(body(source, 'void discarded('), /cloudMask\.discarded\(\);/, label);
    assert.match(body(source, 'void reset('), /cloudMask\.reset\(\);/, label);
  }
  assert.match(body(vendorBridge, 'bool evaluateVendor('), /if \(!accepted\)[\s\S]*?cloudMask\.discarded\(\);/);
  assert.match(nativeTransport, /if \(vendor\) \{\s*upPart->submitted\(\{\}, slot\.serial\);/);

  const prepare = body(webBridge, 'bool prepareClouds(');
  assert.match(prepare, /if \(!in\.active\) return true;/, 'webgpu: inactive clouds must not stall clear open-sky or low-clouds-only');
  const submit = body(webBridge, 'void submitted(');
  const discard = body(webBridge, 'void discarded(');
  const reset = body(webBridge, 'void reset(');
  assert.match(submit, /if \(cloudRecorded\) \{ cloudBefore = cloudPending; cloudValid = true; cloudRecorded = false; \}/, 'webgpu');
  assert.match(discard, /cloudRecorded = false;/, 'webgpu');
  assert.doesNotMatch(discard, /cloudBefore =/, 'webgpu');
  assert.match(reset, /cloudValid = cloudRecorded = false;/, 'webgpu');
});

test('clouds borrow the snapshot only after the preceding reflections were compared', () => {
  const ordered = (text, mask, clouds, snap, save) => {
    const at = [mask, clouds, snap, save].map(call => text.indexOf(call));
    assert.ok(at[0] > 0 && at.every((value, i) => i === 0 || value > at[i - 1]), `order of ${at}`);
  };
  const d = ['upPart->reflectionMask(list, base)', 'upPart->clouds(list, flightIndex', 'upPart->snapshot(list, base)', 'upPart->reflectionSnapshot(list, base)'];
  const w = ['upPart->reflectionMask(encoder,', 'upPart->clouds(encoder,', 'upPart->snapshot(encoder,', 'upPart->reflectionSnapshot(encoder,'];
  ordered(nativeTransport, ...d); ordered(webTransport, ...w);
  assert.throws(() => ordered(webTransport.replace(w[0], '').replace(w[1], w[1] + w[0]), ...w));
  // Both transports give their facts to one shared plan, which keeps the receiver depth for a
  // reflection also when nothing else needs the snapshot.
  assert.match(nativeTransport, /passes::bridge::masks\(fsr, needColour, cloudy, smoke\.any\(\), reflecting,/);
  assert.match(webTransport, /passes::bridge::masks\(fsr, needColour, cloudy, smoke\.any\(\), reflections\)/);
  assert.match(bridgePlan, /snapshot\(reconstruct && \(compare \|\| save\)\)/, 'reflections keep their receiver depth without a compositor');
  assert.match(bridgePlan, /if \(history\)\s*read\(\);\s*if \(sky\)\s*drift\(\);\s*if \(snapshot\)\s*copy\(\);/);
});

test('both transports run cloud masks after opaque+sky and before snapshot/over/composite', () => {
  const dPrep = nativeTransport.indexOf('upPart->prepareClouds(openSky.cloudInputs())');
  const dClouds = nativeTransport.indexOf('upPart->clouds(list, flightIndex, packet.view.reset)');
  const dSnap = nativeTransport.indexOf('upPart->snapshot(list, base)');
  const dOver = nativeTransport.indexOf('openSky.over(context, list,');
  const dComp = nativeTransport.indexOf('upPart->composite(list, base)');
  assert.ok(dPrep > 0 && dPrep < dClouds && dClouds < dSnap && dSnap < dOver && dOver < dComp, 'd3d12 cloud pass order');
  for (const text of [nativeTransport, webTransport])
    assert.match(text, /maskPlan->begin\(reflectionHistoryValid, opened && pictured,/);
  assert.match(nativeTransport, /if \(upPart->clouds\(list, flightIndex, packet\.view\.reset\)\) resumeCamera\(\);/);
  assert.match(nativeTransport, /const auto resumeCamera = \[&\] \{\s*given = Given::nothing;\s*bindScene\(\);/);

  const wPrep = webTransport.indexOf('upPart->prepareClouds(openSky->cloudInputs())');
  const wClouds = webTransport.indexOf('upPart->clouds(encoder, packet.view.reset)');
  const wSnap = webTransport.indexOf('upPart->snapshot(encoder, images.write)');
  const wOver = webTransport.indexOf('openSky->over(encoder,');
  const wComp = webTransport.indexOf('upPart->composite(encoder, images.write)');
  assert.ok(wPrep > 0 && wPrep < wClouds && wClouds < wSnap && wSnap < wOver && wOver < wComp, 'webgpu cloud pass order');
  assert.doesNotMatch(nativeTransport, /if \(fsr && packet\.view\.reset\) upPart->reset\(\);/, 'cut resets are passed to clouds() directly');
  assert.doesNotMatch(webTransport, /if \(fsr && packet\.view\.reset\) upPart->reset\(\);/, 'cut resets are passed to clouds() directly');
});

test('native fog, smoke and drops let go of the shadow pages before a new pool replaces them', () => {
  const check = text => {
    const resize = body(text, 'bool resizePages(UINT');
    const swap = resize.indexOf('shadowDepth = std::move(next);');
    assert.ok(swap > 0);
    for (const effect of ['fog', 'falling', 'volumes.gas']) {
      const at = resize.indexOf(`${effect}.unbind()`);
      assert.ok(resize.indexOf('context.drain();') < at && at < swap, `${effect} keeps the old pool`);
    }
  };
  check(nativeTransport);
  for (const effect of ['fog', 'falling', 'volumes.gas'])
    assert.throws(() => check(nativeTransport.replaceAll(`${effect}.unbind()`, '')), { message: `${effect} keeps the old pool` });
});
