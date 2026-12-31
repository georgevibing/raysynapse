// Source contracts for the native finish integration. Windows compilation and
// GPU validation are required separately; these checks establish neither.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const source = readFileSync(new URL('./transport.cpp', import.meta.url), 'utf8');
const bridge = readFileSync(new URL('./upscale-part.cpp', import.meta.url), 'utf8');
const temporal = readFileSync(new URL('../passes/temporal.hpp', import.meta.url), 'utf8');
const policy = readFileSync(new URL('../upscaling/policy.cpp', import.meta.url), 'utf8');
const pipeline = ['../pipeline.hpp', '../view.cpp'].map(name => readFileSync(new URL(name, import.meta.url), 'utf8')).join('\n');
const focus = readFileSync(new URL('../passes/focus.hpp', import.meta.url), 'utf8');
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
    const readable = text.indexOf('transition(list, feedback, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, READ);');
    const restored = text.indexOf('transition(list, feedback, READ, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);');
    assert.ok(encoded >= 0 && encoded < readable && readable < restored, 'sharp result must enter and leave pixel-read state');
    for (const consumer of ['falling.drops(', 'focus.record(', 'outlines.record(', 'debugShapes.draw(']) {
        const at = text.indexOf(consumer);
        assert.ok(readable < at && at < restored, `${consumer} must be inside the sharp depth state bracket`);
    }
    assert.ok(text.indexOf('mapping.record(') < text.indexOf('outlines.record('), 'outlines must follow output mapping');
    assert.ok(text.indexOf('debugShapes.draw(') < text.indexOf('overlay->pass.draw('), 'HUD must follow debug drawing');
}

