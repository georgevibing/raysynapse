// SPDX-License-Identifier: MIT
// Test-only adapter. Published engine targets and their shaders stay unchanged.
import { cpSync, existsSync, lstatSync, readFileSync, writeFileSync } from 'node:fs';
import { basename, join, relative, resolve } from 'node:path';

const [engine, root] = process.argv.slice(2, 4).map(p => resolve(p));
const mode = process.argv[4] ?? 'opaque';
const foreground = process.argv[5] === 'ON';
if (foreground && mode === 'opaque') throw Error('A separate layer requires thin geometry');
if (!['opaque', 'colour', 'identity'].includes(mode)) throw Error('Unknown temporal observation ' + mode);
if (!engine || !root || basename(root) !== 'record-inputs' || !relative(engine, root).startsWith('..'))
  throw Error('Expected separate engine and build/record-inputs directories');
const copy = join(root, 'engine');
if ([root, copy].some(p => existsSync(p) && lstatSync(p).isSymbolicLink()))
  throw Error('Choose an unlinked input build directory');
const read = file => readFileSync(file, 'utf8').replaceAll('\r\n', '\n');
const write = (file, s) => {
  if (!existsSync(file) || read(file) !== s) writeFileSync(file, s);
};
const changes = new Map();
function replace(name, before, after) {
  const path = join('device', name);
  const s = changes.get(path) ?? read(join(engine, path));
  if (s.indexOf(before) < 0 || s.indexOf(before) !== s.lastIndexOf(before))
    throw Error('Update the temporal fixture for ' + name + '. Expected one ' + before);
  changes.set(path, s.replace(before, () => after));
}

// Unit opaque alpha is redundant on this chart. Use exact small integers for
// the draw index and restore unit alpha in the saved RGBA16F words. No surface
// mode or blended draw can share this temporary channel.
if (mode === 'opaque') {
  const last = '    o.hdr=float4(min(light,65000),s.base.a);';
  replace('shaders/transport.slang', last, last + '\n    o.hdr.a=float(i.id+1u);');
} else if (mode === 'identity') {
  // Coverage is already in source alpha in the independent colour run.
  // Keep depth, geometry and motion identical here, writing the nearest draw.
  replace('d3d12/transport.cpp', 'support.BlendState.RenderTarget[0].BlendEnable = TRUE;',
    'support.BlendState.RenderTarget[0].BlendEnable = FALSE;');
  replace('webgpu/scene-pass.cpp', 'if ((transparent || program.thin) && i == 0)', 'if (transparent && i == 0)');
  const tail = '        o.hdr.a=f16tof32(1024u+key%30720u);\n    }\n#endif\n    return o;';
  replace('shaders/transport.slang', tail, tail.replace('    return o;', '    o.hdr.a=float(i.id+1u);\n    return o;'));
}
const entry = 'Resolved psResolve(float4 position:SV_Position) {';
const observer = (mode === 'colour' ? '#define RECORD_COLOUR 1\n' : '') + read(join(import.meta.dirname, 'observe.slang'));
replace('shaders/resolve.slang', entry, observer + '\n' + entry + '\n    recordInputs(int2(position.xy));');
// Two disjoint ranges in one storage binding. Both carry the same header
// layout and raw sample planes. Align the foreground range to 256 bytes.
const stride = Math.ceil((320 * 180 * 4 * 20 + 32) / 256) * 256;
const allocation = foreground ? 2 * stride + 'u' : 'kit_record::capacity';
if (foreground) {
  const layer = 'float4 psThin(float4 position:SV_Position):SV_Target {';
  const code = observer.replaceAll('sceneColor.', 'foreground.').replaceAll('motion.', 'velocity.')
    .replaceAll('recorded[', 'recorded[' + stride / 4 + 'u+');
  replace('shaders/thin.slang', layer,
    '#define RECORD_LAYER 1\n' + code + '\n' + layer + '\n    recordInputs(int2(position.xy));');
}
for (const api of ['d3d12', 'webgpu'])
  replace(api + '/transport.cpp', 'namespace engine::gpu {', '#include "observe.hpp"\nnamespace engine::gpu {');

const win = (a, b) => replace('d3d12/transport.cpp', a, b);
win('    UINT historyState = 0;', '    UINT recordState = 0;\n    UINT historyState = 0;');
const rootSignature = '        screen = signature(*ctx.gpu.Get(), chosen, std::span(samplers).first(samplerCount));';
win(rootSignature, '        recordState = UINT(chosen.size());\n' +
    '        chosen.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 3));\n' + rootSignature);
win('    d3d12::Context context;', '    d3d12::Context context;\n    d3d12::Resource observations, inputCopy' +
    (foreground ? ', layerCopy;' : ';'));
const pre = '        list.SetPipelineState(linear ? states.resolveLinear.Get() : states.resolve.Get());\n' +
            '        list.SetGraphicsRootConstantBufferView(0, resolveBase);';
