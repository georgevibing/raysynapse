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
const header = read('d3d12/upscale-part.hpp');
const part = read('passes/upscale-view.hpp');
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
  assert.match(begin, /transition\(list, \*around\.own\(Picture::mask\)\.resource\.Get\(\), UpscaleLoans::REST, D3D12_RESOURCE_STATE_RENDER_TARGET\);\s*around\.at\.scene = D3D12_RESOURCE_STATE_RENDER_TARGET;\s*around\.begin\(list, \{\.view = maskView\(\), \.background = &nothing\}\);/);
  assert.match(begin, /static constexpr glm::vec4 nothing\{\};/);
  assert.doesNotMatch(encode, /ClearRenderTargetView|\.begin\(/);
  assert.match(encode, /constexpr auto readable = UpscaleLoans::REST;/);
  const closed = encode.indexOf('transition(list, mask, D3D12_RESOURCE_STATE_RENDER_TARGET, readable);');
  assert.ok(closed > 0 && closed < encode.indexOf('view.encode('), 'the mask enters a transition in the wrong state');
  assert.match(steps, /REST = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE \| D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;/);
}

test('one mask clear precedes scene draws and encode only consumes it', () => {
  maskOrder(header, bridge);
  assert.match(transport, /if \(fsr\) upPart->begin\(list\)/);
  assert.ok(transport.indexOf('upPart->begin(list)') < transport.indexOf('fo::record<fo::d3d12>(sceneView,'));
  assert.ok(transport.indexOf('upPart->steps().composite(') < transport.indexOf('unsent.upscaleTicket = upPart->encode'));
  assert.match(body(bridge, 'void prepare('), /^\s*view\.prepare\(render, output, snapshot\);\s*view\.progress\(budget\);\s*$/);
  assert.equal((body(part, 'void progress(').match(/gpu\.request\(/g) ?? []).length, 1);
  assert.match(read('passes/upscale.hpp'), /Image\{"Upscale reactive\/transparency mask", rhi::Format::rg8, true, false, true\}/);
});

test('mask ordering rejects late clears and incorrect native states', () => {
  assert.throws(() => maskOrder(header, bridge.replace('transition(list, mask, D3D12_RESOURCE_STATE_RENDER_TARGET, readable);', 'transition(list, mask, pixel, readable);')), /wrong state/);
  assert.throws(() => maskOrder(header, bridge.replace('const Ticket ticket{view.encode', 'list.ClearRenderTargetView(); const Ticket ticket{view.encode')));
  assert.throws(() => maskOrder(header.replace('UpscaleLoans::REST, D3D12_RESOURCE_STATE_RENDER_TARGET);', 'D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);'), bridge));
});

test('snapshot and comparison restore camera attachments and have no allocation while recording', () => {
  // Every step borrows from the state where the scene leaves its pictures, and the shared pass gives them back.
  const record = body(part, 'const auto lend = [&](Resource one');
  for (const [name, source] of [['colour', 'one, scene.colour'], ['motion', 'one, scene.motion'], ['before', 'own(Picture::before)']])
    assert.ok(record.includes(`case Resource::${name}: return at.lent(${source}, use);`), name);
  // begin() and encode() say how the first two rest.
  assert.match(steps, /case colour:\s*case motion: return lent\(from, scene, use\);/);
  const run = body(read('passes/upscale.hpp'), 'void run(');
  const borrowed = run.indexOf('recorder.borrow('), returned = run.indexOf('recorder.give(');
  assert.ok(borrowed > 0 && borrowed < run.indexOf('work(kernel') && run.indexOf('work(kernel') < returned, 'a step works while it holds its pictures');
  for (const text of [record, body(header, 'void begin('), ...['void begin(', 'void snapshot(', 'void composite(', 'void coverage('].map(name => body(part, name))])
    assert.doesNotMatch(text, noAlloc);
  assert.match(body(part, 'void each('), /if \(compares \|\| Picture\(i\) != Picture::before\)/);
  assert.match(body(part, 'void progress('), /around\.at\.cost\(shared\.fsr\.tier\(\), asked\.render, asked\.output, asked\.compares\)/);
  assert.match(body(part, 'void progress('), /gpu\.request\(wanted\(asked\.render, asked\.output, asked\.compares\), \{\}\)/);
  const policy = readFileSync(new URL('../upscaling/policy.cpp', import.meta.url), 'utf8');
  assert.match(policy, /portableSupport\([^;]+input\.compositeSnapshot, budget\)/);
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
  assert.match(read('passes/frame-steps.hpp'), /\.place = content\.camera\.view\.upscale \? rhi::Place::masks : rhi::Place::camera,/);
  assert.match(transport, /\.upscale = fsr, \.spatial = spatial,/);
  assert.match(transport, /case masks: made\.colours\[made\.count\+\+\]\.view = upPart->maskView\(\); break;/);
  assert.equal((transport.match(/upPart->maskView\(\)/g) ?? []).length, 1);
  assert.match(transport, /detail::viewConstants\([^;]*\.fsr = fsr\b/);
  assert.match(body(read('passes/view-constants.hpp'), 'if (view.fsr)'), /frame\.spare\[0\]\.y = 1/);
});

test('transmission and gas masks surround their existing draws with conservative gas coverage', () => {
  const order = /constexpr std::array shared\{([^}]+)\}/.exec(read('passes/frame-order.hpp'))[1].split(',').map(step => step.trim());
  assert.ok(order.indexOf('snapshot') < order.indexOf('front') && order.indexOf('front') < order.indexOf('masks'));
  assert.match(body(transport, '.snapshot = [&]'), /\{ upPart->steps\(\)\.snapshot\(list, \{slot\.upload\}\); \}\);\s*$/);
  const finish = body(transport, '.masks = [&]'), comparison = finish.indexOf('upPart->steps().composite(');
  assert.match(read('passes/front-steps.hpp'), /\{ view\.close\(\), gas\(first, last\); \}/, 'the smoke draws outside the passes of the scene');
  assert.match(finish.slice(comparison), /^[^;]*; \},\s*\[&\] \{ upPart->steps\(\)\.remember\(list, \{slot\.upload\}\); \},\s*\[&\] \{ upPart->steps\(\)\.coverage\(list, \{slot\.upload\}, smoke\); \}\);/);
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
