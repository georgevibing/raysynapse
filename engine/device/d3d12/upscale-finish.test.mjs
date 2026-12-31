// Source contracts for the native finish integration. Windows compilation and
// GPU validation are required separately; these checks establish neither.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const source = readFileSync(new URL('./transport.cpp', import.meta.url), 'utf8');
const bridge = readFileSync(new URL('./upscale-part.cpp', import.meta.url), 'utf8');
const steps = readFileSync(new URL('./upscale/steps.hpp', import.meta.url), 'utf8');
const part = readFileSync(new URL('../passes/upscale-view.hpp', import.meta.url), 'utf8');
const temporal = readFileSync(new URL('../passes/temporal.hpp', import.meta.url), 'utf8');
const policy = readFileSync(new URL('../upscaling/policy.cpp', import.meta.url), 'utf8');
const pipeline = ['../pipeline.hpp', '../view.cpp'].map(name => readFileSync(new URL(name, import.meta.url), 'utf8')).join('\n');
const focus = readFileSync(new URL('../passes/focus.hpp', import.meta.url), 'utf8');
const shared = readFileSync(new URL('../passes/resolve.hpp', import.meta.url), 'utf8');
const display = readFileSync(new URL('../passes/display.hpp', import.meta.url), 'utf8');
const record = source.slice(source.indexOf('bool record(const Packet&'), source.indexOf('\nPipeline::Pipeline('));
const prepare = source.slice(source.indexOf('upscaling::Choice Pipeline::prepareUpscale('), source.indexOf('bool Pipeline::switchRaster('));

function body(text, signature) {
    const start = text.indexOf(signature);
    assert.ok(start >= 0, signature);
    const open = text.indexOf('{', start);
    let depth = 1;
    for (let at = open + 1; at < text.length; ++at) {
        if (text[at] === '{') ++depth;
        else if (text[at] === '}' && --depth === 0) return text.slice(open + 1, at);
    }
    assert.fail(`Unclosed ${signature}`);
}

