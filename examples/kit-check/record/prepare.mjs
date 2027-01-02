// SPDX-License-Identifier: MIT
// Test-only adapter. Published engine targets and their shaders stay unchanged.
import { cpSync, existsSync, lstatSync, readFileSync, writeFileSync } from 'node:fs';
import { basename, join, relative, resolve } from 'node:path';

const load = file => readFileSync(file, 'utf8').replaceAll('\r\n', '\n');

// The changed files of one mode by their path below the engine. Writes nothing. A missing file or insertion point is an error.
export function observe(engine, mode, foreground, read = load) {
  if (foreground && mode === 'opaque') throw Error('A separate layer requires thin geometry');
  if (!['opaque', 'colour', 'identity'].includes(mode)) throw Error('Unknown temporal observation ' + mode);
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
    replace('scene-programs.cpp', 'two({.blend = Blend::over}, {.blend = history ? Blend::bands : Blend::off});',
      'two({}, {.blend = history ? Blend::bands : Blend::off});');
    const tail = '        o.hdr.a=f16tof32(1024u+key%30720u);\n    }\n#endif\n    return o;';
    replace('shaders/transport.slang', tail, tail.replace('    return o;', '    o.hdr.a=float(i.id+1u);\n    return o;'));
  }
  const entry = 'Resolved psResolve(float4 position:SV_Position) {';
  const observer = (mode === 'colour' ? '#define RECORD_COLOUR 1\n' : '') + load(join(import.meta.dirname, 'observe.slang'));
  // A host's own resolve and a field share this file, but not the table of the stock pass.
  const stock = code => '#if !defined(CUSTOM_RESOLVE) && !defined(FIELD_PROGRAM)\n' + code + '\n#endif\n';
  replace('shaders/resolve.slang', entry, stock(observer) + entry + '\n' + stock('    recordInputs(int2(position.xy));').trimEnd());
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

  // The shared pass binds the samples like its other buffers. An adapter lends them and copies them out.
  const pass = (a, b) => replace('passes/resolve.hpp', a, b);
  pass('next, exposure, count };', 'next, exposure, recorded, count };');
  pass('.access = storageRead, .place = 4}, When::exposed}};', `.access = storageRead, .place = 4}, When::exposed},
    Read{Resource::recorded, {.number = 9, .access = storageWrite, .place = 3}}};`);
  pass('Source atmosphere{}, prior{}, exposure{};', 'Source atmosphere{}, prior{}, exposure{}, recorded{};');
  pass('next ? &next->source : nullptr, &in.exposure};', 'next ? &next->source : nullptr, &in.exposure, &in.recorded};');
  if (foreground)
    pass('foreground{frame, scene, motion, picture};', `foreground{frame, scene, motion, picture,
    Read{Resource::recorded, {.number = 9, .access = storageWrite, .place = 3}}};`);
  const step = (a, b) => replace('passes/picture-steps.hpp', a, b);
  step('Source atmosphere, prior;', 'Source atmosphere, prior, recorded;');
  step('.prior = on.prior, .exposure = exposure};', '.prior = on.prior, .exposure = exposure, .recorded = on.recorded};');
  for (const api of ['d3d12', 'webgpu'])
    replace(api + '/transport.cpp', 'namespace raysynapse::gpu {', '#include "observe.hpp"\nnamespace raysynapse::gpu {');

  const win = (a, b) => replace('d3d12/transport.cpp', a, b);
  win('struct Pipeline::Impl : d3d12::Card, passes::EffectSet<d3d12::EffectContext> {', 'struct Pipeline::Impl : d3d12::Card, passes::EffectSet<d3d12::EffectContext> {\n    d3d12::Resource observations, inputCopy' +
      (foreground ? ', layerCopy;' : ';'));
  // The samples rest in the common state. observe() goes ahead of a pass that writes them, and observed() copies them out.
  const resolving = '        const auto resolving = po::resolve(bool(field), effects.resolve.enabled);';
  win(resolving, resolving + `
        const auto probe = kit_record::prefix(packet, frame, delivery.linear ? mapping.settings(outputSlot) : detail::OutputFrame{},
                                              viewWidth, viewHeight, raster->profile.sceneSamples, delivery.linear);
        if (!observations) {
            observations = context.buffer(${allocation}, D3D12_RESOURCE_STATE_COMMON,
                                          D3D12_HEAP_TYPE_DEFAULT, L"Temporal samples",
                                          D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            inputCopy = context.buffer(kit_record::capacity, D3D12_RESOURCE_STATE_COPY_DEST,
                                       D3D12_HEAP_TYPE_READBACK, L"Temporal sample copy");${foreground ? `
            layerCopy = context.buffer(kit_record::capacity, D3D12_RESOURCE_STATE_COPY_DEST,
                                       D3D12_HEAP_TYPE_READBACK, L"Foreground copy");` : ''}
        }
        const auto observe = [&] { transition(list, *observations.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); };
        const auto observed = [&](const d3d12::Resource& copy, UINT64 from) {
            transition(list, *observations.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            if (probe.header.isChart())
                list.CopyBufferRegion(copy.Get(), 0, observations.Get(), from, probe.header.bytes());
            transition(list, *observations.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
        };`);
  const lent = '.prior = detail(1 - historyWrite),';
  win(lent, lent + ' .recorded = EffectContext::Source{observations},');
  // The shared step says when the resolve is about to draw the history, and when it has.
  const turned = '                    transition(list, linear ? *linearImage : feedback, draws ? rests : DRAWING, draws ? DRAWING : rests);';
  win(turned, turned + `
                    if (to == po::Turn::drawHistory)
                        observe();
                    else if (to == po::Turn::readHistory)
                        observed(inputCopy, 0);`);
  if (foreground) {
    // It draws the thin parts directly before the pass that lays them over the picture. No later pass writes samples.
    const drawn = '                    passes::scene::foreground(sceneView, thin, opaqueStats, strips);';
    win(drawn, drawn + '\n                    observe();');
    const rests = '        if (fsr)\n            transition(list, feedback, READ, READABLE);';
    win(rests, '        if (thinOverlay)\n            observed(layerCopy, ' + stride + 'u);\n' + rests);
  }
  const settled = '        if (reflect.ready() && profile.screenReflections)\n            reflect.submitted(reflectionView(outputSlot).trace, trace);';
  win(settled, `        if (states.post && probe.header.isChart()) {
            context.wait(slot.serial);
            kit_record::read(*inputCopy.Get(), probe);${foreground ? `
            kit_record::read(*layerCopy.Get(), kit_record::layer(probe));` : ''}
        }
${settled}`);

  const web = (a, b) => replace('webgpu/transport.cpp', a, b);
  web('struct Pipeline::Impl final : MapScene, passes::EffectSet<webgpu::EffectContext, webgpu::ClusterPass> {', 'struct Pipeline::Impl final : MapScene, passes::EffectSet<webgpu::EffectContext, webgpu::ClusterPass> {\n    wgpu::Buffer observations;');
  web('        camera.samples = quality.sceneSamples;',
      '        camera.samples = quality.sceneSamples;\n' +
      '        observations = buffer(wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, ' + allocation + ');');
  const lending = '.prior = detail(1 - images.write),';
  web(lending, lending + ' .recorded = EffectContext::Source{.buffer = observations},');
  const sealing = '        timed.seal(encoder);\n        cameraWork.seal(true);';
  web(sealing, `        const auto probe = kit_record::prefix(packet, uniforms, linear ? mapping.settings(outputSlot) : detail::OutputFrame{}, viewWidth, viewHeight,
                                              camera.samples, linear);
        wgpu::Buffer inputCopy${foreground ? ', layerCopy' : ''};
        if (resolvePlan == po::Resolve::stock && probe.header.isChart()) {
            const wgpu::BufferDescriptor desc{.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead,
                                              .size = probe.header.bytes()};
            inputCopy = gpu.CreateBuffer(&desc);${foreground ? `
            layerCopy = gpu.CreateBuffer(&desc);
            encoder.CopyBufferToBuffer(observations, ${stride}u, layerCopy, 0, probe.header.bytes());` : ''}
            encoder.CopyBufferToBuffer(observations, 0, inputCopy, 0, probe.header.bytes());
        }
${sealing}`);
  const sent = '        timed.sent();\n        if (effectContext)';
  web(sent, `        timed.sent();
        if (inputCopy)
            kit_record::read(inputCopy, probe);${foreground ? `
        if (layerCopy)
            kit_record::read(layerCopy, kit_record::layer(probe));` : ''}
        if (effectContext)`);
  return changes;
}

if (import.meta.main) {
  const [engine, root] = process.argv.slice(2, 4).map(p => resolve(p));
  if (!engine || !root || basename(root) !== 'record-inputs' || !relative(engine, root).startsWith('..'))
    throw Error('Expected separate engine and build/record-inputs directories');
  const copy = join(root, 'raysynapse');
  if ([root, copy].some(p => existsSync(p) && lstatSync(p).isSymbolicLink()))
    throw Error('Choose an unlinked input build directory');
  const changes = observe(engine, process.argv[4] ?? 'opaque', process.argv[5] === 'ON');
  cpSync(engine, copy, {
    recursive: true,
    filter(path) {
      const sub = relative(engine, path);
      if (changes.has(sub)) return false;
      const target = join(copy, sub);
      return !existsSync(target) || !lstatSync(path).isFile() || !readFileSync(path).equals(readFileSync(target));
    },
  });
  for (const [path, content] of changes) {
    const target = join(copy, path);
    if (!existsSync(target) || load(target) !== content) writeFileSync(target, content);
  }
}
