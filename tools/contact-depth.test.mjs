import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const device = new URL('../raysynapse/device/', import.meta.url);
const read = (name) => readFileSync(new URL(name, device), 'utf8').replaceAll('\r\n', '\n');

function recordBody(source) {
  const start = source.indexOf('bool record(const Packet&');
  assert.ok(start >= 0, 'record() not found');
  const end = source.indexOf('\nPipeline::Pipeline(', start);
  const slice = end > start ? source.slice(start, end) : source.slice(start);
  return slice.replace(/\/\*[^]*?\*\/|\/\/[^\n]*/g, '');
}

const strip = source => source.replace(/\/\*[^]*?\*\/|\/\/[^\n]*/g, '');
const shared = read('passes/view-constants.hpp');

// viewConstants turns the depth around as its last step and reads the matrix nowhere before.
function checkShared(source) {
  const body = strip(source.slice(source.indexOf('viewConstants(const Packet&')));
  const reversed = /if \(view\.reversed\)\s*reverseDepth\(frame, packet\.clipPlanes\);/.exec(body);
  assert.ok(reversed, 'viewConstants: missing reverseDepth(frame, ...)');
  const before = body.slice(0, reversed.index);
  assert.doesNotMatch(before, /\bframe\.vp\b/, 'viewConstants: frame.vp is read before reverseDepth(frame, ...)');
  assert.doesNotMatch(before, /\b(?:contactView|cloudDepth|rayView|volumeScene|mirrorConstants)\(/, 'viewConstants: a reader comes before reverseDepth(frame, ...)');
  assert.match(body.slice(reversed.index + reversed[0].length), /^\s*return frame;\s*\}/, 'viewConstants: reverseDepth(frame, ...) must be the last step');
}

function checkOrder(source, label) {
  const body = recordBody(source);
  const known = /const detail::ViewState known\{([^;]*)\};/.exec(body);
  assert.ok(known, `${label}: missing what viewConstants has to know`);
  assert.match(known[1], /\.reversed = reverse\b/, `${label}: detail::viewConstants must know the depth direction`);
  const init = /passes::view::prepare\(\s*detail::viewConstants\(packet, exposed, effects, known\),/.exec(body);
  assert.ok(init, `${label}: missing detail::viewConstants() frame setup`);
  assert.ok(known.index < init.index, `${label}: detail::viewConstants must come after what it knows`);
  assert.doesNotMatch(body, /detail::constants\(/, `${label}: a second frame would keep the forward depth`);
  assert.doesNotMatch(body, /\breverseDepth\(\s*(?:frame|uniforms|prepared\.frame)\s*,/, `${label}: the frame is reversed twice`);
  assert.doesNotMatch(body, /\bcontactView\(|\blights\.contact\(/, `${label}: the view plan calls contactView`);
}

test('both transports reverse frame depth before contactView', () => {
  checkShared(shared);
  // The plan hands contactView the constants that the adapter gave it, and never turns the depth itself.
  const plan = strip(read('passes/view-plan.hpp'));
  assert.match(plan, /contact\(Constants& frame, [^)]*\) const \{\s*return contactView\(frame, effects, touching,/);
  assert.match(plan, /view\.contacts = view\.lights\.contact\(view\.frame, packet, effects, has\.state\.reversed\);/);
  assert.doesNotMatch(plan, /reverseDepth/);
  for (const file of ['webgpu/transport.cpp', 'd3d12/transport.cpp'])
    checkOrder(read(file), file);
});

test('Vulkan draws with the frame that viewConstants reversed', () => {
  const transport = strip(read('vulkan/transport.cpp')), passes = strip(read('vulkan/transport-passes.cpp'));
  assert.match(transport, /const auto frame = detail::viewConstants\(packet, exposed, effects, view\);/);
  assert.match(passes, /\.reversed = p\.reversed\}/);
  assert.match(transport, /impl_->passes->render\(\s*packet, frame, view, exposed,/);
  assert.match(passes, /passes::view::prepare\(\s*constants, packet, light, effects,\s*\{\.scene = source, \.state = known,/);
  for (const source of [transport, passes])
    assert.doesNotMatch(source, /detail::(?:reverseDepth|constants)\(/);
});

test('the contract rejects contactView before reverseDepth on the frame', () => {
  const sample = setup => `
bool record(const Packet& packet) {
    ${setup}
}
Pipeline::Pipeline() {}
`;
  const known = 'const detail::ViewState known{.reversed = reverse};';
  const good = 'const auto prepared = passes::view::prepare(detail::viewConstants(packet, exposed, effects, known), packet);';
  checkOrder(sample(known + good), 'right order');
  assert.throws(() => checkOrder(sample(good + known), 'wrong-order'), /must come after/);
  assert.throws(() => checkOrder(sample(known.replace('.reversed = reverse', '') + good), 'forward'), /depth direction/);
  assert.throws(() => checkOrder(sample(known + good + 'if (reverse) detail::reverseDepth(uniforms, packet.clipPlanes);'), 'twice'), /reversed twice/);
  assert.throws(() => checkOrder(sample(known + good.replace('viewConstants', 'constants')), 'by hand'), /missing detail::viewConstants/);
  assert.throws(() => checkOrder(sample(known + good + 'contactView(frame, effects);'), 'by hand'), /calls contactView/);
  const step = '    if (view.reversed)\n        reverseDepth(frame, packet.clipPlanes);\n';
  assert.ok(shared.includes(step));
  assert.throws(() => checkShared(shared.replace(step, '')), /missing reverseDepth/);
  assert.throws(() => checkShared(shared.replace(step, '    auto m = frame.vp;\n' + step)), /read before/);
  assert.throws(() => checkShared(shared.replace(step, step + '    configureAtmosphere(frame, effects);\n')), /last step/);
});
