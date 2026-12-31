// Native source contracts. Windows compilation and debug-layer execution
// must separately verify these command lists and their compiled shaders.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8');
const transport = read('./transport.cpp'), steps = read('./upscale/steps.hpp'), shared = read('../passes/upscale.hpp'), part = read('../passes/upscale-view.hpp');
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
const order = /constexpr std::array shared\{([^}]+)\}/.exec(read('../passes/frame-order.hpp'))[1].split(',').map(step => step.trim());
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
    assert.match(text, /scene = \{\{color\}, \{motion\}, d3d12::EffectContext::depth\(\*depth\.Get\(\)\), \{reflection\}, \{UINT\(made\.Width\), made\.Height\}\};/);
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
    // Lent as it rests. The ordinary pair rests for pixel programs, and give() returns it to them.
    const lend = body(text, 'const auto lend = [&](Loan image, bool written)');
    assert.match(lend, /constexpr auto compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;/);
    assert.match(lend, /return EffectContext::Lent\{\{surface\(\*raster, attachment, offscreen\)\}, rests, READABLE\};/);
    assert.match(lend, /return fsr \? EffectContext::Lent\{\{upPart->result\(\)\}, READABLE, READABLE\} : picture\(HISTORY0 \+ 1 - historyWrite, READ\);/);
    const step = body(read('../passes/capture-steps.hpp'), 'void reflections(');
    const previous = step.indexOf('view.lent(Image::history)'), trace = step.indexOf('pass.record(');
    const steps = text.indexOf('fo::record<fo::d3d12>(sceneView,'), encode = text.indexOf('unsent.upscaleTicket = upPart->encode(');
    assert.ok(previous >= 0 && previous < trace && order.indexOf('reflections') < order.indexOf('front') && steps >= 0 && steps < encode,
              'previous sharp history is consumed before glass scratch and current FSR output');
    const transmission = text.slice(text.indexOf('if (reflecting && lobeProgram >= 0)'), steps);
    assert.match(transmission, /travel = \{EffectContext::Lent\{\{fsr \? upPart->result\(\) : surface/);
    assert.match(transmission, /fsr \? upPart->resultView\(\) : rtv\(HISTORY0 \+ historyWrite\)/);
    // The glass draws read it where it rests, so only the copy itself changes its state.
    assert.match(transmission, /, fsr \? READABLE : READ, DRAWING\},/);
    assert.doesNotMatch(text.slice(0, encode), /transition\([^;]*upPart->result\(\)/);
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
    assert.throws(() => historyLifetime(record.replace('fsr ? READABLE : READ, DRAWING}', 'READ, DRAWING}')));
    assert.throws(() => historyLifetime(record.replace('{{upPart->result()}, READABLE, READABLE}', '{{upPart->result()}, compute, compute}')));
    assert.throws(() => historyLifetime(record.replace('if (!fo::record<', 'transition(list, *upPart->result(), READ, DRAWN); if (!fo::record<')));
    assert.throws(() => historyLifetime(record.replace('fsr ? upPart->resultView() : rtv(HISTORY0 + historyWrite)', 'rtv(HISTORY0 + historyWrite)')));
});

test('reflection masks reuse the composite snapshot and restore native states', () => {
    const lends = body(part, 'const auto lend = [&](Resource one');
    // The picture of the last frame rests for pixel programs, the kept one for both kinds.
    assert.match(lends, /case Resource::reflected: return at\.lent\(one, scene\.reflected, use\);/);
    assert.match(steps, /case reflected: return lent\(from, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, use\);/);
    assert.match(lends, /case Resource::before: return at\.lent\(own\(Picture::before\), use\);/);
    assert.match(body(steps, 'static Lent lent(const EffectContext::Source& source'), /return \{source, rest, \(rest & wanted\) == wanted \? rest : wanted\};/);
    for (const text of [lends, body(part, 'void reflections('), body(part, 'void remember(')])
        assert.doesNotMatch(text, /\b(?:tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared)\s*\(|\.create\s*\(/);
    // One image holds the reflected light of the last frame and then the scene, whose depth stays in alpha.
    const program = name => shared.match(new RegExp(`Step\\{Program::${name},[\\s\\S]*?rhi::Blend::\\w+\\}`))?.[0];
    assert.match(program('remember'), /Resource::before, rhi::Format::rgba16f, rhi::Blend::light/);
    assert.match(program('reflections'), /Resource::mask, rhi::Format::rg8, rhi::Blend::most/);
    assert.match(shared, /reflections\{frame, reflected, motion, before\}/);
    assert.match(shared, /snapshot\{frame, colour, motion, stores\(Resource::before, 3\)\}/);
    assert.match(effects, /if \(layer \|\| light\)\s*over\.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED\s*\|\s*D3D12_COLOR_WRITE_ENABLE_GREEN\s*\|\s*D3D12_COLOR_WRITE_ENABLE_BLUE/);
    assert.match(shared, /Image\{"Upscale composite snapshot", rhi::Format::rgba16f, false, true, true\}/);
    assert.match(record, /auto maskPlan = passes::bridge::masks\(fsr, needColour, opened && pictured && openSky\.marched\(\), smoke.any\(\), reflecting,/);
    const masks = read('../passes/upscale-bridge.hpp');
    assert.match(masks, /snapshot\(reconstruct && \(compare \|\| save\)\)/);
    assert.match(masks, /!biasHint && \(copies \|\| cloudy \|\| smoke\), !biasHint && reflecting/);
});

test('cold, cut and renderer-reset frames cannot sample the previous reflection snapshot', () => {
    const prepared = read('../passes/view-plan.hpp');
    assert.match(prepared, /view\.cut = reflection::cut\(packet\.effectCut, has\.state\.fsr, packet\.view\.reset, has\.last\);/);
    const plan = read('../passes/reflection.hpp');
    assert.match(plan, /return effectCut \|\| [^;]*\(fsr && \([^;]*reset\)\)/);
    assert.match(plan, /attempt.usable = attempt.active && previous.source.usable\(cut, output\)/);
    assert.match(plan, /attempt.index = cut \? 0u : previous.frame/);
    assert.match(plan, /reflectionConstants\(previous.source, usable,/);
    assert.match(record, /const auto& trace = prepared\.reflection;/);
    assert.match(record, /prepared\.mirrored\(packet\.mirror, kept->trace\.past\)/);
    assert.match(prepared, /return mirrorConstants\(frame, mirror, past\.source, cut\);/);
    assert.match(record, /maskPlan\.begin\(trace\.usable, opened && pictured,\s*\[&\] \{ upPart->steps\(\)\.reflections\(list, \{slot\.upload\}\)/);
    const mask = record.indexOf('upPart->steps().reflections(');
    const snapshot = record.indexOf('upPart->steps().snapshot('), compare = record.indexOf('upPart->steps().composite(');
    const store = record.indexOf('upPart->steps().remember('), encode = record.indexOf('upPart->encode(');
    assert.ok(order.indexOf('opaque') < order.indexOf('snapshot') && 0 <= mask && mask < snapshot && snapshot < compare && compare < store && store < encode);
    assert.match(record, /maskPlan\.finish\([^;]*upPart->steps\(\)\.composite\(list, \{slot\.upload\}\); \},\s*\[&\] \{ upPart->steps\(\)\.remember\(list, \{slot\.upload\}\)/);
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
    assert.match(shared, /Image\{"Upscale sharp result", rhi::Format::rgba16f, true, true, true\}/);
    assert.match(body(part, 'std::vector<rhi::ImageDesc> wanted('), /\.drawn = image\.drawn && !image\.stored,\s*\.either = image\.drawn && image\.stored/);
    assert.match(effects, /desc\.either \? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET \| D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS/);
    assert.match(body(steps, 'void made('), /if \(passes::upscale::images\[unsigned\(one\)\]\.drawn\)\s*gpu\.CreateRenderTargetView\(own\[one\]\.resource\.Get\(\), nullptr, targets\.cpu\(UINT\(one\)\)\);/);
});

test('sharp RGB keeps pre-exposure and only previous-history tracing removes its recorded gain', () => {
    const compose = read('../shaders/upscaling/upscale-bridge.slang');
    const trace = read('../shaders/reflections.slang');
    const callbacks = read('../shaders/upscaling/fsr31-callbacks.slang');
    assert.match(compose, /color.rgb\/=frame.reserved\[1\].w/);
    assert.doesNotMatch(compose, /color.rgb\/=frame.reserved\[1\].x/);
    assert.match(read('../passes/temporal.hpp'), /c.deltaPreExposure = current.gain \/ previous.gain/);
    assert.match(record, /currentSample = passes::temporal::Sample::from\([^;]*frame.reserved\[1\].x\)/);
    assert.match(record, /\? &reflectionView\(outputSlot\)\.trace\.past : nullptr;/);
    assert.match(read('../passes/view-plan.hpp'), /reflection::prepare\(\*before, reflection::strength\(effects\), packet\.camera, view\.frame\.reserved\[1\]\.x/);
    assert.match(read('../passes/reflection.hpp'), /attempt.next.source.store\(camera, gain, output, !attempt.active, mirror\)/);
    assert.match(read('../reflections.hpp'), /source.gain > 0 \? 1 \/ source.gain : 0/);
    assert.match(trace, /sum.rgb\/sum.a\*reflection.eye.w/);
    assert.match(callbacks, /outResult.Store\(p,float4\(color,axialDepth\)\)/);
    const mirror = body(read('../transport.hpp'), 'inline void mirrorTrace(');
    assert.match(mirror, /frame\.reserved\[1\]\.x \* frame\.reserved\[1\]\.w/);
    assert.match(mirror, /\(frame\.finishBloom\.w >= 4 \|\| frame\.spare\[0\]\.y > 0\) && c\.currentForward\.w > 0/);
    assert.match(transport, /temporalMirror = mirrors && plan\.history;/);
    assert.match(read('../effect-plan.cpp'), /history = q\.temporalScale != TemporalScale::off \|\| \(q\.photometric && q\.upscale\.has_value\(\)\);/);
});
