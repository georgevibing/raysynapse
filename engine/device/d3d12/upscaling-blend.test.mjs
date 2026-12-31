// Source and transition contracts. Windows compilation and GPU validation
// must still exercise the actual command lists and shader bytecode.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {resolve} from 'node:path';
import test from 'node:test';

const device = resolve(import.meta.dirname, '..');
const read = (file) => readFileSync(resolve(device, file), 'utf8');
const bridge = read('d3d12/upscale-part.cpp');
const steps = read('d3d12/upscale/steps.hpp');
const programs = read('scene-programs.cpp');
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
const noAlloc = /\b(?:tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared)\s*\(|\.create\s*\(/;

// The scene draws into the mask, so it rests as a render target from the clear until the upscaler reads it.
function maskOrder(own, part) {
  const begin = body(own, 'void begin(');
  const encode = body(part, 'Ticket encode(');
  assert.match(begin, /transition\(list, \*own\(Picture::mask\), UpscaleImages::REST, D3D12_RESOURCE_STATE_RENDER_TARGET\);[\s\S]*ClearRenderTargetView\(maskView\(\)/);
  assert.doesNotMatch(encode, /ClearRenderTargetView/);
  const closed = encode.indexOf('own[mask].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, compute)');
  assert.ok(closed > 0 && closed < encode.indexOf('fsr.record('), 'the mask enters a transition in the wrong state');
  assert.match(own, /REST = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;/);
}

test('one mask clear precedes scene draws and encode only consumes it', () => {
  maskOrder(steps, bridge);
  assert.match(transport, /if \(fsr\) upPart->steps\(\)\.begin\(list\)/);
  assert.ok(transport.indexOf('upPart->steps().begin(list)') < transport.indexOf('const auto blendedSurfaces ='));
  assert.ok(transport.indexOf('upPart->steps().composite(') < transport.indexOf('unsent.upscaleTicket = upPart->encode'));
  assert.equal((body(bridge, 'void prepare(').match(/next->create\(/g) ?? []).length, 1);
  assert.match(read('passes/upscale.hpp'), /Image\{"Upscale reactive\/transparency mask", rhi::Format::rg8, true, false, true\}/);
});

test('mask ordering rejects late clears and incorrect native states', () => {
  assert.throws(() => maskOrder(steps, bridge.replace('own[mask].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, compute)', 'own[mask].Get(), pixel, compute)')), /wrong state/);
  assert.throws(() => maskOrder(steps, bridge.replace('const Ticket ticket{fsr.record', 'list.ClearRenderTargetView(); const Ticket ticket{fsr.record')));
  assert.throws(() => maskOrder(steps.replace('UpscaleImages::REST, D3D12_RESOURCE_STATE_RENDER_TARGET);', 'UpscaleImages::KEPT, D3D12_RESOURCE_STATE_RENDER_TARGET);'), bridge));
});

test('snapshot and comparison restore camera attachments and have no allocation while recording', () => {
  // Every step borrows from the state where the scene leaves its pictures, and the shared pass gives them back.
  const record = steps.slice(steps.indexOf('void record('), steps.indexOf('EffectContext& effects;'));
  assert.match(steps, /void record\([^)]*D3D12_RESOURCE_STATES rest = D3D12_RESOURCE_STATE_RENDER_TARGET/);
  for (const [name, source, rest] of [['colour', 'scene.color', 'rest'], ['motion', 'scene.motion', 'rest'], ['before', 'own(Picture::before)', 'UpscaleImages::KEPT']])
    assert.ok(record.includes(`case R::${name}: return lent({${source}}, ${rest}, use);`), name);
  const run = body(read('passes/upscale.hpp'), 'void run(');
  const borrowed = run.indexOf('recorder.borrow('), returned = run.indexOf('recorder.give(');
  assert.ok(borrowed > 0 && borrowed < run.indexOf('work(kernel') && run.indexOf('work(kernel') < returned, 'a step works while it holds its pictures');
  for (const text of [record, ...['void begin(', 'void snapshot(', 'void composite(', 'void coverage('].map(name => body(steps, name))])
    assert.doesNotMatch(text, noAlloc);
  assert.match(steps, /if \(kept && !compares\)\s*continue;/);
  assert.match(body(bridge, 'void prepare('), /next->create\(\*context->gpu\.Get\(\), compositeSnapshot, UpscaleImages::names\(\),/);
  assert.match(bridge, /memory\(render, output, UpscaleFormatTier::narrow, compositeSnapshot\)/);
  const policy = readFileSync(new URL('../upscaling/policy.cpp', import.meta.url), 'utf8');
  assert.match(policy, /portableSupport\([^;]+input\.compositeSnapshot\)/);
  assert.match(policy, /fresh = [^;]*snapshot != input\.compositeSnapshot;/);
  assert.match(transport, /view\.part->prepare\(choice\.render, choice\.output, input\.availableBytes, input\.compositeSnapshot\)/);
});

test('only optional blended camera variants write a third attachment and keep opaque motion', () => {
  const masked = body(programs, 'if (v.scaled && (Names::blends(look) || look == Look::thin))');
  assert.match(masked, /made\.targets = 3/);
  assert.match(masked, /made\.colours\[2\] = \{Colour::mask, Blend::most, Channels::redGreen\}/);
  assert.match(masked, /made\.colours\[1\]\.writes = Channels::none/);
  assert.match(programs, /blends\(look\) \|\| look == Look::thin \? "upscale-camera-blend-" : "upscale-camera-"/);
  const native = read('d3d12/scene-programs.cpp');
  assert.match(native, /formats\{HDR_FORMAT, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8_UNORM\}/);
  assert.match(native, /case pr::Blend::most:[^}]*?D3D12_BLEND_OP_MAX;/);
  const draws = body(transport, 'const auto blendedSurfaces =');
  assert.match(draws, /front\("Transparent", fsr \? rhi::Place::masks : rhi::Place::camera\);/);
  assert.match(transport, /case masks: made\.colours\[made\.count\+\+\]\.view = upPart->steps\(\)\.maskView\(\); break;/);
  assert.equal((transport.match(/upPart->steps\(\)\.maskView\(\)/g) ?? []).length, 1);
  assert.match(transport, /detail::viewConstants\([^;]*\.fsr = fsr\b/);
  assert.match(body(read('passes/view-constants.hpp'), 'if (view.fsr)'), /frame\.spare\[0\]\.y = 1/);
});

test('transmission and gas masks surround their existing draws with conservative gas coverage', () => {
  const snapshot = transport.indexOf('upPart->steps().snapshot(');
  const comparison = transport.indexOf('upPart->steps().composite(');
  assert.ok(snapshot >= 0 && snapshot < transport.indexOf('const auto drawGas ='));
  assert.ok(comparison > transport.indexOf('blendedSurfaces(packet.transparent)'));
  assert.match(transport.slice(snapshot, transport.indexOf('const auto drawGas =')), /^upPart->steps\(\)\.snapshot\(list, \{slot\.upload\}\);/);
  assert.match(body(transport, 'const auto drawGas ='), /^\s*sceneView\.close\(\);/, 'the smoke draws outside the passes of the scene');
  assert.match(transport.slice(comparison), /^[^;]*; \},\s*\[&\] \{ upPart->steps\(\)\.remember\(list, \{slot\.upload\}\); \},\s*\[&\] \{ upPart->steps\(\)\.coverage\(list, \{slot\.upload\}, smoke\); \}\);/);
  assert.match(body(read('passes/upscale.hpp'), 'void coverage('), /bridge::reactive\(smoke, \{area\.render\.width, area\.render\.height\}, bridge::Coverage::draw,/);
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
