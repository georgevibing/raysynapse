// Source regressions for native ownership boundaries. Windows/WARP exercises
// their runtime behaviour; these checks cannot establish GPU correctness.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const read = (file) => readFileSync(new URL(file, import.meta.url), 'utf8').replaceAll('\r\n', '\n');
const transport = read('transport.cpp');
const targets = read('targets.hpp');
const policy = read('../upscaling/policy.cpp'), plan = read('../upscaling/plan.cpp');
function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  let from = start + signature.length;
  if (signature.endsWith('(')) {
    let parens = 1;
    for (; from < source.length && parens > 0; ++from) {
      if (source[from] === '(') ++parens;
      else if (source[from] === ')') --parens;
    }
  }
  const open = source.indexOf('{', from);
  let depth = 1;
  for (let i = open + 1; i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    if (source[i] === '}' && --depth === 0)
      return source.slice(open + 1, i).replace(/\/\/[^\n]*/g, '');
  }
  assert.fail(`Unclosed ${signature}`);
}

test('whatever draws surfaces behind the resolve says that its bindings are gone', () => {
  // The resolve of an upscaler or a vendor binds a heap and a root signature of its own, and does not note that where
  // the bindings of the scene look for it. draws-tests.cpp has the calls that follow.
  const check = text => {
    const tail = text.slice(text.indexOf('po::picture('));
    const binds = [...tail.matchAll(/bindings\.bind\(|sceneView\.open\(|scene::foreground\(/g)];
    assert.equal(binds.length, 2, 'The thin foreground and the outlines');
    for (const { index } of binds) {
      const before = tail.slice(0, index), told = before.lastIndexOf('bindings.lost();');
      assert.ok(told > before.lastIndexOf('[&]'), 'The pass itself has to say so');
      assert.doesNotMatch(before.slice(told), /\.record\(|upPart->/, 'Nothing else may bind in between');
    }
    assert.match(text, /unsent\.vendorSubmitted = true;(?:\s*\/\/[^\n]*)*\s*bindings\.lost\(\);/, 'A vendor leaves a list without bindings');
  };
  check(transport);
  for (const { index } of transport.matchAll(/bindings\.lost\(\);/g))
    assert.throws(() => check(transport.slice(0, index) + transport.slice(index + 'bindings.lost();'.length)));
});

test('a window raster switch waits for window users, not unrelated target submissions', () => {
  const switchRaster = body(transport, 'bool switchRaster(bool wait)');
  assert.match(switchRaster, /context\.finished\(viewFence\(0\)\)/);
  // A frame never waits. The first render targets have one try and end the window frame first.
  const asked = 'if (wait) context.wait(viewFence(0));';
  assert.equal(switchRaster.split(asked).length, 2, 'One wait, for a caller that asks for it');
  assert.doesNotMatch(switchRaster.replace(asked, ''), /context\.(?:latest|drain|wait)\s*\(/);
  assert.match(readFileSync(new URL('../view.cpp', import.meta.url), 'utf8'), /if \(!switchRaster\(\)\) \{\s*upscaling::abandoned/);
  const fence = body(transport, 'UINT64 viewFence(');
  assert.match(fence, /if\s*\(slot\)/);
  assert.match(fence, /targets\.at\(slot - 1\)\.flights/);
  assert.match(fence, /else\s+for\s*\(const auto& flight : slots\)/);
});

test('Off and back again retries a refusal, also when Off was never drawn', () => {
  const requests = readFileSync(new URL('../transport.cpp', import.meta.url), 'utf8');
  assert.equal(requests.match(/\+\+view(?:\.|->)edits;/g)?.length, 2, 'The window and a target count their edits');
  const prepare = body(policy, 'Choice UpscalePolicy::prepare(');
  assert.match(prepare, /std::exchange\(edits, owner\.edits\) != owner\.edits && anyRefused\(\);/);
  assert.match(prepare, /const bool edited = again \|\|/);
  assert.match(body(policy, 'bool UpscalePolicy::anyRefused()'), /return history \|\| enlarging \|\| std::ranges::any_of\(refused,/);
  assert.match(body(policy, 'void UpscalePolicy::forget()'), /refused = \{\};\s*history = enlarging = \{\};[\s\S]*wait\.retry\(\);/);
  for (const adapter of ['transport.cpp', '../webgpu/transport.cpp', '../vulkan/transport.cpp']) {
    const own = body(read(adapter), 'upscaling::Choice Pipeline::prepareUpscale(');
    assert.match(own, /policy\.prepare\(std::move\(input\), owner, host\)/, `${adapter} asks the shared policy`);
    assert.doesNotMatch(own, /\bedits\b|\brefused\[/, `${adapter} keeps no rule of its own`);
  }
  // A refused change of the scene samples has one memory too. In the browser the targets' requests count as well.
  assert.match(body(policy, 'bool SampleSwitch::ask('), /if \(wanted == next\)\s*return false;\s*wanted = next;\s*done\(\);/);
  const web = read('../webgpu/transport.cpp');
  assert.match(body(web, 'void askRaster('), /edits \+= view->history\.upscale->edits;[\s\S]*sampleSwitch\.ask\(\{\{owner\.width, owner\.height\}, edits, owner\.targetTries, owner\.viewSet\}\)/);
  const gate = body(web, 'bool Pipeline::prepareTargetFrame()');
  assert.match(gate, /p\.askRaster\(\*this\);[\s\S]*prepareRasterTargets\(samples\)/);
  // New render targets alone leave the images of the window as they are, so its history goes on, also while it waits for them.
  const keeps = text => {
    assert.match(text, /p\.sampleSwitch\.wait\(view\);/);
    assert.doesNotMatch(text, /abandoned\(/);
    assert.match(text, /newCamera = previousSamples != p\.camera\.samples;[\s\S]*if \(newCamera\)\s*reset\(\);/);
    assert.equal(text.match(/\breset\(\)/g).length, 1);
  };
  keeps(gate);
  assert.throws(() => keeps(gate.replace(/if \(newCamera\)\s*reset\(\);/, 'reset();')));
  assert.match(body(requests, 'bool Pipeline::holdWindow('), /upscaling::held\(\*direct\.upscale\);/);
  for (const [adapter, memory, edits] of [['transport.cpp', 'impl_->sampleSwitch', 'direct\\.upscale'], ['../vulkan/transport.cpp', 'memory', 'view']])
    assert.match(body(read(adapter), 'bool Pipeline::switchRaster(bool'),
      new RegExp(`${memory}\\.ask\\(\\{\\{width, height\\}, ${edits}->edits, targetTries, viewSet\\}\\)`), `${adapter} asks the shared memory`);
  // The one try of the first render targets counts as a new one.
  const set = body(requests, 'void Pipeline::setTargets(');
  assert.match(set, /\+\+targetTries;[\s\S]*?sceneSamples == 1;\s*const bool switchPair = wantsPair && switchRaster\(true\);[\s\S]*?configureTargets\(list\);\s*\} catch/);
});

test('history charges are cached at creation and cleared with their images', () => {
  const stock = body(transport, 'UINT64 stockBytes(');
  assert.doesNotMatch(stock, /GetResourceAllocationInfo|GetDesc|\bfor\s*\(/);
  assert.match(stock, /stockColorBytes\(slot\)\s*\+\s*stockDetail\(slot\)\.allocationBytes/);
  for (const [source, signature, field] of [
    [transport, 'd3d12::TemporalPair historyPair(', 'allocationBytes'],
    [transport, 'bool windowImages(', 'stockColorBytes'],
    [targets, 'inline TargetView createTarget(', 'stockColorBytes'],
  ]) assert.match(body(source, signature), new RegExp(`${field} = .*(?:GetResourceAllocationInfo|CardSizes)`));
  const release = body(transport, 'bool releaseStock(');
  assert.match(release, /stockColorBytes\(slot\) = 0/);
  assert.match(release, /spare\.window\.stockColorBytes = 0/);
  const restore = body(transport, 'UpscaleHost::Answer restoreStock(');
  assert.match(restore, /stockColorBytes\(slot\) = 2 \* one/);
  assert.match(restore, /spare\.window\.stockColorBytes = stockColorBytes\(0\)/);
});

test('ordinary targets defer their budgeted pair until a temporal view while provider fallback stays eager', () => {
  const pipeline = read('../view.cpp');
  assert.match(pipeline, /const bool temporal = input\.sampling == render::Sampling::temporal;/);
  assert.match(pipeline, /temporal && prepareDetail\(target\) \? activeViews\.temporalScale : TemporalScale::off/);
  // The shared plan divides the memory. The transport creates what the plan grants.
  const configure = body(transport, 'void configureTargets('), views = body(transport, 'bool configureViews(');
  for (const text of [configure, views])
    assert.match(text, /auto room = viewRoom\(card\(\)\);\s*dropTargets\(room\.card\);/);
  assert.match(configure, /passes::view::divide\(list, shares, room, sizes\);[\s\S]*furnish\(next, shares, NewMemory::unknown\);/);
  assert.match(views, /passes::view::divide\(\{width, height\}, \{\.bare = owned\}, shapes, shares, room, sizes\);[\s\S]*furnish\(parts, shares, NewMemory::zeroed\);/);
  const furnish = body(transport, 'void furnish(');
  assert.doesNotMatch(furnish, /\bcard\(\)|localHeadroom/);
  assert.match(furnish, /if \(share\.history && upscalePrepared\) \{\s*pair = historyPair\(share\.history, true\);[^}]*\} else if \(share\.history\) \{\s*pair\.plan = \{share\.history, [^}]*\};\s*\}/);
  assert.match(furnish, /imageBytes = share\.pictures \+ pair\.plan\.charge \+ pair\.allocationBytes \+ view\.reflection\.mirrorBytes;/);
  const room = body(transport, 'passes::view::Room viewRoom(');
  assert.match(room, /\.history = known \? profile\.temporalHistory : TemporalHistory::output,/);
  assert.match(room, /\.unit = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT,\s*\.card = known\}/);
  const prepare = body(transport, 'bool prepareDetail(');
  assert.match(prepare, /if \(pair\.bytes\)\s*return true;/);
  assert.match(prepare, /historyPair\(bytes, true\)/);
  assert.match(prepare, /if \(target\)\s*target->setHistory\(std::move\(next\)\);\s*else\s*pair = std::move\(next\);/);
  assert.match(body(read('targets.hpp'), 'void setHistory('), /imageBytes = residentBytes\(\) \+ next\.allocationBytes;\s*temporal = std::move\(next\);/);
  assert.match(prepare, /wait\.reserve\(shareAgain\(slot, false, wait\.refused\(\)\)\.history, size, make\) \|\| make\(0\);/);
  // A refused mirror leaves the view as it is: no allocation stands outside of the handler.
  assert.match(body(transport, 'void returnMirror('), /try \{\s*next = reflections\(w, h\);\s*next\.addMirror\([^;]+;\s*\} catch \(const NoMemory&\) \{\s*return false;/);
  assert.match(body(transport, 'bool addMirror('), /catch \(const NoMemory&\) \{\s*view = \{\};[^\n]*\s*view = reflections\(w, h\);/);
  assert.match(body(transport, 'std::uint64_t Pipeline::targetStorage('), /targets\[index\]\.residentBytes\(\)/);
  assert.match(views, /target\.temporal = std::move\(made\.targets\[i\]\.temporal\)/);
  assert.match(transport, /const auto detail = [^;]*\(detailPair\.bytes \? detailPair : noDetail\)\.data\[of\]\.Get\(\)/);
  assert.match(transport, /\.prior = detail\(1 - historyWrite\),\s*\.next = EffectContext::Lent\{detail\(historyWrite\), /);
});

test('spatial binding refusal retries on an edit while idle off frames skip preparation', () => {
  const prepare = body(transport, 'upscaling::Choice Pipeline::prepareUpscale(');
  const edit = body(prepare, 'void edited(bool)');
  assert.match(edit, /if\s*\(!view\.part->status\(\)\.spatialReady\)\s*view\.inputColor\.Reset\(\)/);
  assert.match(prepare, /single\s*\?\s*view\.inputColor\.Get\(\) != color\.Get\(\)(?:\s*\|\|\s*view\.inputReflection\.Get\(\) != reflection\.Get\(\))?\s*:\s*bool\(view\.inputColor\)/);
});

test('both backends accept reduced FSR render extents on offscreen targets and only submit drawn targets to the batch', () => {
  const webgpu = read('../webgpu/transport.cpp');
  const pipeline = read('../pipeline.hpp');
  assert.match(body(transport, 'd3d12::TargetView* selectTarget('),
    /detail::targetViewport\(packet\.temporal\.scale,\s*target\.shape\.width,\s*target\.shape\.height,\s*packet\.upscalePrepared,\s*packet\.upscale\)/);
  assert.match(body(webgpu, 'DisplayTarget* select('),
    /detail::targetViewport\(packet\.temporal\.scale,\s*target\.shape\.width,\s*target\.shape\.height,\s*packet\.upscalePrepared,\s*packet\.upscale\)/);
  const renderTo = body(pipeline, 'void renderTo(');
  assert.match(renderTo, /if\s*\(run\([^;]+\)\)\s*batch\.add\(target\);/);
});

test('restoring temporal fallback waits for the view fence instead of drawing spatial in a loop', () => {
  const prepare = body(transport, 'upscaling::Choice Pipeline::prepareUpscale(');
  assert.match(prepare, /\.busy = !p\.context\.finished\(p\.viewFence\(slot\)\)/);
  assert.match(prepare, /\.unit = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT\}/);
  const restore = body(policy, 'UpscaleHost::Answer UpscalePolicy::restore(');
  const held = restore.indexOf('if (live.busy)\n        return {State::hold};'), made = restore.indexOf('host.restore(asked)');
  assert.ok(held > 0 && held < made, 'nothing is allocated while a submission reads the old images');
  assert.match(restore, /historyBytes\(\{size\.width, size\.height\}, offer\.history, offer\.historyLimit, offer\.unit, beside,/);
  assert.match(body(read('../temporal.cpp'), 'void enlarge('), /most - most % \(2 \* unit\)/, 'the room counts whole allocations');
  const wait = body(policy, 'const auto hold = [&](Choice choice, std::string detail)');
  assert.match(wait, /choice\.draw = false;/);
  assert.match(wait, /state\.preparing = true;/);
  assert.match(wait, /return report\(choice, /);
  assert.match(body(policy, 'Choice UpscalePolicy::prepare('), /if \(answer\.state == State::hold\)\s*return hold\(choice, answer\.detail\.empty\(\)/);
  assert.match(body(transport, 'std::optional<UINT64> localHeadroom('), /context\.localMemory\(\)/);
  assert.match(body(read('context.cpp'), 'Context::LocalMemory> Context::localMemory('), /\|\|\s*!usage\.Budget/);
  const refusals = read('../../../examples/kit-check/refusals.cpp');
  assert.match(refusals, /use\.name=="Upscale fallback history" \|\| use\.name=="Picture history"/);
  assert.ok(refusals.indexOf('without a refusal:') < refusals.indexOf('no upscaling allocation was observed'),
    'control frame errors report before downstream allocation checks');
});

test('vendor DLSS/AMD transport preserves reversed depth, held-frame serials, aggregate memory cap and Streamline tag contracts', () => {
  const upscale = read('upscale/upscale.cpp');
  const dlss = read('upscale/dlss.cpp');
  const vendorPart = read('upscale/vendor-part.cpp');
  const owner = read('upscale/transport-owner.cpp');
  const shared = read('../transport.cpp');
  const pipeline = read('../pipeline.hpp');
  const streamlineCmake = read('upscale/streamline.cmake');
  const amdCmake = read('upscale/amd.cmake');

  // Reversed depth passes reversed current and previous matrices to vendors.
  const vendorSubmit = body(transport, 'if (vendor)');
  assert.match(vendorSubmit, /std::memcpy\(input\.viewProjection\.data\(\),\s*&frame\.vp\[0\]\[0\]/);
  assert.match(body(vendorSubmit, 'if (reverse)'), /detail::reverseDepth\(previous,\s*previousPlanes\);/);
  // Mid-submission exceptions track list-closed, transfer-submitted and vendor-submitted progress accurately.
  assert.match(vendorSubmit, /if\s*\(progress\.sceneClosed\)\s*unsent\.list = nullptr;/);
  assert.match(vendorSubmit, /if\s*\(progress\.vendorSubmitted\)\s*unsent\.vendorSubmitted = true;/);
  assert.match(vendorSubmit, /if\s*\(progress\.transferSubmitted\)\s*sets->budget\.submitted\(cursor\);/);

  // Held frames and duplicate renderTo(target) advance the vendor frame serial within MAX_FRAMES_IN_FLIGHT without false Present events.
  assert.match(body(shared, 'void Pipeline::endBatch()'), /finishVendorFrame\(\);/);
  assert.match(body(pipeline, 'void renderTo('), /if\s*\(batch\.drawn\(target\)\)\s*finishVendorFrame\(\);/);
  assert.match(body(transport, 'void Pipeline::finishVendorFrame()'), /vendors->advanceFrame\(\);/);
  assert.match(body(transport, 'void giveUp('), /vendors->advanceFrame\(\);/);
  assert.match(vendorPart, /adapter->submitted\(view\);\s*if\s*\(auto\*\s*owner\s*=\s*context\.vendors\(\)\)\s*owner->markFrameUsed\(!amd\);/);
  const advance = body(owner, 'void TransportOwner::advanceFrame()');
  assert.match(advance, /if\s*\(!impl->frameUsed\)\s*return;/);
  assert.doesNotMatch(advance, /TestEvent::presented/);
  assert.match(owner, /maxUnpresentedOffscreenDlss\s*=\s*4/);
  assert.match(owner, /maxUnpresentedWindowDlss\s*=\s*6/);

  // Aggregate vendor memory cap is restored after prepareVendor, and prepareVendor rejects over-budget growth directly.
  const prepare = body(transport, 'upscaling::Choice Pipeline::prepareUpscale(');
  const prepareCall = prepare.indexOf('view.part->prepareVendor(');
  const restoreCap = prepare.indexOf('vendors.memoryLimit(', prepareCall);
  assert.ok(prepareCall > 0 && restoreCap > prepareCall, 'restore aggregate memoryLimit after prepareVendor');
  assert.match(prepare, /canAcquireDlssToken\(slot == 0\)/);
  assert.match(prepare, /if\s*\(camera->reason\(\) != UpscaleReason::none\)\s*view\.policy\.refuseAll\(camera->reason\(\)/);
  assert.match(prepare, /upscaling::decline\(support\.dlss, UpscaleReason::notPrepared,/);
  assert.match(prepare, /upscaling::decline\(support\.fsrRuntime, UpscaleReason::notPrepared,/);
  assert.match(vendorPart, /grown\s*>\s*available/);
  assert.match(vendorPart, /provider\.release\(view\)/);
  // Non-fatal per-view encode refusals do not latch device-wide provider refusal; vendor encode is timed.
  assert.match(vendorPart, /const bool fatal = failure == Reason::evaluationFailed \|\| failure == Reason::memoryRefused \|\|\s*failure == Reason::deviceLost \|\| failure == Reason::sessionMismatch;/);
  assert.match(vendorPart, /TimedPass pass\(\*flight\.list\.Get\(\),\s*amd \? "Vendor FSR" : "Vendor DLSS"\);/);

  // DLSS preserves pre-exposed radiance, passes biasHint, uses eValidUntilEvaluate, correct Extent top/left, projection aspect, and transactional prepare.
  assert.match(dlss, /dlssPolicy::exposureScale\(frame\.preExposure\)/);
  assert.match(dlss, /images\.biasHint = i\.biasHint;/);
  assert.match(vendorPart, /"Vendor DLSS bias hint"/);
  assert.match(upscale, /sl::kBufferTypeBiasCurrentColorHint/);
  assert.match(upscale, /sl::Extent\s+depthRect\{\.top\s*=\s*input\.depthY,\s*\.left\s*=\s*input\.depthX/);
  assert.match(upscale, /sl::ResourceLifecycle::eValidUntilEvaluate/);
  assert.match(upscale, /c\.cameraAspectRatio\s*=\s*m\.projection\[1\]\[1\]\s*\/\s*m\.projection\[0\]\[0\]/);
  assert.match(upscale, /sl::Result::eErrorDriverOutOfDate/);
  const slPrepare = body(upscale, 'bool Session::prepare(');
  assert.ok(slPrepare.indexOf('api->configure(candidate.viewport') < slPrepare.indexOf('api->release(sl::kFeatureDLSS, slot->viewport)'),
    'Session::prepare must validate candidate before releasing old slot');
  assert.match(slPrepare, /slot->estimate = 0;/);

  // Every backend preserves fallback state.detail and populates vendor mode reasons.
  const menu = body(policy, 'UpscaleSupport offered(');
  assert.match(menu, /support\.dlss\.provider = UpscaleActive::dlss;/);
  assert.match(menu, /upscaling::decline\(support\.dlss, UpscaleReason::backendUnavailable\);/);
  assert.match(body(plan, 'void decline('), /for\s*\(auto&\s*mode\s*:\s*technique\.modes\)\s*mode\.reason = reason;/);
  assert.match(policy, /else if\s*\(choice\.reason == UpscaleReason::none\)\s*state\.detail\.clear\(\);\s*else if\s*\(!technique \|\| edited \|\| state\.reason != choice\.reason \|\| state\.detail\.empty\(\)\)\s*state\.detail = upscaling::choiceDetail\(input, choice, state\.support\);/);

  // Vendor header downloads retry three times while keeping pinned SHA-256 and TLS verification.
  for (const cmake of [streamlineCmake, amdCmake]) {
    assert.match(cmake, /foreach\(attempt RANGE 1 3\)/);
    assert.match(cmake, /EXPECTED_HASH "SHA256=\$\{checksum\}" TLS_VERIFY ON/);
    assert.match(cmake, /file\(REMOVE "\$\{file\}"\)/);
  }
});