win(pre, pre + `
        const auto probe = kit_record::prefix(packet, frame, linear ? mapping.settings(outputSlot) : detail::OutputFrame{}, viewWidth, viewHeight,
                                              raster->profile.sceneSamples, linear);
        if (!observations) {
            observations = context.buffer(${allocation}, D3D12_RESOURCE_STATE_COMMON,
                                          D3D12_HEAP_TYPE_DEFAULT, L"Temporal samples",
                                          D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            inputCopy = context.buffer(kit_record::capacity, D3D12_RESOURCE_STATE_COPY_DEST,
                                       D3D12_HEAP_TYPE_READBACK, L"Temporal sample copy");${foreground ? `
            layerCopy = context.buffer(kit_record::capacity, D3D12_RESOURCE_STATE_COPY_DEST,
                                       D3D12_HEAP_TYPE_READBACK, L"Foreground copy");` : ''}
        }
        transition(list, *observations.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list.SetGraphicsRootUnorderedAccessView(states.recordState, observations->GetGPUVirtualAddress());`);
const end = '        list.DrawInstanced(3, 1, 0, 0);\n        resolving.end();\n        if (states.historyState)';
win(end, `        list.DrawInstanced(3, 1, 0, 0);
        resolving.end();
        transition(list, *observations.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (probe.header.isChart())
            list.CopyBufferRegion(inputCopy.Get(), 0, observations.Get(), 0, probe.header.bytes());
        transition(list, *observations.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
        if (states.historyState)`);
if (foreground) {
  const dispatch = '            list.SetGraphicsRootDescriptorTable(1, active.gpu(raster->srv + POST_INPUTS + 3 * (1 - historyWrite)));\n' +
                   '            list.DrawInstanced(3, 1, 0, 0);';
  win(dispatch, `            transition(list, *observations.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            list.SetGraphicsRootUnorderedAccessView(states.recordState, observations->GetGPUVirtualAddress());
${dispatch}
            transition(list, *observations.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list.CopyBufferRegion(layerCopy.Get(), 0, observations.Get(), ${stride}u, probe.header.bytes());
            transition(list, *observations.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);`);
}
const submit = '            slot.serial = context.submit(list);\n            timed.sent(slot.serial);';
win(submit, `            slot.serial = context.submit(list);
            timed.sent(slot.serial);
            if (probe.header.isChart()) {
                context.wait(slot.serial);
                kit_record::read(*inputCopy.Get(), probe);${foreground ? `
                kit_record::read(*layerCopy.Get(), kit_record::layer(probe));` : ''}
            }`);

const web = (a, b) => replace('webgpu/transport.cpp', a, b);
web('    passes::weather::AirVolume<webgpu::EffectContext> air;', '    wgpu::Buffer observations;\n    passes::weather::AirVolume<webgpu::EffectContext> air;');
web('        camera.samples = quality.sceneSamples;',
    '        camera.samples = quality.sceneSamples;\n' +
    '        observations = buffer(wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, ' + allocation + ');');
web('            if (reconstruction) {\n                auto next = storage(7, FRAGMENT);',
    `            auto captureInput = storage(8, FRAGMENT);
            captureInput.buffer.type = wgpu::BufferBindingType::Storage;
            if (reconstruction) {
                auto next = storage(7, FRAGMENT);`);
web('sampler(4), storage(6, FRAGMENT), next);', 'sampler(4), storage(6, FRAGMENT), next, captureInput);');
web('                                            sampler(4));\n            }',
    '                                            sampler(4), captureInput);\n            }');
web('bind(3, v.history[1 - i].view), bind(4, clamp), extra...);',
    'bind(3, v.history[1 - i].view), bind(4, clamp), bind(8, observations), extra...);');
web('        ScenePass::submit(encoder);\n        timed.sent();\n        field.read = fieldRead;',
    `        const auto probe = kit_record::prefix(packet, uniforms, linear ? mapping.settings(outputSlot) : detail::OutputFrame{}, viewWidth, viewHeight,
                                              camera.samples, linear);
        wgpu::Buffer inputCopy${foreground ? ', layerCopy' : ''};
        if (probe.header.isChart()) {
            const wgpu::BufferDescriptor desc{.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead,
                                              .size = probe.header.bytes()};
            inputCopy = gpu.CreateBuffer(&desc);${foreground ? `
            layerCopy = gpu.CreateBuffer(&desc);
            encoder.CopyBufferToBuffer(observations, ${stride}u, layerCopy, 0, probe.header.bytes());` : ''}
            encoder.CopyBufferToBuffer(observations, 0, inputCopy, 0, probe.header.bytes());
        }
        ScenePass::submit(encoder);
        timed.sent();
        if (inputCopy)
            kit_record::read(inputCopy, probe);${foreground ? `
        if (layerCopy)
            kit_record::read(layerCopy, kit_record::layer(probe));` : ''}
        field.read = fieldRead;`);

cpSync(engine, copy, {
  recursive: true,
  filter(path) {
    const sub = relative(engine, path);
    if (changes.has(sub)) return false;
    const target = join(copy, sub);
    return !existsSync(target) || !lstatSync(path).isFile() || !readFileSync(path).equals(readFileSync(target));
  },
});
for (const [path, content] of changes) write(join(copy, path), content);