function depthConsumers(text) {
    assert.match(text, /focus\.record\([^;]+\{\{&feedback\}, READ, READABLE\}/);
    assert.match(text, /auto& feedback = \*feedbackImage\(\);/);
    const select = body(text, 'const auto feedbackImage =');
    assert.match(select, /mx::feedback\(mx::resolve\(fsr, spatial\)/);
    assert.match(select, /HISTORY0 \+ historyWrite[\s\S]*, HDR,[\s\S]*return upPart->result\(\);/);
    assert.match(text, /delivery\.bind\(reinterpret_cast<std::uintptr_t>\(&feedback\)\)/);
    const encoded = text.indexOf('unsent.upscaleTicket = upPart->encode(');
    const readable = text.indexOf('transition(list, feedback, READABLE, READ);');
    const restored = text.indexOf('transition(list, feedback, READ, READABLE);');
    assert.ok(encoded >= 0 && encoded < readable && readable < restored, 'sharp result must enter and leave pixel-read state');
    for (const consumer of ['falling.drops(', 'focus.record(', 'outlines.record(', 'debugShapes.record(']) {
        const at = text.indexOf(consumer);
        assert.ok(readable < at && at < restored, `${consumer} must be inside the sharp depth state bracket`);
    }
    assert.ok(text.indexOf('mapping.record(') < text.indexOf('outlines.record('), 'outlines must follow output mapping');
    assert.ok(text.indexOf('debugShapes.record(') < text.indexOf('hudPass.record('), 'HUD must follow debug drawing');
}

test('native finish consumers read the sharp physical depth with balanced resource states', () => {
    // The shared finish borrows it from this state and gives it back.
    assert.match(part, /case Resource::result: return at\.lent\(own\(Picture::result\), use\);/);
    assert.match(steps, /Lent lent\(const EffectContext::Image& image, graph::State use\) \{ return lent\(\{image\.resource\}, REST, use\); \}/);
    assert.match(steps, /REST = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE \| D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;/);
    assert.match(record, /constexpr auto READABLE = READ \| D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;/);
    depthConsumers(record);
    assert.throws(() => depthConsumers(record.replace(
        'transition(list, feedback, READABLE, READ);', '')));
    assert.throws(() => depthConsumers(record.replace(
        'return upPart->result();', 'return surface(*raster, HISTORY0 + historyWrite, offscreen).Get();')));
});

function foreground(text) {
    assert.match(text, /mr::solids\(thin, thinOverlay,/);
    assert.equal(text.match(/po::foreground\(!thin\.features\.empty\(\), packet\.temporal\.scale != TemporalScale::off, fsr\)/g)?.length, 1);
    assert.match(text, /Feedback::foreground\(frame, viewWidth, viewHeight,\s*!thin\.radialCoverage && !effects\.continuousLighting\)/);
    const shared = readFileSync(new URL('../passes/temporal.hpp', import.meta.url), 'utf8');
    assert.match(shared, /frame\.finishBloom\.w \+= 4\.f/);
    assert.match(shared, /frame\.reserved\[2\]\.z = float\(width\)/);
    assert.match(shared, /frame\.reserved\[2\]\.w = float\(height\)/);
    assert.match(shared, /frame\.reserved\[3\]\.w = split \? -1\.f : -2\.f/);
    assert.match(shared, /frame\.spare\[0\]\.x = 0/);
    assert.match(text, /upscaleForeground \? slot.begin\(context, std::array\{frame, foreground\(\)\}, streams\.instances\)/);
    assert.match(text, /const auto instances = base \+ \(upscaleForeground \? 2 : 1\) \* sizeof\(frame\);/);
    // Its picture is the sharp result, or the history that the resolve has written.
    assert.match(text, /states\.post->foreground\([^;]+lends\(fsr \? sizeof\(frame\) : 0, &feedback\), \{\.view = resolved\[0\]\}/);
    const start = text.indexOf('passes::scene::foreground(sceneView,'), end = text.indexOf('const auto drawDrops', start);
    assert.ok(start >= 0 && end > start, 'the foreground pass must be present before drops');
    const composite = text.slice(start, end);
    assert.match(composite, /^passes::scene::foreground\(sceneView, thin, opaqueStats, strips\);[\s\S]*states\.post->foreground\(/);
    const steps = readFileSync(new URL('../passes/front-steps.hpp', import.meta.url), 'utf8');
    assert.match(steps, /rhi::Look::thin, parts, list, strips\);\s*view\.close\(\);/, 'the scene must finish the foreground before it is laid over the picture');
    assert.match(text, /opening\.place == capture\)[^;]*;\s*else[^\n]*\s*made\.constants = fsr \? base \+ sizeof\(frame\) : base, made\.size = \{viewWidth, viewHeight\};/, 'with an upscaler the draws must read the private foreground block');
}

test('native marked foreground is drawn once at output size with private coverage and sharp bindings', () => {
    foreground(record);
    assert.throws(() => foreground(record.replace(
        'packet.temporal.scale != TemporalScale::off, fsr)', 'packet.temporal.scale != TemporalScale::off, false)')));
    assert.throws(() => foreground(record.replace(
        'mr::solids(thin, thinOverlay,', 'mr::solids(thin, false,')));
    assert.throws(() => foreground(record.replace(
        '(upscaleForeground ? 2 : 1) * sizeof(frame)', 'sizeof(frame)')));
    assert.throws(() => foreground(record.replace(
        'made.constants = fsr ? base + sizeof(frame) : base', 'made.constants = base')));
});

test('native foreground bindings prepare before recording and keep depth-dependent fallbacks on stock', () => {
    assert.match(policy, /stock = temporal::stockOnly\(input\);/);
    assert.match(temporal, /const bool only = input\.spatialNeedsDepth \|\|/);
    assert.match(prepare, /\.restores = p\.profile\.temporalScale != TemporalScale::off/);
    assert.match(policy, /const bool detail = off \? offer\.restores && input\.temporalSampling && \(!live\.pictures \|\| gone \|\| live\.unmade\) &&[^:;]*(?:::[^:;]*)*: upscaling::canRestoreTemporal\(input\);/);
    assert.match(prepare, /case Status::State::failed: return \{Answer::State::refused, status.reason, status.detail\};/);
    // The tables come with the programs, one for each frame in flight.
    assert.match(body(shared, 'void create('), /tables\.create\(gpu, count, unsigned\(steps\.size\(\)\) \* histories \* \(linear \? 2 : 1\),/);
    assert.ok(!body(shared, 'void draw(').includes('.create('), 'recording cannot allocate foreground descriptors');
    assert.doesNotMatch(pipeline + record, /upscaleUnsupported|lateStock/,
        'supported blended, outlined and debug draws cannot override the prepared choice');
});

function borrowedInputs(text, drawing, focusPass) {
    const publish = drawing.replace(/\/\/[^\n]*/g, '');
    assert.match(publish, /slot\.serial = context\.submit\(list\);\s*submittedScene\(\);\s*passes::deform::submitted\(posing, offscreen != nullptr, skin, poseOwner\);\s*if \(occlusion\.ready\(\)\)\s*occlusion\.submitted\(outputSlot, occluder\);/);
    assert.match(text, /void releaseUpscaleInputs\(\) \{[^}]*p\.unbindResolve\(slot\);\s*if \(p.focus.ready\(\)\)\s*p.focus.forget\(slot\);\s*p.outlines.forget\(slot\);\s*p.debugShapes.forget\(slot\);\s*if \(p.mapping.ready\(\)\)\s*p.mapping.unbind\(slot\);\s*p.falling.unbind\(slot\);/);
    const releases = [...text.matchAll(/view.part->release\(\);/g)];
    assert.equal(releases.length, 2);
    for (const release of releases)
        assert.match(text.slice(0, release.index), /releaseUpscaleInputs\(\);\s*if \(view.part\)[^;]*(?:\{[^}]*)?$/);
    assert.match(text, /releaseUpscaleInputs\(\);\s*view.part->prepareSpatial\(/);
    // Every frame in flight has its own tables, so a pass can let go of a history that submitted work still reads.
    assert.match(focusPass, /void forget\(unsigned slot\) \{\s*if \(auto& view = views\.at\(slot\)\)[\s\S]*?step\.usesFeedback\(\) && turn < histories[\s\S]*?view->tables\[step\.index\]\.release\(turn\);/);
    assert.match(focusPass, /rhi::LiveTables<Gpu>/);
}

test('native borrowed finish inputs release with the provider and retire descriptors at their own last use', () => {
    borrowedInputs(prepare, record, focus);
    assert.throws(() => borrowedInputs(prepare, record.replace('slot.serial = context.submit(list);', 'context.submit(list);'), focus));
    assert.throws(() => borrowedInputs(prepare.replace('p.unbindResolve(slot);', ''), record, focus));
    // Both kinds of camera let go of what the bridge owns.
    assert.match(body(source, 'void unbindResolve('), /for \(const auto\* set : \{&primary, alternate\.get\(\)\}\)\s*if \(set && set->states\.post\)\s*set->states\.post->release\(slot\);/);
    for (const letsGo of ['focus.forget', 'outlines.forget', 'debugShapes.forget', 'mapping.unbind', 'falling.unbind'])
        assert.throws(() => borrowedInputs(prepare.replace(`p.${letsGo}(slot);`, ''), record, focus));
    assert.throws(() => borrowedInputs(prepare, record.replaceAll('submittedScene();', ''), focus));
    assert.throws(() => borrowedInputs(prepare, record.replaceAll('occlusion.submitted(outputSlot, occluder);', ''), focus));
});

test('native linear finishing borrows the previous GPU exposure without a new state buffer', () => {
    assert.match(part, /case Resource::exposure: return at\.lent\(one, exposure, use\);/);
    assert.match(steps, /default: return \{from, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON\};/);
    assert.match(part, /if \(linear && exposure == Source\{\}\)\s*throw/);
    assert.match(record, /if \(delivery\.linear\) \{\s*EffectContext::Recorder recorder\(list, \*effectContext\);\s*mapping\.open\(recorder, outputSlot\);\s*exposure = mapping\.state\(\*effectContext, outputSlot\);/);
    assert.match(record, /upPart->encode\([^;]+linear, exposure\);/);
    assert.match(record, /upPart->spatial\([^;]+linear, exposure\);/);
    assert.match(body(display, 'Source state(const Gpu& gpu, unsigned slot) const'),
        /return gpu\.part\(gpu\.source\(states\), std::uint64_t\(slot\) \* stateBytes, readingBytes\);/);
    // The only buffer of a view holds the constants of the cloud comparison.
    assert.doesNotMatch(bridge + steps + part, /(?:tryBuffer|buffer)\(\w+/);
    const view = readFileSync(new URL('../passes/upscale.hpp', import.meta.url), 'utf8');
    assert.deepEqual(view.match(/gpu\.(?:buffer|block|request)\([^;]*label = "[^"]+"/g)?.map(call => call.match(/"([^"]+)"/)[1]), ['Upscale cloud constants']);
});

function finishBeforeDrops(text, drawing, shared = part) {
    const encode = body(text, 'Ticket encode(');
    assert.match(encode, /view\.encode\(list, frame, constants, \{\.view = target\}, linear, exposure\)/);
    const whole = shared.slice(shared.indexOf('// With what the view shows.'));
    assert.match(whole, /const auto ticket = encode\(to, frame, camera\);\s*try \{\s*around\.finish\(to, frame, into, linear, exposure\);/,
        'native encode must finish immediately after FSR');
    assert.doesNotMatch(encode + body(whole, 'std::uint64_t encode('), /CopyResource|tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared|\.create\s*\(/);
    const encodeAt = drawing.indexOf('unsent.upscaleTicket = upPart->encode(');
    const resolveAt = drawing.indexOf('states.post->record(');
    const dropsAt = drawing.search(/falling\.drops\(\*effectContext, recorder, outputSlot, historyWrite, airPlan\.work\.drops, loans, \{\{&feedback\}, READ, READABLE\},\s*\{\.view = linearTarget\},/);
    assert.ok(encodeAt > 0 && resolveAt > encodeAt && dropsAt > resolveAt && dropsAt < drawing.indexOf('focus.record(') && dropsAt < drawing.indexOf('mapping.record('),
        'FSR finish must be encoded before drops on linearTarget, matching temporal resolve');
    assert.doesNotMatch(drawing, /upPart->finish\(/, 'finish must stay inside encode, not run after drops');
}

test('native FSR encodes finish before drops on linearTarget, matching temporal resolve', () => {
    finishBeforeDrops(bridge, record);
    assert.throws(() => finishBeforeDrops(bridge.replace('linear, exposure)};', 'false, exposure)};'), record));
    assert.throws(() => finishBeforeDrops(bridge, record, part.replace(
        'around.finish(to, frame, into, linear, exposure);', '')), /immediately after FSR/);
    assert.throws(() => finishBeforeDrops(bridge, record.replace(
        /(falling\.drops\(\*effectContext, recorder, outputSlot, historyWrite, airPlan\.work\.drops, loans, \{\{&feedback\}, READ, READABLE\},\s*)\{\.view = linearTarget\}/, '$1{.view = rtv(HDR)}')));
});
