// Source and transition contracts. Windows compilation and GPU validation
// must still exercise the actual command lists and shader bytecode.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {resolve} from 'node:path';
import test from 'node:test';

const device = resolve(import.meta.dirname, '..');
const read = (file) => readFileSync(resolve(device, file), 'utf8');
const bridge = read('d3d12/upscale-part.cpp');
const camera = read('d3d12/upscale-camera.cpp');
const transport = read('d3d12/transport.cpp');
const clean = (source) => source.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');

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
const state = (name) => ({compute: 'NON_PIXEL_SHADER_RESOURCE', pixel: 'PIXEL_SHADER_RESOURCE', writable: 'UNORDERED_ACCESS', drawing: 'RENDER_TARGET'}[name] ?? name.replace('D3D12_RESOURCE_STATE_', ''));

function transitions(source, initial) {
  const current = {...initial};
  for (const [, resource, before, after] of source.matchAll(/transition\(list, \*((?:inputs\.|images->)\w+)\.Get\(\), (\w+), (\w+)\)/g)) {
    assert.equal(current[resource], state(before), `${resource} enters a transition in the wrong state`);
    current[resource] = state(after);
  }
  return current;
}

function maskOrder(source) {
  const begin = body(source, 'void beginMasks(');
  const encode = body(source, 'Ticket encode(');
  assert.match(begin, /ClearRenderTargetView/);
  assert.doesNotMatch(encode, /ClearRenderTargetView/);
  const open = transitions(begin, {'images->masks': 'NON_PIXEL_SHADER_RESOURCE'});
  assert.equal(open['images->masks'], 'RENDER_TARGET');
  const close = encode.split('\n').filter((line) => line.includes('transition(') && line.includes('images->masks')).join('\n');
  assert.equal(transitions(close, open)['images->masks'], 'NON_PIXEL_SHADER_RESOURCE');
}

test('one mask clear precedes scene draws and encode only consumes it', () => {
  maskOrder(bridge);
  assert.match(transport, /if \(fsr\) upPart->beginMasks\(list\)/);
  assert.ok(transport.indexOf('upPart->beginMasks(list)') < transport.indexOf('const auto blendedSurfaces ='));
  assert.ok(transport.indexOf('upPart->composite(list, base)') < transport.indexOf('unsent.upscaleTicket = upPart->encode'));
  assert.equal((body(bridge, 'void prepare(').match(/texture\(next->masks,/g) ?? []).length, 1);
  assert.match(bridge, /texture\(next->masks, output, DXGI_FORMAT_R8G8_UNORM/);
});

test('mask ordering rejects late clears and incorrect native states', () => {
  assert.throws(() => maskOrder(bridge.replace('transition(list, *images->masks.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, compute);', 'transition(list, *images->masks.Get(), pixel, compute);')), /wrong state/);
  assert.throws(() => maskOrder(bridge.replace('const auto ticket = fsr->encode', 'list.ClearRenderTargetView(); const auto ticket = fsr->encode')));
});

test('snapshot and comparison restore camera attachments and have no allocation while recording', () => {
  const initial = {'inputs.color': 'RENDER_TARGET', 'inputs.motion': 'RENDER_TARGET', 'images->snapshot': 'NON_PIXEL_SHADER_RESOURCE'};
  for (const name of ['void snapshot(', 'void composite('])
    assert.deepEqual(transitions(body(bridge, name), initial), initial);
  for (const name of ['void beginMasks(', 'void snapshot(', 'void composite(', 'void reactive(', 'void maskDraw('])
    assert.doesNotMatch(body(bridge, name), /\b(?:tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared)\s*\(|\.create\s*\(/);
  assert.match(body(bridge, 'void prepare('), /if \(compositeSnapshot\)\s*texture\(next->snapshot, render, HDR_FORMAT/);
  assert.match(bridge, /memory\(render, output, UpscaleFormatTier::narrow, compositeSnapshot\)/);
  const policy = readFileSync(new URL('../upscaling/policy.cpp', import.meta.url), 'utf8');
  assert.match(policy, /portableSupport\([^;]+input\.compositeSnapshot\)/);
  assert.match(policy, /fresh = [^;]*snapshot != input\.compositeSnapshot;/);
  assert.match(transport, /view\.part->prepare\(choice\.render, choice\.output, input\.availableBytes, input\.compositeSnapshot\)/);
});

test('only optional blended camera variants write a third attachment and keep opaque motion', () => {
  const recipe = body(camera, 'void UpscaleCameras::remember(');
  const masked = body(recipe, 'if (blended)');
  assert.match(masked, /selected\.NumRenderTargets = 3/);
  assert.match(masked, /selected\.RTVFormats\[2\] = DXGI_FORMAT_R8G8_UNORM/);
  assert.match(masked, /RenderTarget\[1\]\.RenderTargetWriteMask = 0/);
  assert.match(masked, /D3D12_BLEND_OP_MAX/);
  assert.match(recipe, /std::make_shared<Recipe>\(selected, blended \? \(\*found\)->blended : \*found\)/);
  assert.match(camera, /"upscale-camera-blend-"/);
  const draws = body(transport, 'const auto blendedSurfaces =');
  assert.match(body(draws, 'if (fsr)'), /rtv\(HDR\), rtv\(MOTION\), upPart->maskView\(\)/);
  assert.equal((transport.match(/upPart->maskView\(\)/g) ?? []).length, 1);
  assert.match(transport, /detail::viewConstants\([^;]*\.fsr = fsr\b/);
  assert.match(body(read('passes/view-constants.hpp'), 'if (view.fsr)'), /frame\.spare\[0\]\.y = 1/);
});

test('transmission and gas masks surround their existing draws with conservative gas coverage', () => {
  const snapshot = transport.indexOf('upPart->snapshot(list, base)');
  const comparison = transport.indexOf('upPart->composite(list, base)');
  assert.ok(snapshot >= 0 && snapshot < transport.indexOf('VolumePass::Scene behind'));
  assert.ok(comparison > transport.indexOf('blendedSurfaces(packet.transparent)'));
  assert.match(transport.slice(snapshot, transport.indexOf('VolumePass::Scene behind')), /^upPart->snapshot\(list, base\); resumeCamera\(\);/);
  assert.match(transport.slice(comparison), /^[^;]*; \},\s*\[&\] \{ upPart->reflectionSnapshot\(list, base\); \},\s*\[&\] \{\s*passes::bridge::reactive\(smoke, pixels, passes::bridge::Coverage::draw,\s*\[&\]\(auto rect\) \{ upPart->reactive\(list, base, rect\); \}\);/);
  const shared = read('passes/upscale-bridge.hpp');
  const gas = body(shared, 'void reactive(');
  assert.match(gas, /const bool sparks = job\.view\.sparks\.x > 0;/);
  assert.match(gas, /low = sparks \? glm::ivec2\(0\)/);
  assert.match(gas, /high = sparks \? limit/);
  assert.match(gas, /if \(!job\.visible\)\s*continue;/);
  assert.match(body(shared, 'void finish('), /if \(volumes\)\s*close\(\);/);
  assert.match(shared, /volumes\(reconstruct && smoke\)/);
  const masks = read('shaders/upscaling/upscale-masks.slang');
  assert.match(masks, /beforeWrite\.Store[^\n]+sceneMotion\.Load[^\n]+\.w/);
  assert.match(masks, /float coverage=sceneMotion\.Load[^\n]+\.w!=before\.a/);
  assert.match(masks, /return float2\(\.9,1\.\)/);
  assert.doesNotMatch(read('passes/scatter.hpp'), /maskView|upscale-reactive|UPSCALE_BLEND/);
});