test('native finish consumers read the sharp physical depth with balanced resource states', () => {
    assert.match(bridge, /finish\(list, images->heap[^;]+;\s*transition\(list, \*images->result.Get\(\), pixel, compute\);/);
    depthConsumers(record);
    assert.throws(() => depthConsumers(record.replace(
        'transition(list, feedback, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, READ);', '')));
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
    assert.match(text, /upscaleForeground \? slot.begin\(context, std::array\{frame, post\(\), foreground\(\)\}, streams\.instances\)/);
    assert.match(text, /const auto instances = upscaleForeground \? base \+ 3 \* sizeof\(frame\) : resolveBase \+ sizeof\(frame\)/);
    assert.match(text, /SetGraphicsRootConstantBufferView\(FRAME, base \+ 2 \* sizeof\(frame\)\)/);
    assert.match(text, /SetGraphicsRootDescriptorTable\(1, upscale->foreground->table.gpu\(0\)\)/);
    const start = text.indexOf('"Thin foreground"'), end = text.indexOf('const auto drawDrops', start);
    assert.ok(start >= 0 && end > start, 'the foreground pass must be present before drops');
    const composite = text.slice(start, end);
    assert.match(composite, /DrawInstanced\(3, 1, 0, 0\);\s*if \(fsr\) \{\s*foregroundDrawn = true;\s*list.SetDescriptorHeaps\(1, heaps\);/);
    assert.ok(!text.includes('SetGraphicsRootShaderResourceView(INSTANCES, resolveBase + sizeof(frame))'), 'all rebinding must respect the private foreground block');
}

test('native marked foreground is drawn once at output size with private coverage and sharp bindings', () => {
    foreground(record);
    assert.throws(() => foreground(record.replace(
        'packet.temporal.scale != TemporalScale::off, fsr)', 'packet.temporal.scale != TemporalScale::off, false)')));
    assert.throws(() => foreground(record.replace(
        'mr::solids(thin, thinOverlay,', 'mr::solids(thin, false,')));
    assert.throws(() => foreground(record.replace(
        'upscaleForeground ? base + 3 * sizeof(frame)', 'upscaleForeground ? base + 2 * sizeof(frame)')));
});

test('native foreground bindings prepare before recording and keep depth-dependent fallbacks on stock', () => {
    assert.match(policy, /stock = temporal::stockOnly\(input\);/);
    assert.match(temporal, /const bool only = input\.spatialNeedsDepth \|\|/);
    assert.match(prepare, /\.restores = p\.profile\.temporalScale != TemporalScale::off/);
    assert.match(policy, /const bool detail = off \? offer\.restores && input\.temporalSampling && \(!live\.pictures \|\| gone \|\| live\.unmade\) &&[^:;]*(?:::[^:;]*)*: upscaling::canRestoreTemporal\(input\);/);
    assert.match(prepare, /view.foreground && !p.context.finished\(view.foreground->lastUse\)/);
    assert.match(prepare, /next->color = color; next->motion = motion; next->sharp = view.part->result\(\)/);
    for (const [image, slot] of [['color', 0], ['motion', 1], ['sharp', 2]])
        assert.ok(prepare.includes(`CreateShaderResourceView(next->${image}.Get(), nullptr, next->table.cpu(${slot}))`));
    assert.match(prepare, /UpscaleReason::memoryRefused;\s*status.detail = "The graphics card refused thin foreground input descriptors"/);
    assert.match(prepare, /case Status::State::failed: return \{Answer::State::refused, status.reason, status.detail\};/);
    assert.ok(!record.includes('foreground->table.create(') && !record.includes('next->table.create('), 'recording cannot allocate foreground descriptors');
    assert.doesNotMatch(pipeline + record, /upscaleUnsupported|lateStock/,
        'supported blended, outlined and debug draws cannot override the prepared choice');
});

function borrowedInputs(text, drawing, focusPass) {
    const publish = drawing.replace(/\/\/[^\n]*/g, '');
    assert.match(publish, /flightImports\.submitting\(\);\s*slot\.serial = context\.submit\(list\);\s*flightImports\.submitted\(slot\.serial\);\s*submittedScene\(\);\s*passes::deform::submitted\(posing, offscreen != nullptr, skin, poseOwner\);\s*if \(occlusion\.ready\(\)\)\s*occlusion\.submitted\(outputSlot, occluder\);\s*if \(foregroundDrawn\) upscale->foreground->lastUse = slot\.serial;/);
    assert.match(text, /view.foreground && !view.foreground->sharp && p.context.finished\(view.foreground->lastUse\)/);
    assert.ok(!/view.foreground[^;]+p.viewFence\(slot\)/.test(text), 'fallback submissions cannot advance the foreground retirement fence');
    assert.match(text, /view.foreground->color.Reset\(\); view.foreground->motion.Reset\(\); view.foreground->sharp.Reset\(\);/);
    assert.match(text, /void releaseUpscaleInputs\(\) \{[^}]*\}\s*if \(p.focus.ready\(\)\)\s*p.focus.forget\(slot\);\s*p.outlines.forget\(slot\);/);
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
    assert.throws(() => borrowedInputs(prepare, record.replace('flightImports.submitted(slot.serial);', ''), focus));
    assert.throws(() => borrowedInputs(prepare.replaceAll('view.foreground->lastUse', 'p.viewFence(slot)'), record, focus));
    for (const effect of ['focus', 'outlines'])
        assert.throws(() => borrowedInputs(prepare.replace(`p.${effect}.forget(slot);`, ''), record, focus));
    assert.throws(() => borrowedInputs(prepare, record.replaceAll('submittedScene();', ''), focus));
    assert.throws(() => borrowedInputs(prepare, record.replaceAll('occlusion.submitted(outputSlot, occluder);', ''), focus));
});

test('native linear finishing borrows the previous GPU exposure without a new state buffer', () => {
    assert.match(bridge, /table\(finishSources\), descriptor\(D3D12_ROOT_PARAMETER_TYPE_SRV, 4\)/);
    assert.match(body(bridge, 'void finish(List& list, const Descriptors&'),
        /if \(linear\)\s*list.SetGraphicsRootShaderResourceView\(3, exposure\);/);
    assert.match(record, /D3D12_GPU_VIRTUAL_ADDRESS gain = 0;[^\n]*\s*if \(delivery\.linear\) \{\s*EffectContext::Recorder recorder\(list, \*effectContext\);\s*mapping\.open\(recorder, outputSlot\);\s*const auto exposure = mapping\.state\(\*effectContext, outputSlot\);\s*gain = exposure\.resource->GetGPUVirtualAddress\(\) \+ exposure\.offset;/);
    assert.match(record, /upPart->encode\([^;]+linear, flightIndex, gain\);/);
    assert.match(record, /upPart->spatial\([^;]+linear, gain\);/);
    assert.match(body(display, 'Source state(const Gpu& gpu, unsigned slot) const'),
        /return gpu\.part\(gpu\.source\(states\), std::uint64_t\(slot\) \* stateBytes, readingBytes\);/);
    // The only buffer of a view holds the constants of the cloud comparison (shared with AMD).
    assert.equal(bridge.match(/[\w>-]+ = context->(?:tryBuffer|buffer)\(\w+/g), null);
    const cloudMask = readFileSync(new URL('./upscale/cloud-mask.hpp', import.meta.url), 'utf8');
    assert.deepEqual(cloudMask.match(/[\w>-]+ = context\.(?:tryBuffer|buffer)\(\w+/g), ['upload = context.tryBuffer(uploadBytes']);
});

function finishBeforeDrops(text, drawing) {
    const encode = body(text, 'Ticket encode(');
    assert.match(encode, /if \(linear && !exposure\)/);
    assert.ok(encode.indexOf('fsr->encode(') > 0 &&
        encode.indexOf('finish(list, images->heap, 3, images->render, images->output, true, frame, target, linear, exposure);') > encode.indexOf('fsr->encode('),
        'native encode must finish immediately after FSR');
    assert.doesNotMatch(encode, /CopyResource|tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared|\.create\s*\(/);
    const encodeAt = drawing.indexOf('unsent.upscaleTicket = upPart->encode(');
    const resolveAt = drawing.indexOf('TimedPass resolving(list, "Temporal resolve");');
    const dropsCall = 'falling.drops(context, list, rain, in, feedback, linearTarget, &slot);';
    const dropsAt = drawing.indexOf(dropsCall);
    assert.ok(encodeAt > 0 && resolveAt > encodeAt && dropsAt > resolveAt && dropsAt < drawing.indexOf('focus.record(') && dropsAt < drawing.indexOf('mapping.record('),
        'FSR finish must be encoded before drops on linearTarget, matching temporal resolve');
    assert.doesNotMatch(drawing, /upPart->finish\(/, 'finish must stay inside encode, not run after drops');
}

test('native FSR encodes finish before drops on linearTarget, matching temporal resolve', () => {
    finishBeforeDrops(bridge, record);
    assert.throws(() => finishBeforeDrops(bridge.replace(
        'finish(list, images->heap, 3, images->render, images->output, true, frame, target, linear, exposure);', ''), record));
    assert.throws(() => finishBeforeDrops(bridge, record.replace(
        'falling.drops(context, list, rain, in, feedback, linearTarget, &slot);',
        'falling.drops(context, list, rain, in, feedback, rtv(HDR), &slot);')));
});
