// Native source contracts. Windows compilation and debug-layer execution
// must separately verify these command lists and their compiled shaders.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8');
const transport = read('./transport.cpp'), bridge = read('./upscale-part.cpp');
const reflect = read('../passes/reflection-trace.hpp'), glass = read('../passes/scene-copy.hpp'), effects = read('./effects.hpp');
const clean = (text) => text.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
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
const record = body(transport, 'bool record(const Packet&');
const prepare = body(transport, 'upscaling::Choice Pipeline::prepareUpscale(');

function generations(text) {
    const binding = body(text, 'if (p.profile.screenReflections && view.reflectionHistory != view.part->result())');
    const fence = binding.indexOf('!p.context.finished(p.viewFence(slot))');
    const views = binding.indexOf('p.reflectionView(slot).trace.release()');
    assert.ok(fence >= 0 && fence < views, 'shared reflection descriptors wait for all flights');
    assert.match(binding.slice(fence, views), /Status::State::preparing/);
    assert.match(binding, /view.reflectionHistory = view.part->result\(\)/);
    assert.match(body(text, 'void releaseUpscaleInputs()'), /view.reflectionHistory = nullptr/);
    assert.match(text, /view.inputReflection.Get\(\) != reflection.Get\(\)/);
    assert.match(text, /Part::Inputs\{color, motion, depth, reflection\}/);
}

test('sharp reflection descriptors are rebound once per generation after the last reader', () => {
    generations(prepare);
    // The tables that hold the old picture go, and its source with them.
    assert.match(body(reflect, 'void release()'), /unbind\(\);\s*past.source = \{\};/);
    assert.match(body(reflect, 'void unbind()'), /starts.release\(0\), blends.release\(0\), traces.release\(0\);/);
    assert.match(body(transport, 'UpscaleHost::Answer restoreStock('), /reflectionView\(slot\).trace.release\(\)/);
    const stock = body(transport, 'bool releaseStock(');
    const done = stock.indexOf('!context.finished(viewFence(slot))'), let_go = stock.indexOf('unbindPictures(slot);');
    assert.match(body(transport, 'void unbindPictures('), /reflectionView\(slot\)\.trace\.unbind\(\)/);
    assert.ok(done >= 0 && done < let_go && let_go < stock.indexOf('stockImage(slot, 0).Reset()'), 'a trace lets go of the ordinary pair before that goes');
    assert.throws(() => generations(prepare.replace('!p.context.finished(p.viewFence(slot))', 'false')));
    assert.throws(() => generations(prepare.replace('view.reflectionHistory = nullptr;', '')));
});

