// SPDX-License-Identifier: MIT
// A source-only check. Compiled dependencies, installed files, shader reflection
// and actual device traces are separate checks. No build tree is required, and Git only for buildFiles.
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync, readdirSync, statSync } from 'node:fs';
import { posix, resolve } from 'node:path';
import { isDeepStrictEqual } from 'node:util';

const root = resolve(import.meta.dirname, '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replaceAll('\r\n', '\n');
export const exceptions = JSON.parse(read('tools/architecture-exceptions.json'));
// For each native file: its purpose, the shared code that owns its decisions, its tests and its review trigger.
export const groups = JSON.parse(read('tools/architecture-groups.json'));
const scanned = /\.(?:c|cc|cpp|cxx|h|hh|hpp|hxx|inl|inc|ipp|tpp|mm|def|ixx|cppm|[mc]?js|cmake)$|\/CMakeLists\.txt$/i;
const passive = /\.(?:slang|md|txt|html|in|py)$/i;

export function sources() {
  const files = new Map();
  for (const raw of readdirSync(resolve(root, 'raysynapse'), { recursive: true })) {
    const file = 'raysynapse/' + raw.replaceAll('\\', '/');
    if (scanned.test(file)) files.set(file, read(file));
    else if (!passive.test(file) && statSync(resolve(root, file)).isFile()) files.set(file, '');
  }
  return files;
}

const backends = ['d3d12', 'vulkan', 'webgpu'];
const layers = ['rhi', 'graph', 'passes'];
const owners = new Map([
  ['raysynapse/device/passes/effect-set.hpp', 'The set of shared effects'],
  ['raysynapse/device/passes/effect-plan.hpp', 'The set of shared effects'],
  ['raysynapse/device/passes/focus.hpp', 'Focus blur'],
  ['raysynapse/device/passes/outside.hpp', 'What an effect takes from a frame'],
  ['raysynapse/device/passes/submission.hpp', 'Frame submission'],
  ['raysynapse/device/passes/field.hpp', 'Persistent fields'],
  ['raysynapse/device/passes/field-simulation.hpp', 'Persistent fields'],
  ['raysynapse/device/passes/particles.hpp', 'Host particles'],
  ['raysynapse/device/passes/field-order.hpp', 'Persistent fields'],
  ['raysynapse/device/passes/field.cpp', 'Persistent fields'],
  ['raysynapse/device/passes/forward.hpp', 'Forward views'],
  ['raysynapse/device/passes/forward-draw.hpp', 'Forward views'],
  ['raysynapse/device/passes/forward-device.hpp', 'Forward views'],
  ['raysynapse/device/passes/forward-calls.hpp', 'Forward views'],
  ['raysynapse/device/passes/cull.hpp', 'Forward views'],
  ['raysynapse/device/passes/frame-order.hpp', 'Order of the steps of a view'],
  ['raysynapse/device/passes/mixed.hpp', 'Camera depth and composition'],
  ['raysynapse/device/passes/scene-data.hpp', 'Geometry streaming'],
  ['raysynapse/device/passes/scene-data.cpp', 'Geometry streaming'],
  ['raysynapse/device/passes/stream.hpp', 'Geometry streaming'],
  ['raysynapse/device/passes/stream.cpp', 'Geometry streaming'],
  ['raysynapse/device/passes/deform.hpp', 'Geometry streaming'],
  ['raysynapse/device/passes/baked-light.hpp', 'Geometry streaming'],
  ['raysynapse/device/passes/skinning.hpp', 'Geometry streaming'],
  ['raysynapse/device/passes/bend.hpp', 'Geometry streaming'],
  ['raysynapse/device/passes/maps.hpp', 'Terrain layers'],
  ['raysynapse/device/passes/terrain-layers.hpp', 'Terrain layers'],
  ['raysynapse/device/passes/pictures.hpp', 'Painted pictures'],
  ['raysynapse/device/passes/visibility.hpp', 'Visibility and occlusion'],
  ['raysynapse/device/passes/depth-pyramid.hpp', 'Visibility and occlusion'],
  ['raysynapse/device/passes/hidden-objects.hpp', 'Visibility and occlusion'],
  ['raysynapse/device/passes/cluster-walk.hpp', 'Cluster selection'],
  ['raysynapse/device/passes/cluster-pool.hpp', 'Cluster selection'],
  ['raysynapse/device/passes/clusters.hpp', 'Cluster selection'],
  ['raysynapse/device/passes/sky.hpp', 'Sky and atmosphere'],
  ['raysynapse/device/passes/sky-picture.hpp', 'Sky and atmosphere'],
  ['raysynapse/device/passes/volume.hpp', 'Volume simulation'],
  ['raysynapse/device/passes/smoke.hpp', 'Volume simulation'],
  ['raysynapse/device/passes/smoke-layer.hpp', 'Volume simulation'],
  ['raysynapse/device/passes/pages.hpp', 'Shadow pages'],
  ['raysynapse/device/passes/page-steps.hpp', 'Shadow pages'],
  ['raysynapse/device/passes/lighting.hpp', 'Diffuse lighting'],
  ['raysynapse/device/passes/diffuse-light.hpp', 'Diffuse lighting'],
  ['raysynapse/device/passes/light-buffer.hpp', 'Diffuse lighting'],
  ['raysynapse/device/passes/occlusion.hpp', 'Ambient occlusion'],
  ['raysynapse/device/passes/rays.hpp', 'Ray tracing'],
  ['raysynapse/device/passes/ray-trees.hpp', 'Ray tracing'],
  ['raysynapse/device/passes/material.hpp', 'Camera materials'],
  ['raysynapse/device/passes/reflection.hpp', 'Screen and planar reflections'],
  ['raysynapse/device/passes/reflection-trace.hpp', 'Screen and planar reflections'],
  ['raysynapse/device/passes/capture-steps.hpp', 'Screen and planar reflections'],
  ['raysynapse/device/passes/transparency.hpp', 'Transparency'],
  ['raysynapse/device/passes/scene-copy.hpp', 'Transparency'],
  ['raysynapse/device/passes/scatter.hpp', 'Skin light'],
  ['raysynapse/device/passes/reconstruction.hpp', 'Reconstruction'],
  ['raysynapse/device/passes/fsr31.hpp', 'Reconstruction'],
  ['raysynapse/device/passes/temporal.hpp', 'Temporal history'],
  ['raysynapse/device/passes/resolve.hpp', 'Camera resolve'],
  ['raysynapse/device/passes/host-resolve.hpp', 'Camera resolve'],
  ['raysynapse/device/passes/upscale.hpp', 'Upscaling'],
  ['raysynapse/device/passes/upscale-view.hpp', 'Upscaling'],
  ['raysynapse/device/passes/view-constants.hpp', 'Camera constants'],
  ['raysynapse/device/passes/view-plan.hpp', 'Plan of a view'],
  ['raysynapse/device/passes/view-images.hpp', 'Images of a view'],
  ['raysynapse/device/passes/scene-draws.hpp', 'Scene draws'],
  ['raysynapse/device/passes/draw-order.hpp', 'Scene draws'],
  ['raysynapse/device/passes/scene-view.hpp', 'Scene draws'],
  ['raysynapse/device/passes/scene-steps.hpp', 'Scene draws'],
  ['raysynapse/device/passes/front-steps.hpp', 'Scene draws'],
  ['raysynapse/device/passes/depth-steps.hpp', 'Scene draws'],
  ['raysynapse/device/passes/world-steps.hpp', 'Scene draws'],
  ['raysynapse/device/passes/frame-steps.hpp', 'Scene draws'],
  ['raysynapse/device/passes/effect-steps.hpp', 'Scene draws'],
  ['raysynapse/device/passes/scene-programs.hpp', 'Programs of the scene'],
  ['raysynapse/device/passes/scene-table.hpp', 'Scene table'],
  ['raysynapse/device/passes/output.hpp', 'Output'],
  ['raysynapse/device/passes/display.hpp', 'Output'],
  ['raysynapse/device/passes/picture-steps.hpp', 'Output'],
  ['raysynapse/device/passes/hud.hpp', 'Output'],
  ['raysynapse/device/passes/bloom.hpp', 'Bloom'],
  ['raysynapse/device/passes/light-points.hpp', 'PointPass'],
  ['raysynapse/device/passes/contact-shadows.hpp', 'Contact shadows'],
  ['raysynapse/device/passes/outline.hpp', 'Outlines'],
  ['raysynapse/device/passes/debug-draw.hpp', 'Debug shapes'],
  ['raysynapse/device/passes/upscale-bridge.hpp', 'Upscaling inputs'],
  ['raysynapse/device/passes/fog.hpp', 'Fog'],
  ['raysynapse/device/passes/fog-volume.hpp', 'Fog'],
  ['raysynapse/device/passes/ambient-occlusion.hpp', 'Ambient occlusion'],
  ['raysynapse/device/passes/weather.hpp', 'Weather'],
  ['raysynapse/device/passes/air-volume.hpp', 'Weather'],
  ['raysynapse/device/passes/falling.hpp', 'Weather'],
  ['raysynapse/device/passes/sky-graph.hpp', 'Sky passes'],
  ['raysynapse/device/passes/open-sky.hpp', 'Sky passes'],
]);
const device = 'raysynapse/device/';
const tests = /(?:^|\/)tests\/|(?:^|[./_-])tests?\.\w+$/;
function layer(path) {
  if (/^raysynapse\/(render|world)\//.test(path)) return 'core';
  if (path.startsWith('raysynapse/materials/') || path === 'raysynapse/assets/tool-revision.hpp') return 'materials';
  if (!path.startsWith(device)) return 'other';
  const [dir, child] = path.slice(device.length).split('/');
  if (!child || dir === 'upscaling') return 'policy';
  if (backends.includes(dir) || layers.includes(dir)) return dir;
  return 'unknown';
}

const allowed = {
  core: ['core'],
  rhi: ['rhi'],
  graph: ['graph', 'rhi'],
  passes: ['passes', 'graph', 'rhi', 'core', 'policy'],
  policy: ['core', 'policy', 'materials', 'passes', 'graph', 'rhi'],
};
// Only LastPass::Frame may declare native handles in shared code, for its callback.
// The same types in another struct and native calls in the same file are reported.
function withoutBorrowedHandles(code) {
  return code.replace(/^\s*struct\s+(?:ID3D12(?:Device|CommandQueue|GraphicsCommandList)|WGPU(?:Device|Queue|RenderPassEncoder)Impl);/gm, '')
    .replace(/struct\s+Frame\s*\{[^]*?\};/, frame => frame
      .replace(/\bVk(?:Instance|PhysicalDevice|Device|Queue|CommandBuffer|RenderPass)\s+\w+\s*=\s*VK_NULL_HANDLE;/g, '')
      .replace(/\b(?:ID3D12(?:Device|CommandQueue|GraphicsCommandList)|WGPU(?:Device|Queue|RenderPassEncoder)Impl)\*\s+\w+\s*=\s*nullptr;/g, ''));
}

// State that Pipeline reports about the last picture. Only the common submission path may write it.
const published = new Set(read(device + 'pipeline.hpp').match(/\b(?:active[A-Z]\w*|cloudsShown)\b/g));
const result = '\\b(?:' + [...published, 'surfaceBytes', 'history(?:\\.|->)frames'].join('|') + ')\\b';
const publishes = new RegExp([
  result + String.raw`(?:\s*(?:\.|->)\s*\w+|\s*\[[^\]]*\])*\s*(?:(?:[-+*/%&|^]|<<|>>)?=(?!=)|\+\+|--)`,
  String.raw`(?:\+\+|--)\s*(?:\w+\s*(?:\.|->)\s*)*` + result,
  String.raw`\b(?:exchange|swap)\s*\([^;]*` + result,
].join('|'));
// Swaps two prepared image sets with their profiles. This does not publish the result of a view.
const profileSwap = 'std::swap(activeRaster, *spareRaster)';

const native = /\b(?:Vk[A-Z]\w*|VK_\w+|D3D12\w*|ID3D12\w+|(?:I?DXGI|WGPU)\w+|wgpu|vk(?=\s*::)|(?:(?:MAIN_THREAD|MAIN_THREAD_ASYNC)_)?EM_(?:ASM(?:_\w+)?|(?:ASYNC_)?JS(?:_DEPS)?))\b|(?:\.|->)\s*(?:setBindGroup|dispatchWorkgroups|beginRenderPass|beginComputePass)\s*\(/;
// Optional modules outside the device may use the page or the window, but no graphics API.
const graphics = /\b(?:Vk[A-Z]\w*|vk(?:Cmd|Create|Destroy|Allocate|Free|Queue|Get|Map|Bind|Begin|End|Update|Reset|Wait)\w*|I?D3D12\w*|I?DXGI\w+|WGPU\w+|wgpu[A-Z]\w*)\b|\bnavigator\s*\.\s*gpu\b/;
// Macros for the target of a build. Shared layers take a capability or an argument instead, so that one source serves all
// three APIs.
const platform = /\b(?:RAYSYNAPSE_(?:EXPERIMENTAL_)?(?:VULKAN|D3D12|WEBGPU|WEB)(?:_\w+)?|__EMSCRIPTEN\w*__|_WIN(?:32|64)|__(?:ANDROID|linux|APPLE|unix)__)(?!\w)/;
// The only places where policy and CPU code may test these macros, each with its number of tests.
export const platformPlaces = [
  ['the ending of a program file', { 'device/transport.hpp': 2 }],
  ['what a browser cannot do, or finishes some frames later', { 'device/transport.cpp': 4, 'device/view.cpp': 3, 'device/diffuse.cpp': 1,
    'device/transcode.cpp': 1, 'device/pipeline.hpp': 6, 'device/device.hpp': 1 }],
  ['the types and tools of the built API', { 'device/device.hpp': 2, 'device/last-pass.hpp': 4, 'device/capture-tool.hpp': 1 }],
  ['how an operating system names and opens files', { 'device/pipeline-storage.hpp': 1, 'render/input-file.hpp': 3 }],
  ['the measured cost of a technique', { 'device/hidden.hpp': 1, 'device/clusters.hpp': 1 }],
];
const platformSwitches = code => code.split('\n').filter(line => platform.test(line.replace(/"(?:\\.|[^"\\\n])*"/g, '')));
function platformLimit(file) {
  return platformPlaces.reduce((sum, [, files]) => sum + (files[file.replace(/^raysynapse\//, '')] ?? 0), 0);
}
// The names of the APIs, and of groups of them, in frame-order.hpp, which defines the order of the steps. Other shared code
// takes a trait or a hook instead. Read on demand, because CI loads this file without the engine sources.
const order = device + 'passes/frame-order.hpp';
let apis;
function apiName(code) {
  if (!apis) {
    const text = stripComments(read(order));
    const names = [...(/\benum\s+Api\b[^{]*\{([^}]*)\}/.exec(text)?.[1] ?? '').matchAll(/(\w+)\s*=/g)].map(m => m[1]);
    for (const [, list] of text.matchAll(/\bconstexpr\s+Api\s+([^;]*);/g))
      names.push(...[...list.matchAll(/(\w+)\s*=/g)].map(m => m[1]));
    if (!backends.every(name => names.includes(name))) throw Error('Name every graphics API in ' + order);
    apis = new RegExp('\\b(?:' + names.filter(name => name !== 'every').join('|') + ')\\b');
  }
  return apis.exec(code)?.[0];
}
// Shared passes supply the names of their programs. An adapter may write only these names or prefixes itself: for the
// standalone device, the cameras of each profile, an experiment, vendor upscalers and the shader loader of the browser.
export const adapterPrograms = {
  'd3d12/adaptive-resolve.hpp': 'adaptive-ps adaptive-sampleTiles adaptive-scoreTiles adaptive-selectTiles adaptive-selectWave output-vs',
  'd3d12/device.cpp': 'forward-ps forward-vs',
  'd3d12/transport.cpp': 'atmosphere- open-sky-output-ps output-ps physical-',
  'd3d12/upscale/vendor-part.cpp': 'upscale-bridge-vs upscale-vendor-depth upscale-vendor-exposure upscale-vendor-masks',
  'd3d12/visibility.hpp': 'visibility-',
  'vulkan/device.cpp': 'forward-ps forward-vs',
  'vulkan/output.cpp': 'open-sky-output-ps output-ps',
  'vulkan/transport-passes.cpp': 'atmosphere- physical- sky- weather-',
  'vulkan/transport.cpp': 'atmosphere- coverage-ray-ps motion-ray-ps physical- ray-ps',
  'webgpu/device.cpp': 'forward-ps forward-vs',
  'webgpu/particles.mjs': 'particleInteract',
  'webgpu/scene-pass.cpp': 'atmosphere- joint-ps upscale-camera- upscale-camera-blend- upscale-camera-depth-cutouts',
  'webgpu/transport.cpp': 'atmosphere- depth-first diffuse-field fsr31- open-sky-output-ps output-ps physical- upscale-',
  'webgpu/upscale-load.cpp': 'fsr31- upscale-bridge-vs upscale-cloud-mask upscale-cloud-picture upscale-compose upscale-composite ' +
    'upscale-finish-linear-ps upscale-finish-ps upscale-reactive upscale-reflection-mask upscale-reflection-snapshot upscale-snapshot',
};
// Program names in the CMake files: whole names, and the first word of names with a hyphen. Read on demand, as above.
let stock;
function programsIn(code) {
  if (!stock) {
    const names = [...(read(device + 'CMakeLists.txt') + read(device + 'upscaling.cmake'))
      .matchAll(/^[^#\n]*\braysynapse_shader\(\S+ (?:"[^"]*"|\S+) "?([a-z][\w-]*)/gm)].map(([, name]) => name);
    stock = { whole: new Set(names.filter(name => !name.includes('-'))), first: new Set(names.filter(name => name.includes('-')).map(name => name.split('-')[0])) };
    for (const name of ['bloom', 'cluster', 'fog', 'fsr31', 'reflect', 'upscale'])
      if (!stock.first.has(name)) throw Error('Read the names of the programs in raysynapse/device/CMakeLists.txt');
  }
  const found = new Set();
  for (const [, , text] of code.replace(/^\s*#\s*include\b.*$/gm, '').matchAll(/("|\x60|(?<!\w)')((?:(?!\1)[^\\\n]|\\.)*)\1/g)) {
    const [, name, ending] = /^(\w[\w-]*)(\.(?:dxil|spv|wgsl))?$/.exec(text) ?? [];
    if (name && (ending || /\w-[pv]s$/.test(name) || stock.whole.has(name) || (name.includes('-') && stock.first.has(name.split('-')[0])))) found.add(name);
  }
  return found;
}
// Added to the report when shared code calls a native command.
const sharedWay = ', or record it through raysynapse/device/rhi/compute.hpp or rhi/effects.hpp';
// Files that may paste tokens. They form names of options, not of commands.
const pasted = new Set([device + 'raster-options.hpp', device + 'raster-rules.hpp']);
const sdk = /^(?:vulkan\/|webgpu\/|emscripten\/|d3d12|dxgi|windows\.h)/i;
const stripComments = text => text.replace(/\\\r?\n/g, '').replace(
  /R"(\w*)\([^]*?\)\1"|"(?:\\.|[^"\\\n])*"|(?<!\w)'(?:\\.|[^'\\\n])*'|\x60(?:\\.|[^\\\x60])*\x60|\/\/[^\n]*|\/\*[^]*?\*\//g,
  token => token.startsWith('/') || token.startsWith('R"') ? ' ' : token);

// Native references also count when their address is taken or an alias is assigned.
// C++ adapter APIs use PascalCase members, unlike portable commands. The browser
// API is also checked in modules, Emscripten functions and inline scripts.
const inlineScript = /\b(?:(?:MAIN_THREAD|MAIN_THREAD_ASYNC)_)?EM_ASM(?:_INT|_DOUBLE|_PTR)?\s*\(/;
const inlineBody = new RegExp(inlineScript.source + '\\s*$');
const browser = new Set([
  'requestAdapter requestDevice configure unconfigure getCurrentTexture getPreferredCanvasFormat',
  'createBuffer createTexture createView createSampler createBindGroup createBindGroupLayout createPipelineLayout',
  'createShaderModule createComputePipeline createComputePipelineAsync createRenderPipeline createRenderPipelineAsync',
  'createCommandEncoder createRenderBundleEncoder createQuerySet importExternalTexture pushErrorScope popErrorScope',
  'getBindGroupLayout getCompilationInfo mapAsync getMappedRange unmap destroy submit onSubmittedWorkDone',
  'writeBuffer writeTexture copyExternalImageToTexture beginRenderPass beginComputePass copyBufferToBuffer',
  'copyTextureToTexture copyBufferToTexture copyTextureToBuffer clearBuffer resolveQuerySet writeTimestamp',
  'setPipeline setBindGroup setVertexBuffer setIndexBuffer setViewport setScissorRect setBlendConstant setStencilReference',
  'draw drawIndexed drawIndirect drawIndexedIndirect dispatchWorkgroups dispatchWorkgroupsIndirect executeBundles',
  'beginOcclusionQuery endOcclusionQuery pushDebugGroup popDebugGroup insertDebugMarker finish end',
].join(' ').split(' '));
const script = /\.[mc]?js$/i;
const tokens = new RegExp([
  /#\s*(?:if(?:n?def)?|else|elif|endif)\b|[{};]/,
  /\b(?:PFN_vk[A-Z]\w*|(?:vk|wgpu)[A-Z]\w*|D3D(?:12)?[A-Z]\w*|CreateDXGIFactory\w*|DxcCreateInstance\w*|emscripten_\w+)\b/,
  /(?:\.|->|&\s*(?:\w+\s*::\s*)+)\s*(\w+)/,
  /\b(\w+)\s*(?=\()/,
].map(re => re.source).join('|'), 'g');

// Function pointers loaded with vkGet*ProcAddr, by their local names. A new PFN_vk
// declaration or lookup is reported even if its name is not listed here.
function vulkanSlot(file, before, name) {
  if (/^(bindVertices|setDepthWrite)$/.test(name)) return true;
  if (file.endsWith('/diagnostics.cpp') && /^(lookup|create|label|destroy)$/.test(name)) return true;
  if (file.endsWith('/ray-device.cpp') && name === 'enumerate') return true;
  if (/\brays\s*$/.test(before)) return /^(address|sizes|create|destroy|treeAddress|build)$/.test(name);
  return /\b(?:api|driver)\s*$/.test(before) && /^(create|read|destroy)$/.test(name);
}

// Finds approximate named scopes, so that the register does not depend on line numbers or
// body hashes. Loops, initializers and nested lambdas belong to the enclosing function.
function enclosing(head, parent) {
  // An inline script has the name of its C++ function. Members count as
  // JavaScript calls up to the closing brace of the macro.
  if (inlineBody.test(head))
    return { ...parent, function: true, js: true };
  if (parent.function) return parent;
  const type = head.match(/\b(?:class|struct)\s+([\w:]+)\s*(?:final\s*)?(?::(?!:)[^()]*)?$/);
  const name = type?.[1] ?? head.match(/\bEM_(?:ASYNC_)?JS\s*\([^,]+,\s*(\w+)/)?.[1] ??
    head.match(/\b(?:const|let|var|auto)\s+(\w+)\s*=[^;]*=>\s*$/)?.[1] ??
    head.match(/(?<!\w)((?:\w+::)*~?\w+)\s*\(/)?.[1];
  if (!name || /^(if|while|for|switch|catch|alignas|decltype|sizeof|return)$/.test(name)) return parent;
  return { name: parent.name ? parent.name + '::' + name : name, function: !type, js: /\bEM_(?:ASYNC_)?JS\b/.test(head) };
}

function nativeOperations(file, code) {
  const js = script.test(file);
  const vk = layer(file) === 'vulkan';
  const gpu = layer(file) === 'webgpu';
  const text = code.replace(/\[\s*['"](\w+)['"]\s*\]/g, '.$1')
    .replace(/"(?:\\.|[^"\\\n])*"|(?<!\w)'(?:\\.|[^'\\\n])*'|\x60(?:\\.|[^\\\x60])*\x60/g, ' ')
    .replace(/=\s*\{([^{};]*)\}(?=\s*[,)])/g, '= ($1)')
    .replace(/(\bfunction\s+\w+\s*\([^{};]*)\{([^{};]*)\}(\s*\))/g, '$1 $2 $3')
    .replace(/\b(?:const|let|var)\s*\{([^{};]*)\}\s*=/g, (_, fields) =>
      fields.split(',').map(field => '.' + field.split(':')[0].trim() + '.bind()').join(' '));
  const calls = new Map();
  const branches = [];
  let stack = [{ name: '' }];
  let start = 0;
  for (const match of text.matchAll(tokens)) {
    const [token, member, call] = match;
    // Both branches of a condition count. The second one starts in the scope before the
    // condition, so that a conditional constructor does not absorb later methods.
    if (token.startsWith('#')) {
      if (token.includes('endif')) branches.pop();
      else if (token.includes('el')) stack = [...(branches.at(-1) ?? stack)];
      else branches.push([...stack]);
      start = match.index + token.length;
      continue;
    }
    const scope = stack.at(-1);
    if (token === '{' || token === '}' || token === ';') {
      if (token === '{') stack.push(enclosing(text.slice(start, match.index), scope));
      if (token === '}' && stack.length > 1) stack.pop();
      start = match.index + 1;
      continue;
    }
    let name = member ?? call ?? token;
    const after = text.slice(match.index + token.length);
    const invoked = call || /^\s*\(/.test(after);
    if (member || call) {
      const before = text.slice(Math.max(0, match.index - 48), match.index);
      const method = member && /^[A-Z]/.test(member) && member !== 'Get' &&
        (invoked || (token.startsWith('&') && /[a-z]/.test(member) && /(?:[=(,]|return)\s*$/.test(before)));
      const web = (js || scope.js) && member && browser.has(name) &&
        (invoked || name !== 'end' || /^\s*\.bind\b/.test(after));
      const indirect = vk && invoked && vulkanSlot(file, before, name);
      const acquire = gpu && call && /^(CreateInstance|Acquire)$/.test(call);
      if (!method && !web && !indirect && !acquire) continue;
      if (indirect) name = 'pfn.' + name;
    }
    if (!invoked && !name.startsWith('PFN_')) name = 'ref.' + name;
    const owner = scope.name || '@file';
    if (!calls.has(owner)) calls.set(owner, new Map());
    const counts = calls.get(owner);
    counts.set(name, (counts.get(name) ?? 0) + 1);
  }
  return Object.fromEntries([...calls].sort(([a], [b]) => a < b ? -1 : 1).map(([scope, ops]) => [scope,
    [...ops].sort().map(([name, count]) => count === 1 ? name : name + '*' + count).join(' ')]));
}

// Operations that a change adds to the register, for the reviewer. A change registers its own commands, so the comparison
// with the source alone accepts them.
export function nativeAdditions(base, current) {
  const count = text => new Map(String(text ?? '').split(' ').filter(Boolean).map(op => {
    const [name, times] = op.split('*');
    return [name, Number(times ?? 1)];
  }));
  const added = [];
  for (const [file, scopes] of Object.entries(current)) for (const [scope, ops] of Object.entries(scopes)) {
    const before = count(base[file]?.[scope]);
    const more = [...count(ops)].filter(([name, times]) => times > (before.get(name) ?? 0))
      .map(([name, times]) => name + (times - (before.get(name) ?? 0) > 1 ? '*' + (times - (before.get(name) ?? 0)) : ''));
    if (more.length) added.push(file + ' ' + scope + ': ' + more.join(' '));
  }
  return added;
}

// Every native file needs a stated reason, a shared owner, tests and a review trigger.
function nativeGroups(files, records, inventory, report) {
  const found = new Map();
  for (const { name, native: reason, owner, tests: checks, review, files: members } of records) {
    if (![name, reason, review].every(text => text?.trim()) || !owner?.length || !checks?.length || !members?.length)
      report('ARC-05', 'native group ' + name, 'supply a reason, an owner, tests, a review trigger and files');
    for (const file of owner ?? []) if (!files.has(file) || backends.includes(layer(file)))
      report('ARC-05', 'native group ' + name, 'name a shared owner that exists instead of ' + file);
    for (const file of checks ?? []) if (!files.has(file) || !/(?:^|\/)tests\/|tests?\.\w+$/.test(file))
      report('ARC-05', 'native group ' + name, 'name a test that exists instead of ' + file);
    for (const file of members ?? []) {
      if (found.has(device + file)) report('ARC-05', device + file, 'keep the file in one native group');
      if (!Object.hasOwn(inventory, device + file)) report('ARC-05', device + file, 'remove the stale entry of native group ' + name);
      found.set(device + file, name);
    }
  }
  for (const file of Object.keys(inventory)) if (!found.has(file))
    report('ARC-05', file, 'say in tools/architecture-groups.json why this file is native, who owns its decisions and what tests it');
}

function compareNative(file, current, registered, report) {
  for (const scope of new Set([...Object.keys(registered), ...Object.keys(current)])) {
    const expected = Object.hasOwn(registered, scope) ? registered[scope] : '';
    const found = Object.hasOwn(current, scope) ? current[scope] : '';
    if (expected === found && found) continue;
    const old = String(expected).split(' ').filter(Boolean);
    const now = found.split(' ').filter(Boolean);
    const changes = [...old.filter(op => !now.includes(op)).map(op => '-' + op),
      ...now.filter(op => !old.includes(op)).map(op => '+' + op)];
    const forms = [['*', '*2 counts the calls'], ['ref.', 'ref. is a function taken by its name'], ['pfn.', 'pfn. is a call through a pointer']]
      .filter(([form]) => changes.some(op => op.includes(form))).map(([, meaning]) => '; ' + meaning).join('');
    report('ARC-05', file, (found ? 'review' : 'remove stale') + ' native operations in ' + scope + (scope === '@file' ? ', outside a function,' : '') +
      ' for tools/architecture-native.json (' + (changes.join(' ') || 'use sorted, unique operations') + forms + ')');
  }
}

// Resolves relative includes through the whole source tree, so that a helper
// outside the protected layer cannot hide an API dependency.
function include(file, path, files) {
  const name = path.replaceAll('\\', '/');
  const local = posix.join(posix.dirname(file), name);
  if (files.has(local)) return local;
  for (const root of ['raysynapse/', device]) {
    const target = posix.join(root, name);
    if (files.has(target)) return target;
  }
  if (name.startsWith('raysynapse/')) return posix.normalize(name);
  if (name.startsWith('.')) return local;
  return undefined;
}

function sourceEdges(files, report, observe, passOwners, inventory, installed) {
  const edges = new Map();
  const pending = new Set(Object.keys(inventory));
  const helpers = new Map();
  for (const file of passOwners.keys()) if (!files.has(file)) report('ARC-02', file, 'remove the stale pass owner');
  for (const [file, text] of files) {
    if (!scanned.test(file)) {
      report('ARC-05', file, 'use a source extension that this check reads');
      continue;
    }
    if (tests.test(file) || /(?:\.cmake|CMakeLists\.txt)$/.test(file)) continue;
    const here = layer(file);
    if (here === 'unknown') report('ARC-02', file, 'classify this device source in an owning layer');
    if (here === 'passes' && !passOwners.get(file)?.trim())
      report('ARC-02', file, 'register the shared pass owner');
    const code = stripComments(text);
    const bare = code.replace(/"(?:\\.|[^"\\\n])*"/g, '""');
    if (here === 'other' && graphics.test(bare))
      report('ARC-05', file, 'move ' + graphics.exec(bare)[0] + ' behind a native adapter of the device');
    if ((backends.includes(here) || allowed[here]) && !script.test(file) && /##/.test(bare) && !pasted.has(file))
      report('ARC-05', file, 'write native names out instead of pasting tokens');
    if (layers.includes(here) && platform.test(bare))
      report('ARC-02', file, 'take a capability or an argument from the adapter instead of testing ' + platform.exec(bare)[0]);
    const asked = layers.includes(here) && file !== order && apiName(bare.replace(/^\s*#\s*include\b.*$/gm, ''));
    if (['core', 'policy'].includes(here) && platformSwitches(bare).length > platformLimit(file))
      report('ARC-02', file, 'take a capability, a trait or an argument instead of testing ' + platformSwitches(bare).map(line => platform.exec(line)[0]).join(', ') +
        '. ' + (platformLimit(file) || 'None') + ' of these may stay, see platformPlaces in tools/architecture.mjs');
    if (asked) report('ARC-02', file, 'ask the adapter for a trait or a hook that names the difference instead of testing for ' + asked);
    const refs = [];
    edges.set(file, refs);
    if (script.test(file)) {
      for (const [, path] of code.matchAll(/\b(?:from|import|require)\s*\(?\s*['"]([^'"]+)['"]/g)) {
        const target = include(file, path, files);
        if (target) refs.push(target);
      }
    }
    for (const [, path] of code.matchAll(/^\s*(?:#\s*include|(?:export\s+)?import)\s*[<"]([^>"]+)[>"]/gm)) {
      if (passive.test(path)) report('ARC-05', file, 'include ' + path + ' under a source extension that this check reads');
      const target = include(file, path, files);
      if (target) refs.push(target);
      else if (sdk.test(path) && allowed[here] &&
          !(file === device + 'last-pass.hpp' && path === 'vulkan/vulkan_core.h'))
        report('ARC-05', file, 'move the native include ' + path + ' to its adapter');
    }
    const api = backends.includes(here);
    if (/^\s*#\s*include\s*\w/m.test(code)) {
      if (api || allowed[here]) report('ARC-05', file, 'use a literal include for dependency review');
      else helpers.set(file, 'use a literal include for dependency review');
    }
    if (api) {
      if (!script.test(file)) {
        for (const match of code.matchAll(new RegExp(inlineScript, 'g'))) {
          if (!/^\s*\{/.test(code.slice(match.index + match[0].length)))
            report('ARC-05', file, 'wrap inline EM_ASM scripts in braces for native operation review');
        }
      }
      const current = nativeOperations(file, code);
      const registered = inventory[file] ?? {};
      if (Object.keys(registered).length) pending.delete(file);
      compareNative(file, current, registered, report);
      if (/\bPipeline::submit\s*\(/.test(code) ||
          publishes.test(code.replaceAll(profileSwap, '')))
        report('ARC-02', file, 'publish camera results only in the common submission path');
      if (/\bfocus-(?:half|level|tiles|spread|gather|ps)\b/.test(code))
        report('ARC-02', file, 'record the layered blur with the shared focus pass');
      if (/\boutput-(?:meter|adapt)\b/.test(code))
        report('ARC-02', file, 'meter the picture with the shared display pass');
      if (/\bscatter-(?:gather|across|along|halve|vs)\b/.test(code))
        report('ARC-02', file, 'spread the skin light with the shared pass');
      if (/\bvolume-(?:voxels|advect|diverge|pressure|project|sparks|measure|settle|follow|light|vs|layer|scene|march|join|spark)(?:-|\d|\b)|"(?:voxels|settle)"/.test(code))
        report('ARC-02', file, 'step, light and draw the smoke with the shared pass');
      if (/\bpsThin\b|"thin-|"(?:temporal-|linear-)*resolve4?(?:-ps)?"/.test(code))
        report('ARC-02', file, 'resolve the camera and lay its thin foreground with the shared pass');
      if (/"fsr31-\w|\bBindingKind::/.test(code))
        report('ARC-02', file, 'sharpen the picture of FSR 3.1 with the shared pass');
      const own = (adapterPrograms[file.slice(device.length)] ?? '').split(' ');
      for (const name of programsIn(code)) if (!own.includes(name))
        report('ARC-02', file, 'take the program ' + name + ' from the shared pass that records it');
      // Vendor programs and the full-screen vertex program stay in their adapter. The browser loader lists the contents of
      // a download.
      if (/\bupscale-(?:compose|composite|snapshot|reactive|reflection|cloud|finish)\b/.test(code) && file !== device + 'webgpu/upscale-load.cpp')
        report('ARC-02', file, 'fill the pictures around an upscaler with the shared pass');
      continue;
    }
    let body = code;
    if (file === device + 'last-pass.hpp' && /class\s+LastPass\b/.test(body) && /struct\s+Frame\b/.test(body)) {
      observe('ARC-05', file, 'LastPass::Frame', 'borrowed callback handles');
      body = withoutBorrowedHandles(body);
    }
    const hit = native.exec(body.replace(/"(?:\\.|[^"\\\n])*"/g, ''))?.[0] ?? Object.values(nativeOperations(file, body))[0];
    if (hit && allowed[here]) report('ARC-05', file, 'move ' + hit + ' behind a native adapter' +
      (here === 'passes' || here === 'policy' ? sharedWay : ''));
    if (hit && !allowed[here]) helpers.set(file, hit);
  }
  for (const file of pending) report('ARC-05', file, 'remove the stale native operation registration');
  for (const [start, refs] of edges) {
    const from = layer(start);
    const api = backends.includes(from);
    if (!api && !allowed[from]) {
      // An optional module. Its installed headers must not include a private one.
      const reached = new Set(installed(start) ? refs : []);
      for (const to of reached) {
        if (to.startsWith('raysynapse/') && !installed(to)) report('ARC-01', start, 'installed header depends on excluded SDK file ' + to);
        else for (const next of edges.get(to) ?? []) reached.add(next);
      }
      continue;
    }
    const exposed = api && installed(start);
    const seen = new Set([start]);
    function visit(next, by) {
      const through = by === start ? '' : ', which ' + by + ' includes';
      for (const to of next) {
        if (seen.has(to)) continue;
        seen.add(to);
        const dest = layer(to);
        if (helpers.has(to) || (api && backends.includes(dest) && dest !== from)) {
          report('ARC-05', start, 'remove the native dependency on ' + to + through + (helpers.has(to) ? ' (' + helpers.get(to) + ')' : ''));
          continue;
        }
        if (exposed && to.startsWith('raysynapse/') && !installed(to)) {
          report('ARC-01', start, 'installed header depends on excluded SDK file ' + to);
          continue;
        }
        if (!files.has(to) || (!api && !allowed[from].includes(dest)) || tests.test(to) ||
            (from === 'policy' && /\.(?:hpp|inl|def)$/.test(start) && layers.includes(dest))) {
          report('ARC-01', start, 'remove the dependency on ' + to + through);
          continue;
        }
        visit(edges.get(to) ?? [], to);
      }
    }
    visit(refs, start);
  }
}

// Checks literal library links. Generator expressions, compiler depfiles and
// actual exports need a configured build of each target.
function buildEdges(files, report) {
  let exclusions;
  const limits = {
    'raysynapse-render': ['glm::glm'], 'raysynapse-rhi': [], 'raysynapse-graph': ['raysynapse-rhi'],
    'raysynapse-passes': ['raysynapse-render', 'raysynapse-graph', 'raysynapse-rhi'],
  };
  for (const [file, text] of files) {
    if (!/(?:\.cmake|CMakeLists\.txt)$/.test(file)) continue;
    const code = text.replace(/#[^\n]*/g, '');
    for (const [, name, args] of code.matchAll(/\btarget_link_libraries\s*\(\s*([\w:-]+)\s+([^)]*)\)/gi)) {
      if (!Object.hasOwn(limits, name)) continue;
      for (const target of args.match(/\b[\w:-]+/g) ?? []) {
        if (/^(PUBLIC|PRIVATE|INTERFACE)$/.test(target)) continue;
        if (!limits[name].includes(target.replace(/^raysynapse::/, 'raysynapse-')))
          report('ARC-01', file, 'remove undeclared link ' + name + ' -> ' + target);
      }
    }
    for (const [, args] of code.matchAll(/\binstall\s*\(((?:[^")]|"[^"]*")*)\)/gi)) {
      if (/(?:^|\/|\s)(?:rhi|graph|passes)\//.test(args))
        report('ARC-01', file, 'remove private implementation headers from install()');
      if (/\bDIRECTORY\s+\$\{_rs_dirs\}/.test(args)) {
        const excluded = [...args.matchAll(/\bREGEX\s+"([^"]+)"\s+EXCLUDE/g)].map(([, re]) => new RegExp(re));
        exclusions = excluded;
        for (const dir of layers) if (!excluded.some(re => re.test('device/' + dir + '/private.hpp') || re.test('device/' + dir)))
          report('ARC-01', file, 'exclude device/' + dir + ' from installed headers');
      }
    }
  }
  if (files.has('raysynapse/cmake/install.cmake') && !exclusions)
    report('ARC-01', 'raysynapse/cmake/install.cmake', 'identify the SDK header installation and exclusions');
  // The SDK installs the directory tree with these literal exclusions. A
  // backend may use a private pass in its sources, but not in an installed header.
  return path => exclusions && /\.(?:hpp|inl|def)$/.test(path) && !exclusions.some(re => re.test(path));
}

// Every entry of the two lists above has to be in use, so that a removed place does not permit a new one.
function usedLists(files, report) {
  for (const file of new Set(platformPlaces.flatMap(([, places]) => Object.keys(places).map(name => 'raysynapse/' + name)))) {
    const found = platformSwitches(stripComments(files.get(file) ?? '')).length;
    if (found < platformLimit(file)) report('ARC-02', file, 'lower its number in platformPlaces to ' + found);
  }
  for (const [file, names] of Object.entries(adapterPrograms)) {
    const found = programsIn(stripComments(files.get(device + file) ?? ''));
    for (const name of names.split(' ')) if (!found.has(name)) report('ARC-02', device + file, 'remove ' + name + ' from adapterPrograms');
  }
}

const key = ({ rule, file, symbol, operation }) => [rule, file, symbol, operation].join(' ');
export function violations(files, entries = exceptions, passOwners = owners,
  inventory = JSON.parse(read('tools/architecture-native.json')), records = groups) {
  const problems = [];
  const report = (rule, file, issue) => problems.push(rule + ' ' + file + ': ' + issue);
  const pending = new Set(entries.map(key));
  if (entries.length !== pending.size) report('ARC-08', 'exceptions', 'remove duplicated entries');
  for (const entry of entries) {
    if (!entry.owner?.trim() || !entry.reason?.trim() || !entry.safety?.trim() || !entry.trigger?.trim() ||
        !files.has(entry.test) || !tests.test(entry.test) || !files.has(entry.file))
      report('ARC-08', key(entry), 'supply a real owner, source, reason, safety contract, test and review trigger');
    if (entry.expires !== undefined && !(Date.parse(entry.expires) > Date.now()))
      report('ARC-08', key(entry), 'expired exception, remove the old operation');
  }
  function observe(rule, file, symbol, operation) {
    if (!pending.delete(key({rule, file, symbol, operation})))
      report(rule, file, 'unregistered ' + symbol + ' (' + operation + '), move it to its owning layer');
  }
  const installed = buildEdges(files, report);
  sourceEdges(files, report, observe, passOwners, inventory, installed);
  if (records) {
    nativeGroups(files, records, inventory, report);
    usedLists(files, report);
  }
  for (const name of pending) report('ARC-08', name, 'remove the stale exception');
  return problems;
}

// Training networks and generating data with a model happen in the authoring repository. A build, a test or a package
// of this one needs no training framework, no checkpoint and no data set. This reads what a file imports, declares,
// installs or fetches, never a word by itself: a flashlight may be called torch, and a library that runs a finished
// network in a game is an optional module like any other.
const frameworks = 'torch|torchvision|torchaudio|pytorch[-_]lightning|tensorflow|keras|jax|jaxlib|flax|transformers|diffusers|deepspeed|huggingface[-_]hub|kimodo';
const naming = text => new RegExp(text.replace('NAME', '(' + frameworks + ')'), 'gm');
const checkpoint = /\.(?:pt|pth|ckpt|safetensors)$/i;
const manifest = /(?:^|\/)(?:requirements[^/]*\.(?:txt|in)|requirements\/[^/]+\.txt|(?:uv|poetry)\.lock|pyproject\.toml|Pipfile|package\.json|vcpkg\.json|conanfile\.(?:py|txt))$/i;
const buildText = /\.(?:cmake|ya?ml|sh|ps1|cmd|bat|py|[cm]?[jt]s|json|toml)$|(?:^|\/)(?:CMakeLists\.txt|Makefile|Dockerfile|dev|\.gitmodules)$/i;
const learningRules = [
  [/\.py$/i, naming(String.raw`(?:^|;)[ \t]*(?:from[ \t]+|import[ \t]+(?:[\w.]+(?:[ \t]+as[ \t]+\w+)?[ \t]*,[ \t]*)*)NAME\b`), 'imports'],
  [manifest, naming(String.raw`(?:^[ \t]*|["'])(?:lib)?NAME(?:["'/=<>~!@[ \t]|$)`), 'depends on'],
  [/\.cmake$|CMakeLists\.txt$/i, /\bfind_package\s*\(\s*(torch|tensorflow(?![-_]?lite)\w*|jax)\b/gi, 'depends on'],
  [buildText, naming(String.raw`\b(?:pip3?|uv|conda|mamba|poetry)["', \t]+(?:pip["', \t]+)?(?:install|add|create)\b.*[\s"']NAME(?![\w/-])`), 'installs'],
  [buildText, /\b((?:hf|huggingface-cli)\s+download|load_dataset|snapshot_download|hf_hub_download|download\.pytorch\.org)\b/gi, 'fetches with or from'],
  // The ending of a path. Without a path it is a country, as in https://www.example.pt.
  [buildText, /(https?:\/\/[^\s"'`\/]+\/[^\s"'`]+\.(?:pt|pth|ckpt|safetensors))(?![\w.\/-])/gi, 'fetches with or from'],
  // A link for a reader is fine.
  [buildText, /^(?=[ \t]*url\b|.*(?:\bgit\b|GIT_REPOSITORY|\brepository:|\bgithub:|\braw\.|\bcodeload\.|\/archive\/|\/releases\/)).*?\b(raysynapse-authoring)\b(?!\/(?:blob|tree|commit|issues)\b)/gim, 'fetches with or from'],
];
export function offlineLearning(files) {
  const problems = [];
  for (const [file, text] of files) {
    const report = issue => problems.push('ARC-01 ' + file + ': ' + issue + '. Offline machine learning belongs in the authoring repository, see ARCHITECTURE.md');
    if (checkpoint.test(file)) report('is a checkpoint');
    const code = text.replace(/\\\n\s*/g, ' ').replace(/\.(?:[cm]?[jt]s|json)$/i.test(file) ? /^[ \t]*\/\/.*$/gm : /(?<=^|[ \t])#.*$/gm, '');
    for (const [where, pattern, does] of learningRules)
      if (where.test(file)) for (const name of new Set([...code.matchAll(pattern)].map(match => match[1]))) report(does + ' ' + name);
  }
  return problems;
}

// What Git knows or would add, so that an old build or an environment that Git ignores does not count.
// This check and its test hold examples of what they refuse.
export function buildFiles() {
  const names = execFileSync('git', ['ls-files', '-z', '--cached', '--others', '--exclude-standard'], { cwd: root, encoding: 'utf8', maxBuffer: 1 << 26 });
  return new Map([...new Set(names.split('\0'))]
    .filter(file => [buildText, manifest, checkpoint].some(kind => kind.test(file)) && !/^tools\/architecture(?:\.test)?\.mjs$/.test(file) && existsSync(resolve(root, file)))
    .map(file => [file, checkpoint.test(file) ? '' : read(file)]));
}

export function additions(base, current) {
  return current.filter(entry => !base.some(before => isDeepStrictEqual(entry, before))).map(key);
}

if (import.meta.main) {
  const [flag, file, ...extra] = process.argv.slice(2);
  if (!['--base', '--native'].includes(flag) || !file || extra.length) {
    console.error('Usage: node tools/architecture.mjs --base <previous-architecture-exceptions.json>\n' +
      '       node tools/architecture.mjs --native <previous-architecture-native.json>');
    process.exitCode = 2;
  } else if (flag === '--native') {
    const added = nativeAdditions(JSON.parse(readFileSync(file, 'utf8')), JSON.parse(read('tools/architecture-native.json')));
    console.log(added.length ? 'New native operations to review:\n' + added.join('\n') : 'No new native operations');
  } else {
    const added = additions(JSON.parse(readFileSync(file, 'utf8')), exceptions);
    if (added.length) {
      console.error('ARC-08: new or expanded exemptions require independent review:\n' + added.join('\n'));
      process.exitCode = 1;
    }
  }
}
