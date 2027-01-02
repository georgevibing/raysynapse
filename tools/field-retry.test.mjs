// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const stored = file => readFileSync(file, 'utf8').replaceAll('\r\n', '\n');

// A camera wait or a missed canvas can still submit earlier work. The
// caller retries the same simulation tick, including its snapshot tag.
const path = new URL('../raysynapse/device/webgpu/transport.cpp', import.meta.url);
const source = stored(path).replace(/\/\/[^\n]*|\/\*[\s\S]*?\*\//g, '');
const publicCalls = stored(new URL('../raysynapse/device/pipeline-calls.hpp', import.meta.url));
const start = source.indexOf('bool record(const Packet&');
const end = source.indexOf('MORE_COPIES', start); // The answers for pipeline-calls.hpp follow it.
assert.ok(start >= 0 && end > start, 'Find the WebGPU pipeline recording');
const record = source.slice(start, end);
const calls = [...record.matchAll(/\b(field->(?:confirm|prepare|record)|ScenePass::submit|sendUnseen|passes::submitted\(0, mapping)\b/g)]
  .map(match => match[1]);

// What an adapter tells its effects once the queue has their commands: each effect of a list once, and none beside its list.
function handsOver(text, ...lists) {
  const found = [...text.matchAll(/passes::submitted\(([^;]+)\);/g)].map(match => match[1].split(/,\s*/).slice(1));
  assert.deepEqual(found, lists);
  const names = lists.flat().map(effect => effect.split(' ').at(effect.includes('?') ? 2 : 0).replace('&', ''));
  assert.equal(new Set(names).size, names.length, 'An effect is in two lists');
  for (const name of names)
    assert.doesNotMatch(text, new RegExp(`(?<![\\w.>])${name.replace('.', '\\.')}(?:->|\\.)submitted\\(`), `${name} is published twice`);
}

test('Direct3D 12 and a browser hand the effects of a view over in one list', () => {
  const read = file => stored(new URL(`../raysynapse/device/${file}`, import.meta.url)).replace(/\/\/[^\n]*/g, '');
  const cut = (text, from, to) => text.slice(text.indexOf(from), text.indexOf(to));
  const adapters = {
    d3d12:[cut(read('d3d12/transport.cpp'), 'bool record(const Packet&', 'Pipeline::Pipeline('),
      ['gasWork', 'fogWork'], ['mapping', 'effectContext', 'pictures', 'terrainLayers', 'overlays.hud ? &hudPass : nullptr', 'field']],
    webgpu:[record.replace(/\/\/[^\n]*/g, ''),
      ['gasWork', 'fogWork', 'weatherRecording'], ['mapping', 'effectContext', 'terrainLayers', 'overlays.hud ? &hudPass : nullptr', 'field']],
  };
  for (const [text, scene, picture] of Object.values(adapters)) {
    handsOver(text, scene, picture);
    // The scene can go to the queue without a picture. The rest waits for the whole view.
    const accepted = text.lastIndexOf('submittedScene();');
    assert.ok(accepted > 0 && accepted < text.lastIndexOf('passes::submitted('), 'The queue accepts the view first');
    for (const [from, to] of [['mapping, effectContext, ', 'mapping, '], ['gasWork, ', 'gasWork, gasWork, '], ['submittedScene();', 'submittedScene(); mapping.submitted();']])
      assert.throws(() => handsOver(text.replace(from, to), scene, picture), `${from} -> ${to}`);
  }
});

test('A present without a view gives its HUD a turn first and hands it over last', () => {
  // The turn comes before the quads, which go where an earlier frame may still read. Without the last step the rows of new
  // glyphs come again and again, and what a larger HUD replaced never goes away.
  const presents = [
    ['d3d12/transport.cpp', ['void presentTargets(', 'openCommands(context, slot)', '.begin(UINT(v.cursor))', 'hudPass.prepare(', 'hudPass.record(', 'context.submit(list)', 'passes::submitted(slot.serial, effectContext, hudPass);']],
    ['vulkan/transport-passes.cpp', ['void TransportPasses::present(', 'p.context.wait()', 'effects.begin(0)', 'p.prepareHud(', 'p.hudPass.record(', 'submitChecked(', 'passes::submitted(serial, effects, ']],
    ['webgpu/transport.cpp', ['void presentTargets(', 'begin(hudTurn)', 'prepareHud(1, ', 'hudPass.record(', 'ScenePass::submit(', 'passes::submitted(0, effectContext, hudPass);', 'hudTurn ^= 1u']],
    // The forward device has these steps once, and each adapter its turn and its queue.
    ['passes/forward-device.hpp', ['void present(', 'adapter.turn(effects, true)', 'hud.prepare(', 'adapter.open(effects)', 'hud.record(', 'send(true, ']],
    ['passes/forward-device.hpp', ['bool send(', 'adapter.send(', 'submission.accepted(serial)', 'passes::submitted(serial, effects, ', '&hud']],
    ['d3d12/device.cpp', ['bool turn(', 'context.wait(slot.serial)', 'effects.begin(UINT(cursor))']],
    ['d3d12/device.cpp', ['bool send(', 'context.submit(commands())', 'accepted(serial)', 'cursor = (cursor + 1)']],
    ['vulkan/device.cpp', ['bool turn(', 'context.wait()', 'effects.begin(0)']],
    ['vulkan/device.cpp', ['bool send(', 'submitChecked(', 'accepted(serial)']],
    ['webgpu/device.cpp', ['bool turn(', 'effects.begin(turns)']],
    ['webgpu/device.cpp', ['bool send(', 'ScenePass::submit(encoder)', 'accepted(++serial)', 'turns ^= 1u']],
  ];
  for (const [file, steps] of presents) {
    const text = stored(new URL(`../raysynapse/device/${file}`, import.meta.url)).replace(/\/\/[^\n]*/g, '');
    const check = code => {
      let at = code.indexOf(steps[0]);
      for (const step of steps) {
        const next = code.indexOf(step, at);
        assert.ok(next >= at && next - at < 4000, `${file}: ${step}`);
        at = next + step.length;
      }
    };
    check(text);
    const [first, ...rest] = steps, from = text.indexOf(first);
    for (const step of rest) {
      const place = text.indexOf(step, from);
      assert.throws(() => check(text.slice(0, place) + text.slice(place + step.length, place + 4000)), `${file} without ${step}`);
    }
  }
});

test('D3D12 checks actual completion before it rewrites the uploads of a forward frame', () => {
  const dx = stored(new URL('../raysynapse/device/d3d12/device.cpp', import.meta.url));
  function check(text) {
    const turn = text.slice(text.indexOf('bool turn('), text.indexOf('void open(EffectContext'));
    const prefix = turn.slice(0, turn.indexOf('ring.reset();'));
    assert.match(prefix, /context\.wait\(slot\.serial\);/);
    assert.match(prefix, /const auto completed = context\.finished\(slot\.serial\) \? slot\.serial : 0;/);
    assert.match(prefix, /for \(auto& view : leases\(\)\)\s*fw::retire\(view, completed\);/);
  }
  check(dx);
  assert.throws(() => check(dx.replace('context.finished(slot.serial) ? slot.serial : 0', 'slot.serial')));
  assert.throws(() => check(dx.replace('fw::retire(view, completed)', 'fw::retire(view, slot.serial)')));
});

test('Vulkan waits for the last work of a camera before it changes what that reads', () => {
  const vk = stored(new URL('../raysynapse/device/vulkan/transport-passes.cpp', import.meta.url));
  function check(text) {
    const begin = text.slice(text.indexOf('TransportPasses::beginFlight('), text.indexOf('void TransportPasses::render('));
    assert.match(begin, /return drainedPlan\(\);\s*\}\s*p\.context\.waitSlot\(flight\);\s*p\.context\.wait\(camera\.lastSerial\);/);
    assert.equal(text.split('camera.lastSerial = serial;').length, 2);
  }
  check(vk);
  assert.throws(() => check(vk.replace('p.context.wait(camera.lastSerial);', '')));
  assert.throws(() => check(vk.replace('camera.lastSerial = serial;', '')));
  const frame = stored(new URL('../raysynapse/device/vulkan/transport.cpp', import.meta.url));
  const view = frame.slice(frame.indexOf('passes::Submission Pipeline::encodeView('));
  assert.ok(view.indexOf('passes->beginFlight(') > 0 && view.indexOf('passes->beginFlight(') < view.indexOf('passes->render('));
});

test('Vulkan publishes camera resources only on queue acceptance, including presentation failure', () => {
  const vk = stored(new URL('../raysynapse/device/vulkan/transport-passes.cpp', import.meta.url));
  // The Vulkan diagnostic covers trackSubmission with success, rejection,
  // presentation failure and device loss. Check the real callback wiring.
  function check(text) {
    const render = text.slice(text.indexOf('void TransportPasses::render('), text.indexOf('void TransportPasses::present('));
    const start = render.indexOf('const auto accepted =');
    const end = render.indexOf('cameraWork.seal(true);', start);
    assert.ok(start > 0 && end > start);
    const accept = render.slice(start, end);
    assert.match(render.slice(end), /p\.timing\.submitChecked\([^;]+, accepted, \[\] \{\}\);/);
    for (const statement of [
      'p.effectContext->submitted(serial);', 'p.lightBuffer.submitted(p.shared());', 'pool->submitted(p.shared(), pool->store);', 'camera.lastSerial = serial;', 'passes::submitted(serial, ',
      'p.finishing->submitted();', 'camera.write ^= 1;', 'camera.last = {returned, returned};',
      'p.deformSerial = serial;', 'passes::deform::submitted(p.posing, view != 0, geometry.skin,',
      'upscale->submitted(std::exchange(sharpened.ticket, 0));', // It needs the ticket of its frame, so it is not in the list.
    ]) {
      assert.ok(accept.includes(statement), statement);
      assert.equal(render.split(statement).length, 2, `Duplicate publication of ${statement}`);
    }
    // The effects of the view in one list, each once.
    handsOver(render, ['p.trace', 'p.rays', 'overlays.hud ? &p.hudPass : nullptr', 'fogWork', 'gasWork', 'field',
      'opened', 'geometry.pictures', 'geometry.terrain', 'camera.reflection']);
    assert.doesNotMatch(render, /\bpicks(?:->|\.)submitted\(/, 'The pool of the clusters tells its views itself');
    // Publishing the pose clears its dispatches, so stamp the queue serial that guards them first.
    assert.ok(accept.indexOf('p.deformSerial = serial;') < accept.indexOf('passes::deform::submitted('),
      'Stamp the pose before publishing it');
  }
  check(vk);
  assert.throws(() => check(vk.replace('passes::submitted(serial, p.trace, ', 'passes::submitted(serial, ')));
  assert.throws(() => check(vk.replace('passes::submitted(serial, p.trace, ', 'passes::submitted(serial, upscale, p.trace, ')));
  assert.throws(() => check(vk.replace('upscale->submitted(std::exchange(sharpened.ticket, 0));', '')));
  assert.throws(() => check(vk.replace('camera.last = {returned, returned};', 'camera.valid = true;')));
  assert.throws(() => check(vk.replace('cameraWork.seal(true);', 'cameraWork.seal(true); p.trace->submitted();')));
  assert.throws(() => check(vk.replace('passes::deform::submitted(p.posing, view != 0,', 'passes::deform::submitted(p.posing, true,')));
  assert.throws(() => check(vk.replace('p.deformSerial = serial;', '')));
  assert.throws(() => check(vk.replace('p.lightBuffer.submitted(p.shared());', '')));
  assert.throws(() => check(vk.replace('pool->submitted(p.shared(), pool->store);', '')));
  assert.throws(() => check(vk.replace('fogWork, gasWork,', 'fogWork,')));
});

test('Vulkan capture and benchmark read only the last successful window submission', () => {
  const pipeline = stored(new URL('../raysynapse/device/vulkan/transport.cpp', import.meta.url));
  const passes = stored(new URL('../raysynapse/device/vulkan/transport-passes.cpp', import.meta.url));
  function check(text, work) {
    assert.match(work, /displaySerial\(\) const noexcept \{\s*return state->window->lastSerial;/);
    assert.match(work, /submitChecked\(display\(\)\.image, window\.color\.extent,[^{]*\{\s*window\.lastSerial = serial;/);
    assert.match(text, /hasPicture\(\) const noexcept \{\s*return lastPicture && lastPicture == passes->displaySerial\(\);/);
    assert.match(text, /passes->present\(overlay,[^}]+lastPicture = passes->displaySerial\(\);/);
    assert.match(text, /if \(directView\)\s+impl_->lastPicture = impl_->passes->displaySerial\(\);/);
    for (const name of ['benchmarkWait', 'capture']) {
      const start = text.indexOf(`void Pipeline::${name}(`);
      assert.match(text.slice(start, text.indexOf('}', start)), /if \(!impl_->hasPicture\(\)\)\s*throw/);
    }
  }
  check(pipeline, passes);
  assert.throws(() => check(pipeline.replace('lastPicture ==', 'lastPicture <='), passes));
  assert.throws(() => check(pipeline, passes.replace('window.lastSerial = serial;', '')));
});

test('WebGPU camera and surface retries submit a prefix without changing the persistent field', () => {
  assert.ok(/const auto sendUnseen\s*=[^{}]+{\s*cameraWork\.seal\(false\);\s*const auto prefix = [^{}]+{[^{}]*queue\.Submit\([^;]+;\s*};\s*if \(media \|\| occlusion\.running\(\)\)\s*historySubmission\.submit\(gpu, prefix\);\s*else\s*prefix\(\);\s*submittedScene\(\);\s*submission\.submitted\(\);[^\n]*\s*return false;/.test(record),
    'The wait path must submit the earlier command prefix, count its maps as sent and report no picture');
  assert.ok(/if \(cameraPending\(\)[^;]+return sendUnseen\(\);/.test(record),
    'Missing late camera retry boundary');
  assert.ok(/if \(!surfaceImage\)\s*{[^{}]+return sendUnseen\(\);/.test(record),
    'Missing late canvas retry boundary');
  const last = calls.lastIndexOf('sendUnseen');
  assert.ok(last >= 0);
  assert.deepEqual(calls.slice(0, last + 1).filter(call => call !== 'sendUnseen').sort(),
    ['field->confirm', 'field->prepare'],
    'An unseen prefix may admit a request but cannot clear, update, copy or publish it');
});

test('WebGPU notices a refusal of every image that another window size or view profile needs', () => {
  function check(text) {
    const body = name => text.slice(text.indexOf(name), text.indexOf('\n    }\n', text.indexOf(name)));
    for (const name of ['bool resize(unsigned w, unsigned h) {', 'bool configureViews(']) {
      assert.ok(body(name).length > 200, name);
      assert.doesNotMatch(body(name), /\b(image|viewImage|fillViewImages|completeView|makeHistory|retire|destroy)\(/, 'The images in use stay until the answer is there');
    }
    const makes = [...text.matchAll(/^.*\bmakeNext\(\w+\);.*$/gm)].map(([line]) => line.trim());
    assert.deepEqual(makes, ['windowImages.observe(gpu, [&] { makeNext(false); });', 'nextWindow.grant.ask(gpu, [&] { makeNext(true); });']);
    assert.match(body('void checkEdits() const {'), /windowImages\.check\(/);
    assert.match(body('case Late::Step::drop:'), /if \(answer == Late::Answer::yes\)\s*leaving\.begin\(queue\);\s*else if \(wanted != shape\(\)\)\s*refuseNext\(\);\s*discardNext\(\);/, 'No refusal without a reason');
    assert.match(text, /!nextWindow\.grant\.asked\(\)\s*\? leaving \|\| nextTargets\.grant\.asked\(\) \? Late::Answer::later : Late::Answer::none/, 'Three sets never need room at once');
    assert.match(body('case Late::Step::take:'), /^case Late::Step::take:\s*leaving\.begin\(queue\);/);
    // A canvas is empty after it changed its size. An upscaler that starts again there would leave it empty.
    assert.match(text, /nextWindow\.grant\.refused\(\)\s*\? Late::Answer::no\s*: nextUpscale\(\)\s*\? Late::Answer::yes\s*: Late::Answer::later/, 'The upscaler of the new size comes with its images');
    assert.match(body('void takeNext() {'), /if \(made\.upscale\) \{\s*dropUpscale\(view\.part\);\s*view\.part = std::move\(made\.upscale\);/);
    assert.match(body('void discardNext() {'), /dropUpscale\(nextWindow\.upscale\);/);
  }
  check(source);
  assert.throws(() => check(source.replace('nextWindow.grant.ask(gpu, [&] { makeNext(true); });', 'makeNext(true);')));
  assert.throws(() => check(source.replace('refuseNext();\n', '')));
  assert.throws(() => check(source.replace('else if (wanted != shape())', 'else')), 'A refusal of a size that nobody wants any more');
  assert.throws(() => check(source.replace('leaving || nextTargets.grant.asked() ? Late::Answer::later : ', '')));
  assert.throws(() => check(source.replace('take:\n                leaving.begin(queue);', 'take:')));
  assert.throws(() => check(source.replace(/: nextUpscale\(\)\s*\? Late::Answer::yes\s*: Late::Answer::later/, ': Late::Answer::yes')));
  assert.throws(() => check(source.replace('view.part = std::move(made.upscale);', '')));
  assert.throws(() => check(source.replace(/windowImages\.check\([^;]+;/, '')));
  assert.throws(() => check(source.replace('wanted = {w, h, first', 'fillViewImages(camera);\n        wanted = {w, h, first')));
});

test('WebGPU notices a refusal of its shadow pages', () => {
  function check(text) {
    const body = name => text.slice(text.indexOf(name), text.indexOf('\n    }\n', text.indexOf(name)));
    const makes = [...text.matchAll(/^.*\b(?:fillPages|askPages)\([^)]*\).*;.*$/gm)].map(([line]) => line.trim()).filter(line => !line.startsWith('void '));
    assert.deepEqual(makes, ['pageCheck.observe(gpu, [&] { fillPages(pageImages, count, side, quality.movingShadows); });',
      'pageCheck.observe(gpu, [&] { askPages(side); });', 'nextPages.grant.ask(gpu, [&] { askPages(side); });']);
    const settle = body('bool settlePages(unsigned side) {');
    assert.match(settle, /!nextPages\.grant\.asked\(\)\s*\? leaving \? Late::Answer::later : Late::Answer::none/, 'Three sets never need room at once');
    assert.match(settle, /if \(answer == Late::Answer::no\)\s*refusePages\(\);/, 'No refusal without a reason');
    assert.match(body('bool replacePages(unsigned side) {'), /if \(!repeatable\)\s*return false;/, 'The pages in use stay until the answer is there');
    const checks = [...body('void checkEdits() const {').matchAll(/(\w+)\.check\(/g)].map(([, name]) => name);
    assert.deepEqual(checks.slice(0, 3), ['windowImages', 'pageCheck', 'historySubmission'], 'The cause comes before the views that it spoiled');
  }
  check(source);
  assert.throws(() => check(source.replace('nextPages.grant.ask(gpu, [&] { askPages(side); });', 'askPages(side);')));
  assert.throws(() => check(source.replace('refusePages();\n', '')));
  assert.throws(() => check(source.replace(/if \(!repeatable\)\s*return false;/, '')));
  assert.throws(() => check(source.replace(/pageCheck\.check\([^;]+;/, '')));
});

test('WebGPU draws the stock resolve until the window has its finer history, and a refusal never ends the pipeline', () => {
  function check(text) {
    const body = name => text.slice(text.indexOf(name), text.indexOf('\n    }\n', text.indexOf(name)));
    const detail = body('bool windowDetail() {'), ask = body('void askHistory(std::uint64_t each) {'), take = body('void takeNext() {');
    // `checkEdits` throws for good after a refusal that `windowImages` saw. Only Config::repeatable uses a history at once.
    assert.deepEqual([...detail.matchAll(/^.*\bmakeHistory\(.*$/gm)].map(([line]) => line.trim()), ['windowImages.observe(gpu, [&] { next.buffers = makeHistory(size, planned); });']);
    assert.match(detail, /if \(!planned && !next\.grant\.asked\(\)\)\s*return false;/, 'A profile without a finer history is no refusal');
    assert.match(detail, /if \(repeatable\) \{\s*windowImages\.observe\([^;]+;[^;]+;\s*\} else if \(!next\.grant\.asked\(\)\) \{\s*each = historyWait\.next\(planned, extent\);/);
    assert.match(ask, /try \{\s*nextHistory\.grant\.ask\(gpu, \[&\] \{ nextHistory\.buffers = makeHistory\(size, each\); \}\);\s*\} catch/);
    assert.match(detail, /if \(next\.grant\.pending\(\) \|\| \(!next\.grant\.asked\(\) && \(nextWindow\.grant\.asked\(\) \|\| leaving\)\)\)\s*return false;/, 'The stock resolve draws until the answer is there');
    assert.match(detail, /else if \(next\.grant\.refused\(\)\) \{\s*each = historyWait\.refuse\(next\.buffers\.bytes \/ 2, extent\);\s*if \(!each\)\s*webgpu::explain\(historyReason,[^;]+;\s*dropHistory\(\);/, 'A refused pair goes away, and no refusal stays without a reason');
    // A history that starts in the middle of play holds nothing that the next picture may read.
    assert.match(detail, /\} else \{\s*historyWait\.granted\(\);\s*historyStarts = true;/);
    assert.match(text, /passes::view::History last\{[^;]*\.picture = target \|\| !historyStarts\};/);
    assert.match(text, /historyStarts &= !images\.temporal\.bytes;/);
    // One for the earlier size or profile must not reach the next images.
    assert.match(take, /profile = made\.shape\.views;\s*dropHistory\(\);/);
    assert.match(take, /if \(made\.window\.temporal\.bytes\)\s*historyWait\.granted\(\);\s*else\s*historyWait = \{\};/, 'Another size asks at once');
    assert.match(body('SceneStorage edit(const render::SceneEdit& change) {'), /historyWait\.retry\(\);/, 'An edit asks at once');
    // Nobody reads the one on its way once the images leave or the upscaler makes its own.
    assert.match(body('bool settle(bool view) {'), /case Late::Step::ask:\s*dropHistory\(\);\s*if \([^{]+\{[^{}]+\}\s*try \{\s*nextWindow\.grant\.ask/, 'Three sets never need room at once');
    assert.match(text, /if \(!slot && \(p\.camera\.window\.temporal\.bytes \|\| p\.upscales\[0\]\.policy\.missesHistory\(\)\)\) p\.dropHistory\(\);\s*struct Host final/);
  }
  check(source);
  for (const [from, to] of [
    ['nextHistory.grant.ask(gpu, [&] { nextHistory.buffers = makeHistory(size, each); });', 'windowImages.observe(gpu, [&] { nextHistory.buffers = makeHistory(size, each); });'],
    ['if (!planned && !next.grant.asked())', 'if (false)'],
    ['if (repeatable) {\n            windowImages.observe', 'if (true) {\n            windowImages.observe'],
    ['next.grant.pending() || (!next', '(!next'],
    ['historyStarts = true;', ''],
    ['.picture = target || !historyStarts', '.picture = true'],
    ['profile = made.shape.views;\n        dropHistory();', 'profile = made.shape.views;'],
    ['historyWait.retry();', ''],
    ['dropHistory();\n                \n                if (canvas', 'if (canvas'],
    ['missesHistory())) p.dropHistory();', 'missesHistory())) {}'],
  ]) {
    assert.ok(source.includes(from), from);
    assert.throws(() => check(source.replace(from, to)), from);
  }
});

test('WebGPU keeps the earlier render targets until it has the images of others, and a refusal never ends the pipeline', () => {
  function check(text) {
    const body = name => text.slice(text.indexOf(name), text.indexOf('\n    }\n', text.indexOf(name)));
    const set = body('void configureTargets(std::span<const RenderTarget> list) {'), settle = body('std::optional<bool> settleTargets() {');
    // A refusal outside of a Grant ends the pipeline. Only Config::repeatable and an empty list use the images at once.
    assert.equal([...text.matchAll(/\bbuildTargets\(/g)].length, 4, 'The definition, the one at once, the one with a Grant and the one of upscaling');
    assert.match(set, /if \(!here && \(repeatable \|\| list\.empty\(\)\)\) \{\s*DisplayTargets made;\s*\(void\)buildTargets\([^;]+;\s*acceptTargets\(made, true\);\s*return;\s*\}/);
    assert.match(body('void askTargets(bool finer = true) {'), /try \{\s*nextTargets\.grant\.ask\(gpu, \[&\] \{[\s\S]*?nextTargets\.clear = buildTargets\([^;]+, false, false\);\s*\}\);\s*\} catch/);
    assert.match(settle, /if \(!targetRequest \|\| lazyRaster \|\| next\.grant\.pending\(\)\)\s*return \{\};/, 'The earlier ones draw until the answer is there');
    assert.match(settle, /if \(!nextWindow\.grant\.asked\(\) && !leaving && !targetWait\.next\(\)\)\s*askTargets\(\);/, 'Two new sets never need room at once');
    assert.match(body('bool settle(bool view) {'), /!nextWindow\.grant\.asked\(\)\s*\? leaving \|\| nextTargets\.grant\.asked\(\) \? Late::Answer::later : Late::Answer::none/);
    assert.match(settle, /if \(next\.views != profile\) \{\s*dropTargets\(\);\s*return \{\};/, 'Images for an earlier view profile');
    assert.match(settle, /dropTargets\(\);\s*if \(finer\) \{\s*askTargets\(false\);\s*return \{\};\s*\}\s*webgpu::explain\(targetReason,[^;]+;\s*targetWait\.refuse\(\);\s*return false;/, 'No refusal stays without a reason');
    assert.match(settle, /next\.set\.monitor = monitorMaterials\(next\.set\.items\);/, 'The materials of before an edit');
    assert.match(body('void dropTargets() {'), /for \(const auto& target : nextTargets\.set\.items\)\s*target\.destroy\(\);/, 'No frame has used them, so their memory is free at once');
    assert.match(body('void acceptTargets('), /if \(!lazyRaster && !repeatable && !next\.items\.empty\(\)\)\s*leaving\.begin\(queue\);$/, 'The next question waits for the memory of the earlier ones');
    assert.match(body('SceneStorage edit(const render::SceneEdit& change) {'), /targetWait\.retry\(\);/, 'An edit asks at once');
    assert.match(text, /add\(pagesReason\);\s*add\(targetReason\);/);
    const draws = text.slice(text.indexOf('bool Pipeline::prepareTarget('));
    assert.match(draws, /if \(target >= items\.size\(\)\) \{\s*batch\.missed\(target, impl_->targetReason\.empty\(\)\);\s*return false;/, 'A view without images');
  }
  check(source);
  for (const [from, to] of [
    ['(repeatable || list.empty())', 'true'],
    ['lazyRaster || next.grant.pending()', 'lazyRaster'],
    ['!leaving && !targetWait', '!targetWait'],
    ['leaving || nextTargets.grant.asked() ?', 'leaving ?'],
    ['if (next.views != profile) {', 'if (false) {'],
    ['targetWait.refuse();\n', ''],
    ['next.set.monitor = monitorMaterials(next.set.items);', ''],
    ['items)\n            target.destroy();', 'items)\n            target.retire(gpu, true);'],
    ['!repeatable && !next.items.empty())\n            leaving.begin(queue);', '!repeatable && !next.items.empty())\n            ;'],
    ['targetWait.retry();', ''],
    ['batch.missed(target, impl_->targetReason.empty());', ''],
  ]) {
    assert.ok(source.includes(from), from);
    assert.throws(() => check(source.replace(from, to)), from);
  }
});

test('A view that draws into a picture which the browser refuses loses the picture and not the pipeline', () => {
  const part = file => stored(new URL(`../raysynapse/device/webgpu/${file}`, import.meta.url)).replace(/\/\/[^\n]*/g, '');
  function check(text, window, submission) {
    const fit = window.slice(window.indexOf('bool fit('), window.indexOf('bool pending()', window.indexOf('bool fit(')));
    // A group of a refused image is an error too. Outside of the Grant it reaches the page.
    assert.match(fit, /grant\.ask\(gpu, \[&\] \{[\s\S]+CreateTexture\([\s\S]+CreateView\([\s\S]+CreateBindGroup\([^;]+;\s*\}\);\s*return true;/);
    assert.match(window, /excuse\(\) const \{\s*return \[grant = grant, lost = lost\] \{\s*const bool excused = grant\.pending\(\) \|\| grant\.refused\(\);\s*if \(excused\)\s*\*lost = true;\s*return excused;/);
    assert.match(submission, /if \(\(status == wgpu::PopErrorScopeStatus::Success && \(type == wgpu::ErrorType::NoError \|\| excused\(\)\)\) \|\|/, 'A lost device counts always');
    // The small one has its memory before the large ones ask, and a refused one asks with them again.
    assert.match(text, /if \(canvas\.width != size\.width \|\| canvas\.height != size\.height\) \{\s*earlier\.retry\(gpu\);\s*\(void\)earlierPicture\(hdrActive\);\s*\}\s*try \{\s*nextWindow\.grant\.ask/);
    const draws = text.slice(text.indexOf('field->record(shared(), recorder);'), text.indexOf('MORE_COPIES'));
    assert.match(draws, /^[^;]+;\s*\}\s*wgpu::CommandEncoder ahead;\s*if \(!target && output\.Get\(\) != canvasView\.Get\(\) && earlier\.pending\(\)\)\s*ahead = std::exchange\(encoder, gpu\.CreateCommandEncoder\(\)\);/, 'The scene and the field go without the picture');
    assert.ok(draws.indexOf('ahead = ') < draws.indexOf('po::picture('));
    assert.match(draws, /if \(ahead\) \{\s*\(field && field->lasting\(\) \? fieldSubmission : historySubmission\)\.submit\(gpu, \[&\] \{ ScenePass::submit\(ahead\); \}\);\s*historySubmission\.submit\(gpu, send, earlier\.excuse\(\)\);\s*\} else if/);
    assert.equal([...text.matchAll(/excuse\(\)/g)].length, 1, 'Every other submission counts');
    assert.match(text, /if \(impl_->earlier\.lostPictures\(\)\)\s*reset\(\);\s*if \(impl_->settle\(view\)\)/, 'The next view reads no history of a lost one');
  }
  const files = [source, part('next-window.hpp'), part('submission-check.hpp')];
  check(...files);
  for (const [at, from, to] of [
    [0, 'earlier.retry(gpu);', ''],
    [0, '(void)earlierPicture(hdrActive);', ''],
    [0, ' && earlier.pending())', ' && false)'],
    [0, 'send, earlier.excuse()', 'send'],
    [0, '[&] { ScenePass::submit(ahead); });', '[&] { ScenePass::submit(ahead); }, earlier.excuse());'],
    [0, 'lostPictures())\n        reset();', 'lostPictures())\n        ;'],
    [1, '            group = gpu.CreateBindGroup(&bound);\n        });', '        });\n        group = gpu.CreateBindGroup(&bound);'],
    [1, '*lost = true;', ';'],
    [2, 'status == wgpu::PopErrorScopeStatus::Success && (type == wgpu::ErrorType::NoError || excused())', 'excused() || (status == wgpu::PopErrorScopeStatus::Success && type == wgpu::ErrorType::NoError)'],
  ]) {
    assert.ok(files[at].includes(from), from);
    assert.throws(() => check(...files.map((text, i) => i === at ? text.replace(from, to) : text)), from);
  }
});

test('WebGPU publishes only encoded gas and fog on the accepted prefix or full submission', () => {
  const shared = file => stored(new URL('../raysynapse/device/passes/' + file, import.meta.url));
  // after() can end the walk behind a step, and the view then hands over what it has.
  const after = record.slice(record.indexOf('const auto after = '), record.indexOf('fo::Body body{'));
  const ends = [...after.matchAll(/case fo::(\w+):[^:]*?return !/g)].map(match => match[1]);
  assert.deepEqual(ends, ['sky', 'opaque', 'front']);
  assert.match(record, /if \(!fo::record<fo::webgpu>\(sceneView, body\)\)\s*return sendUnseen\(\);/);
  const order = /constexpr std::array shared\{([^}]+)\}/.exec(shared('frame-order.hpp'))[1].split(',').map(step => step.trim());
  const at = ['sky', 'smoke', 'fog', 'opaque'].map(step => order.indexOf(step));
  assert.ok(at.every((place, i) => place > (at[i - 1] ?? -1)), 'Exercise a wait both before simulation and after the medium is encoded');
  const scene = [...record.matchAll(/\b(passes::submitted|queue\.Submit|submittedScene|sendUnseen|lastPass->draw|ScenePass::submit)\s*\(/g)]
    .map(match => match[1]);
  assert.deepEqual(scene.slice(0, 3), ['passes::submitted', 'queue.Submit', 'submittedScene']);
  assert.deepEqual(scene.slice(scene.lastIndexOf('sendUnseen') + 1), ['lastPass->draw', 'ScenePass::submit', 'submittedScene', 'ScenePass::submit', 'passes::submitted']);
  assert.equal(scene.filter(step => step === 'submittedScene').length, 2);
  assert.match(record, /\.gas = gasWork, \.mist = fogWork,/);
  const frame = shared('frame-steps.hpp');
  assert.match(frame, /scene::smoke\([^;]+,\s*effects\.gas\);/);
  assert.match(frame, /scene::fog\([^;]+,\s*effects\.mist\);/);
});

// The owner of a field publishes its state and the snapshot together. Its own test covers a plan that another one replaced.
test('WebGPU records the field after the last wait and publishes it once, after full submission', () => {
  const full = calls.slice(calls.lastIndexOf('sendUnseen') + 1);
  assert.deepEqual(full, ['field->record', 'ScenePass::submit', 'ScenePass::submit', 'passes::submitted(0, mapping']);
  // The errors of that submission belong to the field when it leaves something behind. The effects start the copies back first.
  const watched = text => /if \(field && field->lasting\(\)\)\s*fieldSubmission\.submit\(gpu, send\);[\s\S]+passes::submitted\(0, [^;]*\beffectContext, [^;]*\bfield\);/.test(text);
  assert.ok(watched(record), 'Watch the submission of a field');
  assert.ok(!watched(record.replace('fieldSubmission.submit(gpu, send)', 'historySubmission.submit(gpu, send)')));
  assert.ok(!watched(record.replace(', field);', ');')));
});

test('WebGPU rejects late media failures before mutating another view', () => {
  assert.match(source, /void checkEdits\(\) const {\s*windowImages\.check\([^;]+;\s*pageCheck\.check\([^;]+;\s*historySubmission\.check\([^;]+;\s*fieldSubmission\.check\(/);
  assert.match(record, /\.occlusion = occlusion\.running\(\), \.current = occlusion\.current\(\),/);
  assert.match(record, /const bool media = opened \|\| falling \|\| fog\.ready\(\) \|\| \(packet\.volumes && !packet\.volumes->empty\(\)\)/);
  assert.match(record, /fieldSubmission\.submit\(gpu, send\);\s*else\s*historySubmission\.submit\(gpu, send\)/);
  assert.match(publicCalls, /Pipeline::requireHistory\(\) const \{\s*impl_->requireUsable\(\);/);
  assert.match(source, /void requireUsable\(\) const \{ checkEdits\(\); \}/);
  const api = stored(new URL('../raysynapse/device/transport.cpp', import.meta.url));
  assert.equal([...api.matchAll(/Pipeline::exposure\([^{}]*\) const \{[^{}]*requireHistory\(\);[^{}]*manualReading\(/g)].length, 2);
  assert.ok(record.indexOf('checkEdits();') >= 0 && record.indexOf('checkEdits();') < record.indexOf('queue.WriteBuffer('));
});

test('WebGPU confirms the last submission and plans a field before new queue writes', () => {
  const firstWrite = record.indexOf('queue.WriteBuffer(');
  assert.ok(firstWrite >= 0);
  const plans = text => /field->confirm\(shared\(\)\);\s*field->prepare\(shared\(\), packet\.field\);/.test(text);
  assert.ok(plans(record.slice(0, firstWrite)), 'Confirm the previous submission before admitting the same public tag');
  assert.ok(!plans(record.replace('field->confirm(shared());', '')));
  assert.match(publicCalls, /Pipeline::pollField\([^{]+\{\s*return impl_->run\(\[&\] \{\s*impl_->requireUsable\(\);[\s\S]+?impl_->openFieldRead\(\);\s*return field->poll\(/);
  assert.match(source, /void openFieldRead\(\) \{ field->confirm\(shared\(\)\); \}/);
});

test('Every adapter publishes a pose through the shared frame right after queue acceptance', () => {
  const read = file => stored(new URL(`../raysynapse/device/${file}`, import.meta.url)).replace(/\/\/[^\n]*/g, '');
  const adapters = {
    d3d12:[['d3d12/transport.cpp'], /slot\.serial = context\.submit\(list\);[\s\S]{0,160}passes::deform::submitted\(posing, offscreen != nullptr, skin, poseOwner\);/],
    webgpu:[['webgpu/transport.cpp'], /ScenePass::submit\(encoder\);\s*submittedScene\(\);\s*passes::deform::submitted\(posing, target != nullptr, skin, poseOwner\);/],
    vulkan:[['vulkan/transport.cpp', 'vulkan/transport-passes.cpp'], /passes::deform::submitted\(p\.posing, view != 0, geometry\.skin,/],
  };
  const check = (text, accepted) => {
    assert.match(text, accepted);
    for (const once of ['deform::submitted(', 'posing.begin(', 'posing.presented();'])
      assert.equal(text.split(once).length, 2, once);
    assert.doesNotMatch(text, /\bskins?\.committed\(|deformation->committed\(/);
  };
  for (const [files, accepted] of Object.values(adapters)) {
    const text = files.map(read).join('\n');
    check(text, accepted);
    // A second commit is a defect in any file of the adapter.
    for (const late of ['g.skin.committed();', 'skins.committed();', 'g.deformation->committed();'])
      assert.throws(() => check(text + late, accepted));
  }
  const vulkan = read('vulkan/transport.cpp');
  assert.equal(vulkan.split('->beginPose(').length, 2);
  assert.ok(vulkan.indexOf('->beginPose(') < vulkan.indexOf('->beginFlight('));
});