function historyLifetime(text) {
    const compute = text.indexOf('constexpr auto compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;');
    // Lent as it rests. The ordinary pair rests for pixel programs, and give() returns it to them.
    const previous = text.search(/fsr \? EffectContext::Lent\{\{upPart->result\(\)\}, compute, compute\} : lent\(surface\(\*raster, HISTORY0 \+ 1 - historyWrite, offscreen\)\)/);
    assert.match(text, /lent = \[\]\(const Resource& image\) \{ return EffectContext::Lent\{\{image\}, READ, READ \| compute\}; \}/);
    const trace = text.indexOf('reflect.record(');
    const scratch = text.indexOf('const bool sharpMotion = copies.first && fsr && reflecting && lobeProgram >= 0');
    const encode = text.indexOf('unsent.upscaleTicket = upPart->encode(');
    assert.ok(compute >= 0 && compute < previous && previous < trace && trace < scratch && scratch < encode,
              'previous sharp history is consumed before glass scratch and current FSR output');
    const transmission = body(text, 'const auto copyScene =');
    assert.match(transmission, /if \(sharpMotion && version == tx::Version::opaque\)\s*transition\(list, \*upPart->result\(\), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, READ\)/);
    assert.match(transmission, /travel = reflecting && lobeProgram >= 0\s+\? \(fsr \? upPart->result\(\) : surface/);
    assert.match(transmission, /fsr \? upPart->resultView\(\) : rtv\(HISTORY0 \+ historyWrite\)/);
    assert.match(transmission, /lent.travel = \{\{travel\}, READ, DRAWN\}/);
    const layers = text.slice(text.indexOf('.layers(mixed,'), encode);
    assert.match(layers, /if \(sharpMotion\)\s*transition\(list, \*upPart->result\(\), READ, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE\)/);
}

test('reflection trace and temporary opaque motion close the sharp image state brackets', () => {
    historyLifetime(record);
    const trace = body(reflect, 'void record(');
    const borrowed = trace.indexOf('recorder.borrow(loans)'), returned = trace.indexOf('recorder.give(loans)');
    assert.match(trace, /list\{&in.surface, &in.position, &in.before\}/);
    assert.ok(borrowed >= 0 && borrowed < trace.indexOf('recorder.dispatch(') && trace.lastIndexOf('recorder.dispatch(') < returned,
              'every dispatch of a trace reads its pictures while they are lent');
    const copy = body(glass, 'void record(');
    const lent = copy.indexOf('recorder.borrow(loans)'), back = copy.indexOf('recorder.give(loans)');
    assert.match(copy, /images\{&lent.colour, &lent.motion, lent.travel \? &\*lent.travel : nullptr\}/);
    assert.ok(lent >= 0 && lent < copy.indexOf('lent.beside') && copy.lastIndexOf('lent.beside') < back, 'motion is copied while it is lent');
    assert.match(body(effects, 'void borrow('), /move\(\*lent->source.resource.Get\(\), lent->rest, lent->use\)/);
    assert.match(body(effects, 'void give(std::span'), /move\(\*lent->source.resource.Get\(\), lent->use, lent->rest\)/);
    assert.throws(() => historyLifetime(record.replace('lent.travel = {{travel}, READ, DRAWN}', 'lent.travel = {{travel}, READ, READ}')));
    assert.throws(() => historyLifetime(record.replace('{{upPart->result()}, compute, compute}', '{{upPart->result()}, READ, compute}')));
    assert.throws(() => historyLifetime(record.replace('sharpMotion && version == tx::Version::opaque', 'sharpMotion')));
    assert.throws(() => historyLifetime(record.replace('fsr ? upPart->resultView() : rtv(HISTORY0 + historyWrite)', 'rtv(HISTORY0 + historyWrite)')));
});

const state = (name) => ({compute: 'NON_PIXEL_SHADER_RESOURCE', pixel: 'PIXEL_SHADER_RESOURCE', writable: 'UNORDERED_ACCESS'}[name] ?? name.replace('D3D12_RESOURCE_STATE_', ''));
function closedStates(source, initial) {
    const current = {...initial};
    for (const [, resource, before, after] of source.matchAll(/transition\(list, \*((?:inputs\.|images->)\w+)\.Get\(\), (\w+), (\w+)\)/g)) {
        assert.equal(current[resource], state(before), `${resource} before transition`);
        current[resource] = state(after);
    }
    assert.deepEqual(current, initial);
}

test('reflection masks reuse the composite snapshot and restore native states', () => {
    const initial = {'inputs.reflection': 'PIXEL_SHADER_RESOURCE', 'inputs.motion': 'RENDER_TARGET', 'images->snapshot': 'NON_PIXEL_SHADER_RESOURCE'};
    for (const name of ['void reflectionMask(', 'void reflectionSnapshot(']) {
        const method = body(bridge, name);
        closedStates(method, initial);
        assert.doesNotMatch(method, /\b(?:tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared)\s*\(|\.create\s*\(/);
    }
    const shared = body(bridge, 'Shared(Context&');
    assert.match(shared, /reflectionSnapshotProgram = build\(gpu, draw\)/);
    assert.match(shared, /D3D12_COLOR_WRITE_ENABLE_RED\s*\|\s*D3D12_COLOR_WRITE_ENABLE_GREEN\s*\|\s*D3D12_COLOR_WRITE_ENABLE_BLUE/);
    const make = body(bridge, 'void prepare(');
    assert.equal((make.match(/texture\(next->snapshot,/g) ?? []).length, 1);
    // Reflections own slots 10 to 15; the clouds of each flight follow them.
    assert.match(bridge, /CLOUD_BASE = 16,/);
    assert.match(make, /compositeSnapshot \? CLOUD_BASE \+ FRAME_COUNT \* CLOUD_SLOTS : 6/);
    assert.match(make, /texture\(next->snapshot, render, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS \| D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET/);
    for (const [image, slot] of [['inputs.reflection', 10], ['inputs.motion', 11], ['next->snapshot', 12],
                                 ['inputs.reflection', 13], ['inputs.motion', 14], ['inputs.reflection', 15]])
        assert.ok(make.includes(`srv(*context->gpu.Get(), ${image}, next->heap, ${slot})`), `missing slot ${slot}`);
    assert.match(make, /CreateRenderTargetView\(next->snapshot\.Get\(\), nullptr, next->rtvs\.cpu\(2\)\)/);
    assert.match(body(bridge, 'void reflectionMask('), /maskDraw\(list, shared->reflectionMaskProgram\.Get\(\), 10, frame/);
    assert.match(body(bridge, 'void reflectionSnapshot('), /maskDraw\(list, shared->reflectionSnapshotProgram\.Get\(\), 13, frame,[^;]+true\)/);
    assert.match(record, /maskPlan.emplace\(passes::bridge::masks\(fsr, needColour, cloudy, smoke.any\(\), reflecting,/);
    const masks = read('../passes/upscale-bridge.hpp');
    assert.match(masks, /snapshot\(reconstruct && \(compare \|\| save\)\)/);
    assert.match(masks, /!biasHint && \(copies \|\| cloudy \|\| smoke\), !biasHint && reflecting/);
    assert.throws(() => closedStates(body(bridge, 'void reflectionSnapshot(').replace('D3D12_RESOURCE_STATE_RENDER_TARGET, compute', 'writable, compute'), initial));
});

test('cold, cut and renderer-reset frames cannot sample the previous reflection snapshot', () => {
    assert.match(record, /reflectionCut = passes::reflection::cut\(packet.effectCut, fsr, packet.view.reset\)/);
    const plan = read('../passes/reflection.hpp');
    assert.match(plan, /return effectCut \|\| [^;]*\(fsr && \([^;]*reset\)\)/);
    assert.match(plan, /attempt.usable = attempt.active && previous.source.usable\(cut, output\)/);
    assert.match(plan, /attempt.index = cut \? 0u : previous.frame/);
    assert.match(plan, /reflectionConstants\(previous.source, usable,/);
    assert.match(record, /reflectionHistoryValid = trace.usable/);
    assert.match(record, /mirrorConstants\(frame, packet.mirror, kept.trace.past.source, reflectionCut\)/);
    assert.match(record, /maskPlan->begin\(reflectionHistoryValid, opened && pictured,\s*\[&\] \{ upPart->reflectionMask\(list, base\)/);
    const mask = record.indexOf('upPart->reflectionMask('), opaque = record.indexOf('solids.end()');
    const snapshot = record.indexOf('upPart->snapshot('), compare = record.indexOf('upPart->composite(');
    const store = record.indexOf('upPart->reflectionSnapshot('), encode = record.indexOf('upPart->encode(');
    assert.ok(opaque < mask && mask < snapshot && snapshot < compare && compare < store && store < encode);
    assert.match(record, /maskPlan->finish\([^;]*upPart->composite\(list, base\); \},\s*\[&\] \{ upPart->reflectionSnapshot\(list, base\)/);
    const submit = record.indexOf('context.submit(list)');
    assert.ok(submit > encode && submit < record.indexOf('reflect.submitted(reflectionView(outputSlot).trace, trace)'));
    assert.match(body(reflect, 'static void submitted('), /attempt.submitted\(view.past\)/);
});

test('sharp glass aliases survive scene-table replacement and keep ordinary histories on fallback', () => {
    const views = body(transport, 'void postViews(');
    assert.match(views, /if \(!surface\(set, HISTORY0, offscreen\)\)/);
    assert.match(views, /view.inputColor.Get\(\) == surface\(set, HDR, offscreen\).Get\(\)/);
    assert.match(views, /sharp = view.part->result\(\)/);
    assert.match(views, /slot == 2 && sharp \? sharp : surface\(set, fields\[slot\], offscreen\).Get\(\)/);
    const make = body(bridge, 'void prepare(');
    assert.equal((make.match(/texture\(next->result,/g) ?? []).length, 1);
    assert.match(make, /texture\(next->result, output, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS \| D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET/);
    assert.match(make, /CreateRenderTargetView\(next->result.Get\(\), nullptr, next->rtvs.cpu\(1\)\)/);
});

test('sharp RGB keeps pre-exposure and only previous-history tracing removes its recorded gain', () => {
    const compose = read('../shaders/upscaling/upscale-bridge.slang');
    const trace = read('../shaders/reflections.slang');
    const callbacks = read('../shaders/upscaling/fsr31-callbacks.slang');
    assert.match(compose, /color.rgb\/=frame.reserved\[1\].w/);
    assert.doesNotMatch(compose, /color.rgb\/=frame.reserved\[1\].x/);
    assert.match(read('../passes/temporal.hpp'), /c.deltaPreExposure = current.gain \/ previous.gain/);
    assert.match(record, /currentSample = passes::temporal::Sample::from\([^;]*frame.reserved\[1\].x\)/);
    assert.match(record, /passes::reflection::prepare\(reflectionView\(outputSlot\).trace.past, detail::reflectionStrength\(effects\),\s*packet.camera, frame.reserved\[1\].x/);
    assert.match(read('../passes/reflection.hpp'), /attempt.next.source.store\(camera, gain, output, !attempt.active, mirror\)/);
    assert.match(read('../reflections.hpp'), /source.gain > 0 \? 1 \/ source.gain : 0/);
    assert.match(trace, /sum.rgb\/sum.a\*reflection.eye.w/);
    assert.match(callbacks, /outResult.Store\(p,float4\(color,axialDepth\)\)/);
    const mirror = body(read('../transport.hpp'), 'inline void mirrorTrace(');
    assert.match(mirror, /frame\.reserved\[1\]\.x \* frame\.reserved\[1\]\.w/);
    assert.match(mirror, /\(frame\.finishBloom\.w >= 4 \|\| frame\.spare\[0\]\.y > 0\) && c\.currentForward\.w > 0/);
    assert.match(transport, /temporalMirror = mirrors && \(quality\.temporalScale != TemporalScale::off \|\| \(quality\.photometric && quality\.upscale\.has_value\(\)\)\)/);
});
