// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { cpSync, existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { pathToFileURL } from 'node:url';
import { adapterPrograms, additions, buildFiles, exceptions, groups, nativeAdditions, offlineLearning, platformPlaces, sources, violations } from './architecture.mjs';

const read = file => readFileSync(resolve(import.meta.dirname, '..', file), 'utf8').replaceAll('\r\n', '\n');
const files = sources();
const guard = (pairs, entries = [], owners = [], native = {}) =>
  violations(new Map(pairs), entries, new Map(owners), native, null);
const owner = ['raysynapse/device/passes/light.cpp', 'Lighting'];

test('ARC-08: contributors find one contract and the checks for all eight rules', () => {
  for (const file of ['AGENTS.md', 'CONTRIBUTING.md']) {
    assert.match(read(file), /\[[^\]]+\]\(ARCHITECTURE\.md\)/, file);
    assert.ok(read(file).includes('tools/architecture.test.mjs'), file);
  }
  const doc = read('ARCHITECTURE.md');
  assert.deepEqual([...doc.matchAll(/^### (ARC-\d+)\b/gm)].map(m => m[1]),
    ['ARC-01', 'ARC-02', 'ARC-03', 'ARC-04', 'ARC-05', 'ARC-06', 'ARC-07', 'ARC-08']);
  assert.ok(doc.includes('(tools/architecture.test.mjs)'));
});

test('ARC-01/02/05: renderer dependencies and native operations have declared owners', () => {
  for (const path of ['raysynapse/CMakeLists.txt', 'raysynapse/render/renderer.hpp', 'raysynapse/device/device.hpp',
    'raysynapse/cmake/install.cmake', 'raysynapse/device/raster-options.def']) assert.ok(files.has(path), 'Missing source input ' + path);
  assert.deepEqual(violations(files), []);
});

test('ARC-01: installed adapter headers keep their complete include chain', () => {
  const sources = [
    ['raysynapse/cmake/install.cmake', read('raysynapse/cmake/install.cmake')],
    ['raysynapse/device/vulkan/light-points.hpp', '#include "helper.hpp"'],
    ['raysynapse/device/vulkan/helper.hpp', '#include "../passes/lighting.hpp"'],
    ['raysynapse/device/vulkan/depth-pass.hpp', '#include "../passes/lighting.hpp"'],
    ['raysynapse/device/passes/lighting.hpp', '#pragma once'],
    ['raysynapse/device/vulkan/light-points.cpp', '#include "depth-pass.hpp"'],
  ];
  const inspect = () => guard(sources, [], [['raysynapse/device/passes/lighting.hpp', 'Lighting']]);
  const errors = inspect();
  assert.ok(errors.some(line => /helper\.hpp: .*passes\/lighting\.hpp/.test(line)), errors.join('\n'));
  assert.ok(errors.some(line => /light-points\.hpp: .*passes\/lighting\.hpp/.test(line)), errors.join('\n'));
  assert.ok(!errors.some(line => /depth-pass\.hpp:|light-points\.cpp:/.test(line)));
  sources.push(['raysynapse/input/backend.hpp', '#pragma once']);
  sources[2][1] = '#include "../../input/backend.hpp"';
  assert.ok(inspect().some(line => /light-points\.hpp: .*input\/backend\.hpp/.test(line)));
  sources[2][1] = '#pragma once';
  assert.deepEqual(inspect(), []);
  sources[0][1] = 'install(DIRECTORY renamed DESTINATION include)';
  assert.ok(inspect().some(line => line.includes('identify the SDK header installation')));
});

test('ARC-01: no build, test or package needs a training framework, a checkpoint or a data set',
  { skip: !existsSync(resolve(import.meta.dirname, '../.git')) && 'needs a Git checkout' }, () => {
    const all = buildFiles();
    for (const file of ['CMakeLists.txt', 'Makefile', 'package.json', 'packaging/conan/conanfile.py', 'ports/raysynapse/vcpkg.json', '.github/workflows/ci.yml'])
      assert.ok(all.has(file), 'Missing build input ' + file);
    assert.deepEqual(offlineLearning(all), []);
  });

test('ARC-01: offline machine learning is found where it is used, and not where it is only named', () => {
  for (const [file, text, found] of [
    ['tools/voice/train.py', 'import numpy as np\nimport torch\n', 'imports torch'],
    ['tools/voice/train.py', 'import json, torch', 'imports torch'],
    ['tools/voice/train.py', 'import sys; import torch', 'imports torch'],
    ['tools/voice/net.py', 'if True:\n    from torch.nn import functional as F', 'imports torch'],
    ['examples/new/author/take.py', 'import huggingface_hub', 'imports huggingface_hub'],
    ['tools/voice/fetch.py', 'rows = load_dataset("speech")', 'fetches with or from load_dataset'],
    ['tools/voice/requirements.txt', 'numpy==2.5.5\ntorch==2.16.0', 'depends on torch'],
    ['tools/voice/requirements.in', 'torch', 'depends on torch'],
    ['tools/voice/pyproject.toml', 'dependencies = ["numpy", "torch>=2"]', 'depends on torch'],
    ['package.json', '{"dependencies": {"torch": "1.0.0"}}', 'depends on torch'],
    ['ports/raysynapse/vcpkg.json', '{"dependencies": ["glm", "libtorch"]}', 'depends on torch'],
    ['packaging/conan/conanfile.py', 'self.requires("libtorch/2.4.0")', 'depends on torch'],
    ['raysynapse/CMakeLists.txt', 'find_package(Torch REQUIRED)', 'depends on Torch'],
    ['.github/workflows/ci.yml', '      - run: pip install --quiet numpy torch==2.16.0', 'installs torch'],
    ['.github/workflows/ci.yml', '          pip install \\\n            numpy torch', 'installs torch'],
    ['tools/setup.mjs', "run('python', ['-m', 'pip', 'install', 'torch']);", 'installs torch'],
    ['tools/setup.sh', 'hf download someone/model --local-dir out', 'fetches with or from hf download'],
    ['raysynapse/cmake/model.cmake', 'file(DOWNLOAD https://example.com/a/net.safetensors net)', 'fetches with or from https://example.com/a/net.safetensors'],
    ['tools/fetch.mjs', "get('https://www.example.pt/a/net.pt?download=true')", 'fetches with or from https://www.example.pt/a/net.pt'],
    ['raysynapse/CMakeLists.txt', 'find_package(TensorFlow REQUIRED)', 'depends on TensorFlow'],
    ['raysynapse/sound/mouth.pt', '', 'is a checkpoint'],
    ['.gitmodules', '\turl = https://github.com/georgevibing/raysynapse-authoring.git', 'fetches with or from raysynapse-authoring'],
    ['package.json', '{"dependencies": {"authoring": "github:georgevibing/raysynapse-authoring"}}', 'fetches with or from raysynapse-authoring'],
    ['CMakeLists.txt', 'GIT_REPOSITORY https://github.com/georgevibing/raysynapse-authoring)', 'fetches with or from raysynapse-authoring'],
    ['.github/workflows/ci.yml', '          repository: georgevibing/raysynapse-authoring', 'fetches with or from raysynapse-authoring'],
    ['tools/setup.sh', 'curl -O https://raw.githubusercontent.com/georgevibing/raysynapse-authoring/main/speech/net.py', 'fetches with or from raysynapse-authoring'],
  ]) assert.deepEqual(offlineLearning(new Map([[file, text]])).map(line => line.split('. Offline')[0]), ['ARC-01 ' + file + ': ' + found]);
  for (const [file, text] of [
    ['examples/game/author/props.py', '# A torch is a flashlight.\nimport bpy\ntorch = bpy.data.objects["torch"]'],
    ['examples/game/game.mjs', "const torch = scene.add('torch'); // Not keras"],
    ['examples/game/game.mjs', 'const lamp = mesh(uv); scene.add("torch");'],
    ['examples/game/author/scene.py', 'from props import lamp, torch'],
    ['examples/game/scene.json', '{"items": ["lamp", "torch"], "torch": 3}'],
    ['examples/first-words/sources.json', '{"address": "https://huggingface.co/datasets/someone/voices"}'], // A recording that a scene plays.
    ['examples/new/sources.json', '{"address": "https://www.example.pt/rain.ogg"}'], // A server in Portugal.
    ['tools/fetch.sh', 'curl -O https://www.example.pt/sons/chuva.ogg https://example.pt'],
    ['raysynapse/sound/headphones.py', '"""pip install numpy scipy pyfive"""\nimport numpy as np'],
    ['raysynapse/sound/CMakeLists.txt', 'add_library(raysynapse-sound mouth.cpp) # Runs a network that was trained with torch.'],
    ['ports/raysynapse/vcpkg.json', '{"dependencies": ["onnxruntime", "tensorflow-lite"]}'], // They only run finished networks.
    ['raysynapse/CMakeLists.txt', 'find_package(TensorFlowLite REQUIRED)\nfind_package(tensorflow-lite)\nfind_package(tensorflow_lite)'],
    ['docs/map.mjs', "const link = 'https://github.com/georgevibing/raysynapse-authoring/blob/0123/speech/README.md';"],
    ['docs/map.mjs', "const row = ['Authoring', 'https://github.com/georgevibing/raysynapse-authoring'];"],
    ['examples/new/links.json', '{"url": "https://github.com/georgevibing/raysynapse-authoring"}'],
    ['.github/ISSUE_TEMPLATE/config.yml', '    url: https://github.com/georgevibing/raysynapse-authoring/issues'],
    ['.github/workflows/ci.yml', '          pip install conan==2.35.0\n          # torch is not needed here'],
  ]) assert.deepEqual(offlineLearning(new Map([[file, text]])), [], file);
});

test('ARC-01: an optional module keeps its private headers out of the installed ones', () => {
  const install = ['raysynapse/cmake/install.cmake', read('raysynapse/cmake/install.cmake')];
  for (const [header, kept] of [['input/input.hpp', 'backend.hpp'], ['navigation/navigation.hpp', 'map.hpp'], ['save/save.hpp', 'pack.hpp']]) {
    const file = 'raysynapse/' + header, inner = file.replace(/[^/]+$/, kept);
    const check = (...more) => guard([install, [inner, '#pragma once'], ...more]).join('\n');
    assert.match(check([file, `#include "${kept}"`]), new RegExp('ARC-01 ' + file + ': installed header depends on .*' + kept));
    // Also through another installed header.
    const between = file.replace(/[^/]+$/, 'between.hpp');
    assert.match(check([file, '#include "between.hpp"'], [between, `#include "${kept}"`]), new RegExp(file + ': .*' + kept));
    assert.equal(check([file.replace('.hpp', '.cpp'), `#include "${kept}"`], [file, '#pragma once']), '');
  }
});

test('ARC-01: protect CPU preparation, hardware primitives, graph and installed headers', () => {
  const edges = guard([
    ['raysynapse/render/view.hpp', '#include "helper.hpp"'],
    ['raysynapse/render/helper.hpp', '#include "../device/device.hpp"'],
    ['raysynapse/device/rhi/resource.hpp', '#include <raysynapse/render/scene.hpp>'],
    ['raysynapse/device/graph/order.cpp', '#include "../passes/light.hpp"'],
    ['raysynapse/device/device.hpp', '#include "rhi/resource.hpp"'],
    ['raysynapse/device/x.def', '#include "graph/hidden.hpp"'],
    ['raysynapse/device/graph/hidden.hpp', '#pragma once'],
    ['raysynapse/CMakeLists.txt', 'target_link_libraries(raysynapse-render INTERFACE glm::glm RaySynapse::device)'],
    ['raysynapse/cmake/install.cmake', 'install(FILES device/graph/order.hpp DESTINATION include/raysynapse)'],
  ]).join('\n');
  for (const rejection of [/view\.hpp: .*device\/device\.hpp/, /resource\.hpp: .*render\/scene\.hpp/,
    /order\.cpp: .*passes\/light\.hpp/, /device\.hpp: .*rhi\/resource\.hpp/, /raysynapse-render -> RaySynapse::device/,
    /x\.def: .*graph\/hidden\.hpp/,
    /remove private implementation headers/]) assert.match(edges, rejection);
});

test('ARC-02/05: reject unknown owners, indirect escapes and cross-adapter calls', () => {
  const edges = guard([
    ['raysynapse/device/passes/fog.cpp', 'void fog() {}'],
    ['raysynapse/device/rogue/filter.cpp', 'void filter() {}'],
    [owner[0], '#include "../helper.hpp"\nvoid draw() { renamed(); }'],
    ['raysynapse/device/helper.hpp', 'void renamed() { vkCmdDraw(cmd, 3, 1, 0, 0); }'],
    ['raysynapse/device/webgpu/filter.cpp', '#include "../d3d12/pipeline.hpp"'],
    ['raysynapse/device/graph/immediate.cpp', 'void kick() { list->Dispatch(1,1,1); }'],
  ], [], [owner]).join('\n');
  for (const rejection of [/fog\.cpp: .*owner/, /rogue\/filter\.cpp: .*layer/, /helper\.hpp: .*vkCmdDraw/,
    /webgpu\/filter\.cpp: .*d3d12/, /immediate\.cpp: .*Dispatch/]) assert.match(edges, rejection);
});

test('ARC-02/05: a new stock operation reuses a command without adapter changes', () => {
  const operation = [
    ['raysynapse/device/rhi/list.hpp', 'struct List { void issue(); };'],
    ['raysynapse/device/graph/work.hpp', '#include "../rhi/list.hpp"'],
    ['raysynapse/device/vulkan/list.cpp', '#include "../rhi/list.hpp"\nvoid List::issue() { vkCmdDraw(cmd,3,1,0,0); }'],
  ];
  const native = { 'raysynapse/device/vulkan/list.cpp': { 'List::issue': 'vkCmdDraw' } };
  assert.deepEqual(guard(operation, [], [], native), []);
  const shared = [owner[0], '#include "../graph/work.hpp"\nvoid light(List& list) { list.issue(); }'];
  assert.deepEqual(guard([...operation, shared], [], [owner], native), []);
});

test('ARC-02: shared passes, graph and hardware interface do not ask which API or platform is built', () => {
  const check = (file, text) => guard([[file, text]], [], file === owner[0] ? [owner] : []).join('\n');
  for (const folder of ['passes/light.cpp', 'graph/order.hpp', 'rhi/list.hpp']) {
    const file = 'raysynapse/device/' + folder;
    for (const [macro, text] of [
      ['RAYSYNAPSE_VULKAN', '#ifdef RAYSYNAPSE_VULKAN\nint groups = 8;\n#endif'],
      ['RAYSYNAPSE_VULKAN', '#if DEBUG && \\\n  defined(RAYSYNAPSE_VULKAN)\n#endif'],
      ['RAYSYNAPSE_EXPERIMENTAL_VULKAN', '#if 0\n#elif RAYSYNAPSE_EXPERIMENTAL_VULKAN\n#endif'],
      ['RAYSYNAPSE_WEB_PROFILES', '#ifndef RAYSYNAPSE_WEB_PROFILES\n#endif'],
      ['__EMSCRIPTEN__', '#ifndef __EMSCRIPTEN__\n#endif'],
      ['_WIN32', '#if defined(_WIN32)\n#endif'],
      ['__linux__', '#ifdef __linux__\n#endif'],
      ['RAYSYNAPSE_VULKAN', 'inline constexpr bool native = RAYSYNAPSE_VULKAN;'],
    ]) assert.match(check(file, text), new RegExp('^ARC-02 ' + file + ': .*instead of testing ' + macro + '$', 'm'), text);
    // Test switches, comments and text do not count.
    assert.equal(check(file, '#ifdef RHI_TEST_FAILURES\n#endif\n' +
      '// RAYSYNAPSE_VULKAN\nconst char* text = "_WIN32"; int RAYSYNAPSE_WEBBING = 0;'), '');
  }
  assert.equal(check('raysynapse/device/vulkan/list.hpp', '#ifdef RAYSYNAPSE_VULKAN\n#endif'), '');
});

test('ARC-02: policy asks which platform is built only in the listed places', () => {
  for (const file of ['raysynapse/device/view.cpp', 'raysynapse/device/transport.cpp', 'raysynapse/device/clusters.hpp', 'raysynapse/device/fog.hpp',
    'raysynapse/render/renderer.hpp', 'raysynapse/render/input-file.hpp', 'raysynapse/device/upscaling/plan.cpp']) {
    const changed = new Map(files).set(file, (files.get(file) ?? '') + '\n#ifdef __EMSCRIPTEN__\nconstexpr int steps = 8;\n#endif\n');
    const problems = violations(changed);
    assert.ok(problems.length === 1 && problems[0].startsWith('ARC-02 ' + file + ': take a capability, a trait or an argument'), file + '\n' + problems.join('\n'));
  }
  // A removed place does not permit a new one.
  const hidden = 'raysynapse/device/hidden.hpp', without = files.get(hidden).replace('#ifdef __EMSCRIPTEN__', '#if 0');
  assert.deepEqual(violations(new Map(files).set(hidden, without)), ['ARC-02 ' + hidden + ': lower its number in platformPlaces to 0']);
  for (const [reason, places] of platformPlaces) assert.ok(reason.trim() && Object.keys(places).every(file => files.has('raysynapse/' + file)), reason);
});

test('ARC-02: an adapter takes the programs of the engine from the shared passes', () => {
  const problem = (file, text) => guard([['raysynapse/device/' + file, text]]).filter(line => line.startsWith('ARC-02')).join('\n');
  for (const [file, load] of [['d3d12/transport.cpp', name => `const Shader code(directory / "${name}.dxil");`],
    ['vulkan/transport-passes.cpp', name => `program(pipeline, "${name}", {});`], ['webgpu/transport.cpp', name => `shader(directory, "${name}");`],
    ['webgpu/fast.mjs', name => `await fetch('${name}.wgsl');`]])
    for (const name of ['fog-inject', 'bloom-down', 'contact-shadows', 'ambient-occlusion-horizon', 'reflect-trace', 'outline-ps', 'weather-drops',
      'cluster-pick', 'skin', 'hidden-draws', 'material-ps', 'fog-'])
      assert.ok(problem(file, load(name)).includes(`take the program ${name} from the shared pass`), file + ' ' + name);
  // Text, paths, labels and names supplied by the shared pass do not count.
  for (const text of ['const Shader code(directory / (std::string(desc.file) + ".dxil"));', 'label("fog and clouds");', '#include "fog-pass.hpp"',
    '// See "fog-inject".', 'why = "Stage cluster-pick again";', 'load(name + "-narrow.dxil");', 'limit("read-only-storage");'])
    assert.equal(problem('webgpu/transport.cpp', text), '', text);
  const device = 'raysynapse/device/vulkan/device.cpp', without = files.get(device).replaceAll('"forward-vs.spv"', 'vertex');
  assert.deepEqual(violations(new Map(files).set(device, without)), ['ARC-02 ' + device + ': remove forward-vs from adapterPrograms']);
  assert.ok(Object.keys(adapterPrograms).every(file => files.has('raysynapse/device/' + file)));
});

test('ARC-02: a shared step does not ask for an API by its name', () => {
  const check = (file, text) => guard([[file, text]], [], [[file, 'Lighting']]).join('\n');
  for (const file of ['raysynapse/device/passes/light-steps.hpp', 'raysynapse/device/passes/light.cpp', 'raysynapse/device/graph/order.hpp', 'raysynapse/device/rhi/list.hpp'])
    for (const [name, text] of [
      ['vulkan', 'template<Api api> void light() { if (api == vulkan) return; }'],
      ['vulkan', 'if constexpr (api == Api::vulkan) return;'],
      ['d3d12', 'const bool traced = (api & frame::d3d12) != 0;'],
      ['webgpu', 'switch (api) { case frame::Api::webgpu: return; default: break; }'],
      ['vulkanAgain', 'using enum frame::Api; constexpr auto late = vulkanAgain;'],
      ['captureLeads', 'if (api & frame::captureLeads) return;'],
    ]) assert.match(check(file, text), new RegExp('^ARC-02 ' + file + ': ask the adapter for a trait or a hook .*instead of testing for ' + name + '$', 'm'), text);
  // Passing the API on, comments and text are allowed. So are the order itself and an adapter that names its own API.
  const step = 'raysynapse/device/passes/light-steps.hpp';
  assert.equal(check(step, 'template<Api api> bool walk() { return record<api>(); }\n// See captureLeads. Vulkan runs vulkan first.\nconst char* text = "vulkan";'), '');
  assert.equal(check('raysynapse/device/passes/frame-order.hpp', 'if (api & captureLeads) return; auto steps = order<vulkan>;'), '');
  assert.equal(check('raysynapse/device/vulkan/list.hpp', 'void draw() { frame::record<frame::vulkan>(); }'), '');
});

test('ARC-05: a native command in shared code is told the shared way', () => {
  for (const command of ['vkCmdDispatch(cmd, 1, 1, 1)', 'list->Dispatch(1, 1, 1)', 'pass.DispatchWorkgroups(1)']) {
    const issue = guard([[owner[0], 'void light() { ' + command + '; }']], [], [owner]).join('\n');
    assert.match(issue, /ARC-05.*move (?:vkCmd)?Dispatch\w* behind a native adapter/);
    for (const [path] of issue.matchAll(/(?:raysynapse\/device\/)?rhi\/\w+\.hpp/g))
      assert.ok(files.has(path.startsWith('raysynapse/') ? path : 'raysynapse/device/' + path), path);
    assert.match(issue, /rhi\/compute\.hpp.*rhi\/effects\.hpp/);
  }
});

test('ARC-05: native classification follows the operation, count, scope and adapter source', () => {
  const path = 'raysynapse/device/d3d12/encode.hpp';
  const native = { [path]: { 'Light::record': 'Dispatch SetPipelineState' } };
  const body = 'list->Dispatch(1,1,1); list->SetPipelineState(pso);';
  const code = 'struct Light { void record() { ' + body + ' } };';
  const check = (text, file = path) => guard([[file, text]], [], [], native).join('\n');
  assert.equal(check(code), '');
  assert.equal(check('// c->Draw();\n' + code.replace('Dispatch', ' /* comment */ Dispatch\n')
    + '\nconst char* text = R"msg(list->Draw();)msg";'), '');
  assert.match(check(code.replace(body, body + ' list->Dispatch(2,2,2);')), /Light::record.*-Dispatch \+Dispatch\*2; \*2 counts the calls\)/);
  assert.match(check(code.replace('Dispatch', 'ExecuteIndirect')), /Light::record.*ExecuteIndirect/);
  assert.match(check(code.replace(body, 'auto call = &Alias::Dispatch; list->SetPipelineState(pso);')),
    /Light::record.*-Dispatch \+ref\.Dispatch/);
  assert.match(check(code.replace('record', 'moved')), /Light::moved.*Dispatch/);
  assert.match(check(code, 'raysynapse/device/d3d12/moved.hpp'), /moved.hpp.*Dispatch/);
  assert.match(check(''), /remove.*Dispatch|stale/);
  assert.match(guard([], [], [], native).join('\n'), /stale/);
  assert.match(guard([[owner[0], code]], [], [owner], { [owner[0]]: native[path] }).join('\n'), /move .*Dispatch/);
  assert.equal(check(code), '');
});

test('ARC-05: native references survive aliases, conditional constructors and JS property syntax', () => {
  const conditional = '#if DEBUG\nPass::Pass(int) {\n#else\nPass::Pass() {\n#endif\n}\n';
  for (const [file, text, expected] of [
    ['vulkan/copy.cpp', 'auto emit = &vkCmdCopyBuffer; emit(cmd);', /vkCmdCopyBuffer/],
    ['vulkan/copy.hpp', 'PFN_vkCmdDraw indirect{};', /PFN_vkCmdDraw/],
    ['vulkan/copy.cpp', 'ctx.rays.build(cmd, 1, &info, &ranges);', /pfn\.build/],
    ['d3d12/list.inl', 'using Alias = List; auto call = &Alias::ResourceBarrier;', /ResourceBarrier/],
    ['d3d12/list.cpp', 'auto& out = command; out.CopyTextureRegion(a,b);', /CopyTextureRegion/],
    ['webgpu/list.cpp', conditional + 'void Pass::run() { enc.DrawIndexed(3); }', /Pass::run.*DrawIndexed/],
    ['webgpu/list.cpp', 'EM_JS(void, submit_frame, (), { gpu.queue.submit([]); });', /submit_frame.*submit/],
    ['webgpu/list.mjs', 'const issue = pass["dispatchWorkgroups"].bind(pass);', /dispatchWorkgroups/],
    ['webgpu/list.js', 'const { drawIndexed: issue } = pass; issue(3);', /drawIndexed/],
    ['webgpu/list.cpp', 'void A::draw() { EM_ASM(gpu.queue.submit([])); }', /ARC-05.*braces/],
    ['webgpu/list.cpp', 'void A::draw() { MAIN_THREAD_EM_ASM("gpu.queue.submit([])"); }', /ARC-05.*braces/],
    ['webgpu/list.cpp', 'void A::draw() { EM_ASM_INT({ if (ready) pass.draw(3); return 1; }); }', /A::draw.*draw/],
    ['webgpu/list.cpp', 'EM_ASYNC_JS(void, submit_frame, (), { gpu.queue.submit([]); });', /submit_frame.*submit/],
    ['webgpu/list.cpp', 'void A::draw() { MAIN_THREAD_EM_ASM({ cmd.finish(); }); }', /A::draw.*finish/],
    ['webgpu/list.mjs', 'encoder?.copyBufferToTexture(a,b,c);', /copyBufferToTexture/],
  ]) {
    const errors = guard([['raysynapse/device/' + file, text]]).join('\n');
    assert.match(errors, expected, file + ' missed ' + text);
  }
  assert.deepEqual(guard([[owner[0], 'void run() { list.drawIndexed(3); queue.submit(); }']], [], [owner]), []);
});

test('ARC-01/05: moving native work behind another include or JS import still fails', () => {
  const issues = guard([
    ['raysynapse/device/d3d12/list.cpp', '#include <bridge/helper.hpp>'],
    ['raysynapse/bridge/helper.hpp', '#include "impl.ipp"\n#include "../device/vulkan/record.hpp"'],
    ['raysynapse/bridge/impl.ipp', 'void copy() { renamed->CopyResource(a,b); }'],
    ['raysynapse/device/vulkan/record.hpp', 'void record();'],
    ['raysynapse/device/webgpu/filter.mjs', 'import { record } from "../../bridge/pass.mjs";'],
    ['raysynapse/bridge/pass.mjs', 'export function record() { pass.draw(3); }'],
    [owner[0], '#define PASS "hidden.hpp"\n#include PASS'],
  ], [], [owner]).join('\n');
  assert.match(issues, /list\.cpp.*impl\.ipp.*CopyResource/);
  assert.match(issues, /list\.cpp.*vulkan\/record/);
  assert.match(issues, /filter\.mjs.*pass\.mjs.*draw/);
  assert.match(issues, /light\.cpp.*literal include/);
});

test('ARC-01/05: code in a file that this check never reads, and a header unit, still fail', () => {
  for (const ending of ['txt', 'md', 'html', 'in', 'py', 'slang'])
    assert.match(guard([['raysynapse/device/d3d12/list.cpp', '#include "sneak.' + ending + '"']]).join('\n'), /list\.cpp.*include sneak\./, ending);
  assert.match(guard([['raysynapse/device/graph/plan.hpp', 'import "../passes/bloom.hpp";'], ['raysynapse/device/passes/bloom.hpp', '']]).join('\n'), /ARC-01.*graph\/plan\.hpp/);
  assert.doesNotMatch(guard([['raysynapse/device/tests/shaders.cpp', '#include "../shaders/display.slang"']]).join('\n'), /display\.slang/);
});

test('ARC-05: adding a native command to each existing stock lowering fails independently', () => {
  const modified = new Map(files);
  for (const [source, statement] of [
    ['d3d12/effects.hpp', 'list->Dispatch(1,1,1);'],
    ['vulkan/effects.hpp', 'vkCmdDraw(cmd, 3, 1, 0, 0);'],
    ['webgpu/effects.hpp', 'encoder.Draw(3);'],
    ['webgpu/particles.mjs', 'pass.dispatchWorkgroups(1);'],
  ]) {
    const path = 'raysynapse/device/' + source;
    assert.ok(files.has(path));
    modified.set(path, files.get(path) + '\n' + statement);
  }
  const path = 'raysynapse/device/webgpu/map-scene.hpp';
  const commit = 'Module.mapRetirement.commit($0, false);';
  assert.ok(files.get(path).includes(commit));
  modified.set(path, files.get(path).replace(commit, 'Module.preinitializedWebGPUDevice.queue.submit([]); ' + commit));
  const issues = violations(modified);
  assert.ok(issues.some(issue => issue.includes(path) && issue.includes('+submit')));
  assert.equal(issues.length, 5, issues.join('\n'));
  for (const op of ['Dispatch', 'vkCmdDraw', 'Draw', 'dispatchWorkgroups'])
    assert.ok(issues.some(issue => issue.includes('ARC-05') && issue.includes(op)), op);
});

// Vulkan allows a pipeline only in render passes compatible with the one it was created for, which includes the
// dependencies. A mismatch is not visible in a picture, and a driver may reject the draw.
test('ARC-05: every Vulkan pass that draws only colour has the same dependencies', () => {
  const makers = 'raysynapse/device/vulkan/graphics.cpp';
  const faults = all => [...all].flatMap(([file, text]) => !file.startsWith('raysynapse/device/vulkan/') ? [] :
    text.split('vkCreateRenderPass').slice(0, -1).filter(made => file === makers
      ? !(/std::array dependencies\{reuse, drawn\};/.test(made) ||
          /auto ready = drawn;\s+if \(readDepth\) \{/.test(made) && /std::array dependencies\{reuse, ready\};/.test(made)) ||
        !/dependencyCount = uint32_t\(dependencies\.size\(\)\);/.test(made) || !/pDependencies = dependencies\.data\(\);/.test(made)
      : !/pDepthStencilAttachment = /.test(made)).map(() => file));
  assert.equal(files.get(makers).split('vkCreateRenderPass').length, 3, 'colorPass and overlayPass');
  assert.deepEqual(faults(files), [], 'make a pass without depth with colorPass or overlayPass');
  assert.deepEqual([...files].filter(([, text]) => /vkCmdNextSubpass|subpassCount = (?!1;)/.test(text)).map(([file]) => file), [],
    'a step cannot tell which part of a pass is open, so give each part a pass');
  const changed = (file, from, to) => {
    const text = files.get(file) ?? '';
    assert.ok(text.includes(from), from);
    return faults(new Map(files).set(file, text.replace(from, () => to)));
  };
  assert.deepEqual(changed(makers, 'dependencies{reuse, drawn}', 'dependencies{drawn}'), [makers]);
  assert.deepEqual(changed(makers, 'dependencies{reuse, ready}', 'dependencies{ready}'), [makers]);
  assert.deepEqual(changed(makers, 'pDependencies = dependencies.data();\n    return Pass::make(d, "Create Vulkan render pass"',
    'pDependencies = dependencies.data() + 1;\n    return Pass::make(d, "Create Vulkan render pass"'), [makers]);
  assert.deepEqual(changed('raysynapse/device/vulkan/scatter.cpp', 'subpass.pDepthStencilAttachment = &z;', ''), ['raysynapse/device/vulkan/scatter.cpp']);
  assert.deepEqual(faults([['raysynapse/device/vulkan/glow.cpp', 'Pass::make(d, "Glow", vkCreateRenderPass, &info);']]), ['raysynapse/device/vulkan/glow.cpp']);
});

// Finds arrays of bound resources that initialize only some of their elements, or whose size cannot be counted here.
function partlyFilled(text) {
  const code = text.replace(/\/\/[^\n]*/g, ''), found = [];
  // From an opening bracket: the parts between the commas of its level, and the position after its end.
  const parts = (at, angles) => {
    const list = [''];
    let depth = 0;
    for (let i = at; i < code.length; ++i) {
      const c = code[i], open = angles ? '<({[' : '({[', close = angles ? '>)}]' : ')}]';
      if (close.includes(c) && --depth === 0) return [list.map(part => part.trim()).filter(Boolean), i + 1];
      if (c === ',' && depth === 1) list.push('');
      else if (depth) list[list.length - 1] += c;
      if (open.includes(c)) ++depth;
    }
    return [[], code.length];
  };
  const check = (count, at, name) => {
    let [given] = parts(at);
    if (given.length === 1 && /^\{[^]*\}$/.test(given[0])) given = parts(code.indexOf('{', at + 1))[0]; // Double braces.
    if (given.length && given.length !== Number(count)) found.push(name);
  };
  for (const match of code.matchAll(/std::array</g)) {
    const [type, end] = parts(match.index + match[0].length - 1, true);
    if (type.length !== 2 || !/(^|::|\s)(Source|Bound|Lent)$/.test(type[0])) continue;
    const after = /^\s*(\w*)\s*(=\s*)?([{(])/.exec(code.slice(end));
    if (!after) continue;
    const at = end + after[0].length - 1;
    if (after[3] === '{') check(type[1], at, after[1]);
    else { // A function that returns an array.
      const body = /^[\s\w]*\{/.exec(code.slice(parts(at)[1]));
      if (!body) continue;
      const from = parts(at)[1] + body[0].length - 1, to = parts(from)[1];
      for (const back of code.slice(from, to).matchAll(/\breturn\s*\{/g)) check(type[1], from + back.index + back[0].length - 1, after[1]);
    }
  }
  return found;
}

test('ARC-06: an array of what a pass binds gets all of its elements or starts empty', () => {
  // GCC 15.2 leaves the remaining elements without their default values. If a source owns memory, as in the tests, its
  // destructor then crashes.
  const bad = [...files].filter(([file]) => file.startsWith('raysynapse/device/')).flatMap(([file, text]) => partlyFilled(text).map(name => file + ': ' + name));
  assert.deepEqual(bad, [], 'start with {} and fill it then, or let std::array count its elements');
  assert.ok(files.has('raysynapse/device/passes/ambient-occlusion.hpp') && files.has('raysynapse/device/tests/passes/recorded.hpp'));
  for (const code of ['std::array<Bound, 6> some{in.frame, in.light.source, in.clouds};', 'std::array<Source, 1 + unsigned(Resource::count)> some{constants};',
    'std::array<Source, std::tuple_size_v<decltype(detail::Slots::all)>> some{constants};',
    'std::array<Source, 4 + Most::pictures> some{gpu.write(constants, std::as_bytes(std::span(&frame, 1)), false),\n  in.scene};',
    'std::array<typename Gpu::Lent, 3> some = {{{a, true}, {b}}};', 'const std::array<Recorded::Source, 2> some{{{trees}}};',
    'std::array<Source, 2> some(Gpu& gpu) const { return {gpu.source(one)}; }'])
    assert.deepEqual(partlyFilled(code), ['some'], code);
  for (const code of ['std::array<Bound, 9> some{};', 'std::array<Source, 3> some{{{a}, {b}, {c}}};', 'std::array<const Lent*, 5> some{&in.surface};',
    'std::array<Source, 2> some(const Gpu& gpu) { return {gpu.source(one), gpu.part(two, 0, 4)}; }', 'std::array some{a, b};', 'std::array<Source, most> some;'])
    assert.deepEqual(partlyFilled(code), [], code);
});

test('ARC-02/05: only shared submission can publish a view and only the adapter can log a browser warning', () => {
  for (const api of ['webgpu', 'd3d12', 'vulkan']) {
    const path = 'raysynapse/device/' + api + '/transport.cpp';
    for (const code of ['bool Pipeline::submit() {}', 'activeSky.lightAge = 0;', 'activeLayer = layer;',
      'activeFocus = FocusTechnique::layered;', 'activeReflection.active = true;', 'activeTraced = true;',
      'activeTraced |= traced;', 'const auto before = std::exchange(activeFocus, FocusTechnique::none);', 'std::swap(activeRaster, other);',
      'activeViews[slot] = view;', 'activeReflection.levels[0].size += 1;', 'surfaceBytes = 4096;', '++view.history.frames;', 'history->frames++;'])
      assert.match(guard([[path, code]]).join('\n'), /ARC-02.*publish camera results/, code);
    assert.doesNotMatch(guard([[path, 'if (activeTraced == traced || activeDiffuseBytes >= 4 || !history.frames) return surfaceBytes;']]).join('\n'), /ARC-02/);
  }
  for (const macro of ['EM_ASM_INT', 'EM_ASM_PTR', 'MAIN_THREAD_EM_ASM_DOUBLE', 'MAIN_THREAD_ASYNC_EM_ASM']) {
    const input = 'void run() { ' + macro + '({ return currentSize(); }); }';
    const failure = guard([['raysynapse/device/view.cpp', input]]).join('\n');
    assert.match(failure, /ARC-05.*EM_ASM/);
  }
  const warn = guard([['raysynapse/device/transport.cpp', '#include <emscripten/emscripten.h>\nvoid warn() { emscripten_log(1, "warn"); }']]).join('\n');
  assert.match(warn, /ARC-05.*native include/);
  assert.match(warn, /ARC-05.*emscripten_log/);
});

test('ARC-02: a public call that every API answers alike has one body, which only the three adapters include', () => {
  const home = 'raysynapse/device/pipeline-calls.hpp';
  const adapters = ['d3d12', 'vulkan', 'webgpu'].map(api => 'raysynapse/device/' + api + '/transport.cpp');
  const bodies = text => [...text.replace(/\/\/[^\n]*/g, '').matchAll(/^[^\n{};]*?\bPipeline::(~?\w+)\([^;{}]*\)[\w\s]*(?:\{|try\b|=\s*default)/gm)].map(match => match[1]);
  const shared = new Set(bodies(files.get(home)));
  const faults = all => [...all].flatMap(([file, text]) => [
    ...(/#include\s+"[^"]*pipeline-calls\.hpp"/.test(text) !== adapters.includes(file) ? [file + ' includes'] : []),
    ...(file === home ? [] : bodies(text).filter(name => shared.has(name)).map(name => file + ' repeats ' + name)),
  ]);
  const code = [...files].filter(([file]) => /^raysynapse\/.*\.(?:cpp|hpp|inl)$/.test(file));
  assert.ok(shared.size >= 35 && shared.has('~Pipeline') && shared.has('pollField'), 'Find the bodies of the shared calls');
  assert.deepEqual(faults(code), []);
  // The same check finds a repeated body, an adapter without the include and a fourth file with it.
  const changed = (file, edit) => faults(code.map(([path, text]) => [path, path === file ? edit(text) : text]));
  for (const file of adapters) {
    assert.deepEqual(changed(file, text => text + '\nDeviceLimits Pipeline::limits() const noexcept {\n    return impl_->limits;\n}\n'), [file + ' repeats limits']);
    assert.deepEqual(changed(file, text => text + '\nvoid Pipeline::presentTargets(const Hud& hud, glm::vec4 clear) try {\n}'), [file + ' repeats presentTargets']);
    assert.deepEqual(changed(file, text => text.replace('#include "../pipeline-calls.hpp"', '')), [file + ' includes']);
  }
  assert.deepEqual(changed('raysynapse/device/view.cpp', text => '#include "pipeline-calls.hpp"\n' + text), ['raysynapse/device/view.cpp includes']);
});

test('ARC-02: one set names every shared effect, all three devices hold it and none has a second copy', () => {
  const home = 'raysynapse/device/passes/effect-set.hpp';
  const parts = new Map([...files.get(home).matchAll(/^template <[^\n]*struct (SceneEffects|ViewEffects) \{\n([^]*?)^\};/gm)].map(([, name, body]) => [name, body.trimEnd().split('\n')]));
  assert.deepEqual([...parts.keys()], ['SceneEffects', 'ViewEffects']);
  const members = [...parts.values()].flat().map(line => {
    const member = /^    (?:std::unique_ptr<)?(?:passes::\w+::)?(\w+)(?:<Context>)?>? (\w+); +\/\/ [A-Z].*\.$/.exec(line);
    assert.ok(member, 'One effect and one sentence in a line, no logic: ' + line);
    return member.slice(1);
  });
  for (const name of ['picks', 'hiding', 'skins', 'field', 'contacts', 'fog', 'volumes', 'scatter', 'sceneCopy', 'mapping', 'focus', 'outlines', 'hudPass'])
    assert.ok(members.some(member => member[1] === name), name);
  const holders = [
    ['d3d12/transport.cpp', /^struct Pipeline::Impl : d3d12::Card, passes::EffectSet<d3d12::EffectContext> \{$/m],
    ['webgpu/transport.cpp', /^struct Pipeline::Impl final : MapScene, passes::EffectSet<webgpu::EffectContext, webgpu::ClusterPass> \{$/m],
    ['vulkan/transport.cpp', /^struct Pipeline::Impl : vk::Card, vk::SceneEffects \{$/m],
    ['vulkan/scene-effects.hpp', /^struct SceneEffects : passes::SceneEffects<EffectContext, std::unique_ptr<ClusterPass>> \{\};$/m],
    ['vulkan/transport-passes.cpp', /^struct TransportPasses::State : passes::ViewEffects<EffectContext> \{$/m],
  ];
  const types = members.map(([type]) => type).filter(type => !['Clusters', 'MemoryWait'].includes(type)).join('|');
  const copy = new RegExp(`\\b(?:${types})<(?:\\w+::)*EffectContext>>? \\w+(?:;|\\{)`);
  // Device and the BendPass of a host work without a Pipeline and own their effects.
  const faults = all => [
    ...holders.filter(([file, holds]) => !holds.test(all.get('raysynapse/device/' + file))).map(([file]) => file + ' lacks the set'),
    ...[...all].filter(([file, text]) => /^raysynapse\/device\/(?:d3d12|vulkan|webgpu)\/(?!.*tests?\b|(?:bend|device)\.cpp$)[^]*\.[ch]pp$/.test(file) && copy.test(text)).map(([file]) => file + ' has a copy'),
  ];
  assert.deepEqual(faults(files), []);
  const changed = (file, edit) => faults(new Map([...files, [file, edit(files.get(file))]]));
  assert.deepEqual(changed('raysynapse/device/webgpu/transport.cpp', text => text + '\n    passes::fog::VolumePass<webgpu::EffectContext> fog;\n'), ['raysynapse/device/webgpu/transport.cpp has a copy']);
  assert.deepEqual(changed('raysynapse/device/vulkan/field.hpp', text => text + '\n    std::unique_ptr<passes::resolve::HostResolve<EffectContext>> own;\n'), ['raysynapse/device/vulkan/field.hpp has a copy']);
  assert.deepEqual(changed('raysynapse/device/d3d12/transport.cpp', text => text.replace(', passes::EffectSet<d3d12::EffectContext>', '')), ['d3d12/transport.cpp lacks the set']);
});

test('ARC-02: a view that goes away releases every effect of the set that keeps something for it', () => {
  const home = 'raysynapse/device/passes/effect-set.hpp';
  const headers = [...files].filter(([file]) => /^raysynapse\/device\/passes\/[^/]+\.hpp$/.test(file)).map(([, text]) => text);
  const body = name => headers.map(text => new RegExp(`^(?:class|struct) ${name} (?:final )?\\{\\n([^]*?)^\\};`, 'm').exec(text)?.[1]).find(Boolean);
  const members = text => [.../struct ViewEffects \{\n([^]*?)^\};/m.exec(text)[1].matchAll(/^ +(?:passes::\w+::)?(\w+)<Context> (\w+);/gm)];
  const list = text => [.../ void releaseView\([^]*?\breleased\(view, ([^;]*), more\.\.\.\);/.exec(text)[1].matchAll(/\bset\.(\w+)/g)].map(([, name]) => name);
  // An effect with release(view) keeps images or tables for each view, so releaseView() has to list it.
  const missing = text => members(text).filter(([, type, name]) => {
    const own = body(type);
    assert.ok(own, 'Where is ' + type);
    return /^    void release\(unsigned \w+\)/m.test(own) && !list(text).includes(name);
  }).map(([, , name]) => name);
  const text = files.get(home);
  assert.deepEqual(missing(text), []);
  for (const name of ['lightPoints', 'contacts', 'occlusion', 'fog', 'volumes', 'scatter', 'sceneCopy', 'focus', 'outlines'])
    assert.deepEqual(missing(text.replace(` set.${name},`, '')), [name]);
  const added = text.replace(/struct ViewEffects \{\n/, '$&    passes::scatter::ScatterPass<Context> another; // One more.\n');
  assert.deepEqual(missing(added), ['another']);
});

// Effects outside of the set, such as reflections, rays and painted pictures, are not covered.
test('ARC-02: every device tells each shared effect which view it sent and which it gave up', () => {
  const headers = [...files].filter(([file]) => /^raysynapse\/device\/passes\/[^/]+\.hpp$/.test(file)).map(([, text]) => text);
  const body = name => headers.map(text => new RegExp(`^(?:class|struct) ${name} (?:final )?\\{\\n([^]*?)^\\};`, 'm').exec(text)?.[1]).find(Boolean);
  const members = text => [...text.matchAll(/^ +(?:std::unique_ptr<)?(?:passes::(\w+)::)?(\w+)(?:<Context>)?>? (\w+); +\/\/ /gm)].map(match => match.slice(1));
  // Each adapter creates these two itself, so they are not part of the set.
  const beside = [['sky', 'OpenSky', 'openSky'], ['weather', 'Falling', 'falling']];
  // The calls that an effect needs: its own, and those of a Pending that it fills for a view.
  const wants = text => [...members(text), ...beside].flatMap(([space, type, name]) => {
    const own = body(type === 'Clusters' ? 'ClusterPass' : type);
    assert.ok(own, 'Where is ' + type);
    return [
      ...(/^    void submitted\(/m.test(own) ? [[name, 'submitted']] : []),
      // A plan() that begins with lost() needs no separate call.
      ...(/^    void lost\(/m.test(own) && !/^    void plan\([^;{]*\{\n +lost\(\);/m.test(own) ? [[name, 'lost']] : []),
      ...(/\bPending& \w+/.test(own) ? [[name, 'pending', space]] : []),
    ];
  });
  const cut = (text, from, to) => text.slice(text.indexOf(from), text.indexOf(to));
  // The code that records a view, and names that differ in an adapter: a wrapper of an effect or a pointer to it.
  const devices = {
    'd3d12/transport.cpp': [text => cut(text, 'bool record(const Packet&', 'Pipeline::Pipeline('), {}],
    'webgpu/transport.cpp': [text => cut(text, 'bool record(const Packet&', 'MORE_COPIES'), {}],
    'vulkan/transport-passes.cpp': [text => cut(text, 'void TransportPasses::render(', 'void TransportPasses::present('),
      { mapping: 'finishing', picks: 'pool', openSky: 'opened' }],
  };
  const plain = file => files.get('raysynapse/device/' + file).replace(/\/\/[^\n]*/g, '');
  const missing = (file, set, text = plain(file)) => {
    const [view, names] = devices[file], record = view(text);
    const list = (code, call) => [...code.matchAll(new RegExp(`\\b${call}\\(([^;]+)\\);`, 'g'))].map(match => match[1]).join(', ');
    const heard = (code, call, name) => new RegExp(`\\b${name}\\b`).test(list(code, 'passes::' + call)) || new RegExp(`\\b${name}(?:\\.|->)${call}\\(`).test(code);
    // WebGPU gives some effects to a Recording, which forwards both calls.
    const recorded = name => new RegExp(`\\b${name}\\b`).test(list(record, 'passes::weather::Recording weatherRecording'));
    return wants(set).filter(([name, call, space]) => {
      const own = names[name] ?? name;
      if (call === 'submitted')
        return !heard(record, call, own) && !(recorded(own) && heard(record, call, 'weatherRecording'));
      if (call === 'lost') // Direct3D 12 calls it outside of the function that records.
        return !heard(text, call, own) && !recorded(own);
      const pending = new RegExp(`\\bpasses::${space}::Pending (\\w+);`).exec(record)?.[1];
      return !pending || !heard(record, 'submitted', pending);
    }).map(([name, call]) => `${name} ${call}`);
  };
  const set = files.get('raysynapse/device/passes/effect-set.hpp');
  assert.deepEqual(wants(set).map(([name, call]) => `${name} ${call}`), ['picks submitted', 'field submitted', 'lightBuffer submitted',
    'occlusion submitted', 'air lost', 'fog pending', 'volumes pending', 'mapping submitted', 'hudPass submitted', 'openSky submitted', 'falling lost']);
  const added = set.replace(/struct ViewEffects \{\n/, '$&    passes::output::HudPass<Context> another; // One more.\n    passes::weather::AirVolume<Context> more; // And one.\n');
  for (const [file, [view, names]] of Object.entries(devices)) {
    assert.deepEqual(missing(file, set), [], file);
    // The same check finds each name that an adapter omits, and a new effect in the set.
    const text = plain(file), record = view(text);
    for (const [name, call, space] of wants(set)) {
      const own = call === 'pending' ? new RegExp(`\\bpasses::${space}::Pending (\\w+);`).exec(record)[1] : names[name] ?? name;
      const left = text.replace(/\b(?:passes::(?:submitted|lost)|passes::weather::Recording weatherRecording)\([^;]+\);/g, calls => calls.replace(new RegExp(`\\b${own}\\b`, 'g'), 'other'))
        .replace(new RegExp(`\\b${own}(?=(?:\\.|->)(?:submitted|lost)\\()`, 'g'), 'other');
      assert.deepEqual(missing(file, set, left), [`${name} ${call}`], `${file} without ${name}`);
    }
    assert.deepEqual(missing(file, added), ['another submitted', 'more lost'], file);
  }
  const web = plain('webgpu/transport.cpp').replace('fogWork, weatherRecording)', 'fogWork)');
  assert.deepEqual(missing('webgpu/transport.cpp', set, web), ['openSky submitted']);
});

test('ARC-02: one plan says which effects a pipeline has, and every device follows it', () => {
  const words = 'This device allows too few resources for a compute shader';
  const faults = all => [
    ...['d3d12/transport.cpp', 'webgpu/transport.cpp', 'vulkan/transport.cpp', 'vulkan/transport-passes.cpp']
      .filter(file => !all.get('raysynapse/device/' + file).includes('= passes::effects::plan(quality, {')).map(file => file + ' makes a choice of its own'),
    ...[...all].filter(([file, text]) => file.startsWith('raysynapse/device/') && !/tests?\b/.test(file) && file !== 'raysynapse/device/effect-plan.cpp' && text.includes(words)).map(([file]) => file + ' repeats a reason'),
  ];
  assert.deepEqual(faults(files), []);
  assert.ok(files.get('raysynapse/device/effect-plan.cpp').includes(words));
  // The rules depend on capabilities, never on the graphics API.
  assert.doesNotMatch(files.get('raysynapse/device/effect-plan.cpp') + files.get('raysynapse/device/passes/effect-plan.hpp'), /d3d12|Direct3D|vulkan|webgpu|__EMSCRIPTEN__|_WIN32|RAYSYNAPSE_VULKAN/i);
  const repeated = new Map([...files, ['raysynapse/device/webgpu/clusters.hpp', files.get('raysynapse/device/webgpu/clusters.hpp') + `\n// "${words}"\n`]]);
  assert.deepEqual(faults(repeated), ['raysynapse/device/webgpu/clusters.hpp repeats a reason']);
});

test('ARC-05: each native file states its reason, its shared owner, its tests and when to look again', () => {
  const inspect = records => violations(files, exceptions, undefined, undefined, records).join('\n');
  const change = (index, edit) => groups.map((group, at) => at === index ? { ...group, ...edit } : group);
  assert.equal(inspect(groups), '');
  for (const [edit, expected] of [
    [{ native: ' ' }, /supply a reason/], [{ review: '' }, /review trigger/], [{ tests: [] }, /tests/],
    [{ owner: ['raysynapse/device/passes/absent.hpp'] }, /shared owner.*absent/],
    [{ owner: ['raysynapse/device/d3d12/context.hpp'] }, /shared owner.*context/],
    [{ tests: ['raysynapse/device/absent-tests.cpp'] }, /test that exists.*absent/],
    [{ tests: ['raysynapse/device/passes/focus.hpp'] }, /test that exists.*focus/],
    [{ files: groups[0].files.slice(1) }, /context\.cpp: say in tools\/architecture-groups\.json/],
    [{ files: [...groups[0].files, 'd3d12/retired.cpp'] }, /retired\.cpp: remove the stale entry/],
    [{ files: [...groups[0].files, groups[1].files[0]] }, /one native group/],
  ]) assert.match(inspect(change(0, edit)), expected, JSON.stringify(edit).slice(0, 80));
});

test('ARC-05: a change that registers its own native operation is listed for the reviewer', () => {
  const before = { 'a.cpp': { draw: 'Draw SetPipeline*2', old: 'Copy' } };
  assert.deepEqual(nativeAdditions(before, { 'a.cpp': { draw: 'Draw SetPipeline' } }), []);
  assert.deepEqual(nativeAdditions(before, { 'a.cpp': { draw: 'Dispatch Draw*3 SetPipeline*2', fresh: 'End' }, 'b.cpp': { run: 'Draw' } }),
    ['a.cpp draw: Dispatch Draw*2', 'a.cpp fresh: End', 'b.cpp run: Draw']);
  const ci = read('.github/workflows/ci.yml');
  assert.match(ci, /architecture\.mjs --native out\/accepted\/tools\/architecture-native\.json/);
});

// CI compares with the accepted revision and checks out only the files of it that the workflow lists.
test('ARC-08: the accepted checker loads from the files that CI keeps of it', async () => {
  const list = read('.github/workflows/ci.yml').match(/path: out\/accepted\n\s+sparse-checkout: \|\n((?: {12}\S+\n)+)/)[1].trim().split(/\s+/);
  const folder = mkdtempSync(join(tmpdir(), 'accepted-'));
  try {
    for (const file of list) cpSync(resolve(import.meta.dirname, '..', file), join(folder, file));
    const accepted = await import(pathToFileURL(join(folder, 'tools/architecture.mjs')));
    assert.deepEqual(accepted.additions(accepted.exceptions, exceptions), []);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

test('ARC-02/05: no file outside the adapters hides a command, a pasted name or an unread extension', () => {
  const check = (file, text, owners = []) => guard([[file, text]], [], owners).join('\n');
  assert.match(check('raysynapse/effects/kick.cpp', 'void kick() { vkCmdDispatch(cmd, 1, 1, 1); }'), /ARC-05.*vkCmdDispatch/);
  assert.match(check('raysynapse/sound/copy.hpp', 'void copy(ID3D12GraphicsCommandList& list);'), /ARC-05.*ID3D12/);
  assert.match(check('raysynapse/input/page.mjs', 'const adapter = navigator.gpu;'), /ARC-05.*navigator/);
  assert.equal(check('raysynapse/input/keys.cpp', '// ID3D12Device\nconst char* text = "vkCmdDraw"; int key = VK_LSHIFT;'), '');
  assert.match(check(owner[0], '#define KICK(n) list->Dis##n(1, 1, 1)', [owner]), /ARC-05.*pasting/);
  assert.match(check('raysynapse/device/vulkan/fast.hpp', '#define CALL(n) vkCmd##n(cmd)'), /ARC-05.*pasting/);
  assert.match(check('raysynapse/device/vulkan/hidden.h++', ''), /ARC-05.*extension/);
  assert.match(guard([], [], [owner]).join('\n'), /ARC-02.*light\.cpp: remove the stale pass owner/);
});

test('ARC-04/05: the borrowed frame contract permits declarations but no new native calls', () => {
  const entry = exceptions.find(e => e.symbol === 'LastPass::Frame');
  const code = files.get(entry.file);
  const check = body => guard([[entry.file, body], [entry.test, files.get(entry.test)]], [entry]);
  assert.deepEqual(check(code), []);
  assert.match(check(code + '\nstruct Leak { VkQueue queue = VK_NULL_HANDLE; };').join('\n'), /ARC-05.*VkQueue/);
  assert.match(check(code + '\nvoid flush() { vkQueueWaitIdle(queue); }').join('\n'), /ARC-05.*vkQueueWaitIdle/);
});

test('ARC-04: the borrowed frame has a failing panel test on each API', () => {
  const row = read('ARCHITECTURE.md').split('\n').find(line => line.startsWith('| ARC-04, ARC-05 |'));
  for (const api of ['D3D12', 'Vulkan', 'WebGPU']) {
    const file = row.match(new RegExp('\\[' + api + '\\]\\(([^)]+)\\)'))?.[1];
    assert.ok(file, 'Name the ' + api + ' test of LastPass');
    const code = read(file);
    assert.match(code, /:\s*(?:public\s+)?gpu::LastPass\b/, file);
    assert.match(code, /\bthrow\b/, file);
  }
  assert.ok(row.includes('(' + exceptions.find(e => e.symbol === 'LastPass::Frame').test + ')'));
});

test('ARC-08: reject broadened, unowned, expired and obsolete exceptions, allow removals', () => {
  const original = exceptions[0];
  const broad = { ...original, symbol: '*' };
  assert.deepEqual(additions(exceptions, exceptions.slice(1)), []);
  assert.equal(additions(exceptions, [broad]).length, 1);
  assert.equal(additions(exceptions, [{ ...original, safety: 'any' }]).length, 1);
  const pair = [original.file, original.test].map(path => [path, files.get(path)]);
  const review = change => guard(pair, [{ ...original, ...change }]).join('\n');
  assert.match(review(broad), /unregistered/);
  assert.match(review({ owner: '' }), /owner/);
  assert.match(review({ test: 'raysynapse/device/absent-tests.cpp' }), /test/);
  assert.match(review({ expires: '2000-01-01' }), /expired/);
  assert.match(review({ symbol: 'retired' }), /stale/);
});

test('ARC-02: the heap of Direct3D 12 is measured with every shared effect that makes tables', () => {
  const effects = [...files].filter(([file, text]) => /^raysynapse\/device\/passes\/.*\.hpp$/.test(file) &&
    /\bLiveTables<Gpu>|\bgpu\.tables\(/.test(text));
  assert.ok(effects.length >= 15, `Only ${effects.length} shared effects make tables`);
  // The sum creates an effect directly or through another one that contains it.
  const missing = sum => {
    const held = (text, device) => effects.filter(([, code]) =>
      [...code.matchAll(/template<rhi::EffectDevice Gpu>\s+class (\w+)/g)].some(([, name]) => new RegExp(`\\b${name}<${device}>`).test(text)));
    const counted = new Set(held(sum, 'Recorded'));
    for (const [, code] of counted) held(code, 'Gpu').forEach(effect => counted.add(effect));
    return effects.filter(effect => !counted.has(effect)).map(([file]) => file.split('/').at(-1));
  };
  const sum = read('raysynapse/device/tests/passes/tables-tests.cpp');
  assert.deepEqual(missing(sum), [], 'Add the tables of these effects to tables-tests.cpp');
  assert.deepEqual(missing(sum.replaceAll('FocusPass<Recorded>', '')), ['focus.hpp']);
  assert.deepEqual(missing(sum.replaceAll('OpenSky<Recorded>', '')), ['open-sky.hpp', 'sky-graph.hpp']);
});

// The tests of each shared pass cover its bindings, dispatch counts and repeated levels. The tests from here on reject a
// second implementation in an adapter, even if its output matches.
test('ARC-02/03/07: all three devices record the layered blur with the shared pass', () => {
  assert.ok(files.has('raysynapse/device/tests/passes/focus-tests.cpp'));
  const changed = new Map(files);
  const expected = [];
  for (const [file, legacy] of [
    ['d3d12/transport.cpp', 'const Shader gather(directory / "focus-gather.dxil");'],
    ['webgpu/transport.cpp', 'const auto gather = shader(directory, "focus-gather");'],
    ['vulkan/output.cpp', 'const auto gather = load("focus-gather");'],
  ]) {
    const path = 'raysynapse/device/' + file;
    const source = files.get(path);
    assert.match(source, /\bfocus\.prepare\(/, 'The shared pass has no memory in ' + file);
    changed.set(path, source + '\n' + legacy);
    expected.push(path);
  }
  assert.match(files.get('raysynapse/device/passes/picture-steps.hpp'), /\bfocus\.record\(/, 'The way to the screen leaves out the lens');
  assert.ok(!violations(files).some(reason => reason.includes('layered blur')));
  const problems = violations(changed);
  for (const path of expected)
    assert.ok(problems.some(reason => reason.includes(path) && reason.includes('layered blur')));
});

test('ARC-02/07: all three devices spread the skin light with the shared pass', () => {
  assert.ok(files.has('raysynapse/device/tests/passes/scatter-tests.cpp'));
  const changed = new Map(files);
  const expected = [];
  for (const [file, legacy] of [
    ['d3d12/transport.cpp', 'const Shader vs(directory / "scatter-vs.dxil");'],
    ['webgpu/transport.cpp', 'const auto halve = shader(directory, "scatter-halve-ps");'],
    ['vulkan/transport-passes.cpp', 'const auto gather = load("scatter-gather-ps");'],
  ]) {
    const path = 'raysynapse/device/' + file;
    const source = files.get(path);
    // The scene draws into the images of the pass, and one step of the shared body records both.
    const reserves = source.indexOf('scatter.reserve('), draws = source.indexOf('fo::record<fo::');
    assert.ok(reserves > 0 && draws > reserves, 'The shared pass records nothing in ' + file);
    if (file !== 'vulkan/transport-passes.cpp') // There the framebuffer holds them.
      assert.match(source, /scatter\.lit\(outputSlot\)[\s\S]*scatter\.pigment\(outputSlot\)/, 'The scene draws somewhere else in ' + file);
    changed.set(path, source + '\n' + legacy);
    expected.push(path);
  }
  assert.match(files.get('raysynapse/device/passes/frame-steps.hpp'), /scene::skin\([^;]*\beffects\.parts\.scatter, /);
  const refusal = 'spread the skin light with the shared pass';
  assert.ok(!violations(files).some(reason => reason.includes(refusal)));
  const problems = violations(changed);
  for (const path of expected)
    assert.ok(problems.some(reason => reason.includes(path) && reason.includes(refusal)));
});

test('ARC-02/07: all three devices step, light and draw the smoke with the shared pass', () => {
  assert.ok(files.has('raysynapse/device/tests/passes/smoke-tests.cpp'));
  const changed = new Map(files);
  const expected = [];
  for (const [file, legacy] of [
    ['d3d12/transport.cpp', 'const Shader cs(directory / "volume-advect.dxil");'],
    ['d3d12/pipeline.cpp', 'const Shader vs(directory / "volume-vs.dxil");'],
    ['webgpu/transport.cpp', 'light = compute(lightLayout, pages ? "volume-light-pages" : "volume-light", "lightMain");'],
    ['webgpu/reflections.hpp', 'joinState = screen(joinLayout, "volume-join4", "psJoin");'],
    ['vulkan/transport-passes.cpp', 'program(settle, "settle", {{13, uniform, cs}});'],
    ['vulkan/graphics.cpp', 'screen(streak, "volume-spark-ps");'],
  ]) {
    const path = 'raysynapse/device/' + file;
    changed.set(path, files.get(path) + '\n' + legacy);
    expected.push(path);
  }
  for (const file of ['d3d12/transport.cpp', 'webgpu/transport.cpp', 'vulkan/transport-passes.cpp']) {
    const source = files.get('raysynapse/device/' + file);
    const reserves = source.search(/\bvolumes\.reserve\(/);
    assert.ok(reserves > 0 && source.indexOf('fo::record<fo::') > reserves, 'The shared pass misses a step in ' + file);
  }
  const frame = files.get('raysynapse/device/passes/frame-steps.hpp');
  const calls = ['scene::smoke(', 'scene::smokeLight(', 'scene::gas('].map(call => frame.indexOf(call));
  assert.ok(calls[0] > 0 && calls.every((at, i) => !i || at > calls[i - 1]), 'The shared body misses a step');
  const refusal = 'step, light and draw the smoke with the shared pass';
  assert.ok(!violations(files).some(reason => reason.includes(refusal)));
  const problems = violations(changed);
  for (const path of expected)
    assert.ok(problems.some(reason => reason.includes(path) && reason.includes(refusal)), path);
});

test('ARC-02/07: all three devices resolve the camera with the shared pass', () => {
  assert.ok(files.has('raysynapse/device/tests/passes/resolve-tests.cpp'));
  const changed = new Map(files);
  const expected = [];
  for (const [file, holder, legacy] of [
    ['d3d12/transport.cpp', /std::shared_ptr<passes::resolve::ResolvePass<EffectContext>> post;/, 'const Shader ps(directory / ("thin-" + samples + ".dxil"));'],
    ['webgpu/transport.cpp', /passes::resolve::ResolvePass<webgpu::EffectContext> post;/, 'const auto pixel = load(four ? "resolve4-ps" : "resolve-ps");'],
    ['vulkan/transport-passes.cpp', /passes::resolve::ResolvePass<EffectContext> post;/, 'const auto pixel = load(prefix + "temporal-resolve-ps");'],
  ]) {
    const path = 'raysynapse/device/' + file;
    const source = files.get(path);
    assert.match(source, holder, 'Missing shared pass in ' + file);
    assert.match(source, /po::picture\([^]*\.stock = &?(?:\w+\.)?post\b[^]*\.thin = \[&\] \{[^]*?scene::foreground\(/, 'The shared pass records nothing in ' + file);
    changed.set(path, source + '\n' + legacy);
    expected.push(path);
  }
  // The thin foreground is composited over the resolved picture, after the scene has drawn it.
  const way = files.get('raysynapse/device/passes/picture-steps.hpp');
  const resolves = way.indexOf('stock->record('), draws = way.indexOf('on.thin()'), lays = way.indexOf('stock->foreground(');
  assert.ok(resolves > 0 && draws > resolves && lays > draws, 'The way to the screen has another order');
  const refusal = 'resolve the camera and lay its thin foreground';
  assert.ok(!violations(files).some(reason => reason.includes(refusal)));
  const problems = violations(changed);
  for (const path of expected)
    assert.ok(problems.some(reason => reason.includes(path) && reason.includes(refusal)), path);
});

test('ARC-02/07: all three devices fill the pictures around an upscaler with the shared pass', () => {
  assert.ok(files.has('raysynapse/device/tests/passes/upscale-tests.cpp') && files.has('raysynapse/device/tests/graph/upscale.cpp'));
  const changed = new Map(files);
  const expected = [];
  for (const [file, holder, legacy] of [
    ['d3d12/upscale/steps.hpp', /using UpscaleSteps = passes::upscale::Around<EffectContext, UpscaleLoans>;/, 'const Shader cs(directory / "upscale-compose.dxil");'],
    ['webgpu/upscale-part.cpp', /up::Upscaler<EffectContext, Browser>> view;/, 'const auto snapshot = load("upscale-snapshot");'],
    ['vulkan/upscale-part.hpp', /using UpscalePart = passes::upscale::Upscaler<EffectContext, UpscaleLoans>;/, 'const auto shown = load("upscale-finish-linear-ps");'],
  ]) {
    const path = 'raysynapse/device/' + file;
    const source = files.get(path);
    assert.match(source, holder, 'Missing shared steps in ' + file);
    // One step fills the inputs of the upscaler, and another one reads its result.
    if (file.startsWith('webgpu'))
      assert.match(source, /view->encode\(encoder, frame, camera, /, 'The shared steps record nothing in ' + file);
    changed.set(path, source + '\n' + legacy);
    expected.push(path);
  }
  assert.match(files.get('raysynapse/device/d3d12/upscale-part.cpp'), /view\.encode\(list, frame, constants, /);
  assert.match(files.get('raysynapse/device/d3d12/upscale/vendor-part.cpp'), /around->compose\([^]*around->finish\(/);
  assert.match(files.get('raysynapse/device/vulkan/transport-passes.cpp'), /upscale->encode\(cmd, cameraConstants, [^]*upscale->around\.finish\(cmd, cameraConstants, /);
  const refusal = 'fill the pictures around an upscaler with the shared pass';
  assert.ok(!violations(files).some(reason => reason.includes(refusal)));
  const problems = violations(changed);
  for (const path of expected)
    assert.ok(problems.some(reason => reason.includes(path) && reason.includes(refusal)), path);
});

test('ARC-02/07: all three devices sharpen the picture of FSR 3.1 with the shared pass', () => {
  assert.ok(files.has('raysynapse/device/tests/passes/fsr31-tests.cpp') && files.has('raysynapse/device/tests/passes/upscale-view-tests.cpp'));
  const view = files.get('raysynapse/device/passes/upscale-view.hpp');
  assert.match(view, /reconstruction::View<Gpu> histories;/);
  assert.match(view, /around\.compose\(to, frame\);[^]*return histories\.record\(gpu, recorder, shared\.fsr,/, 'FSR reads what the step before it fills');
  const changed = new Map(files);
  const expected = [];
  for (const [file, legacy] of [
    ['d3d12/upscale-part.cpp', 'const Shader cs(directory / "fsr31-accumulate-narrow.dxil");'],
    ['webgpu/upscale-part.cpp', 'const auto module = load("fsr31-clear-wide");'],
    ['vulkan/upscale-part.hpp', 'const bool reads = b.kind == fsr31::BindingKind::sampled;'],
  ]) {
    const path = 'raysynapse/device/' + file;
    const source = files.get(path);
    assert.match(source, /up(?:scale)?::Upscaler<EffectContext, (?:Browser>|UpscaleLoans)>+(?: view)?;/, 'Missing shared FSR 3.1 in ' + file);
    assert.match(file.startsWith('vulkan') ? files.get('raysynapse/device/vulkan/transport-passes.cpp') : source, /(?:view|upscale)(?:\.|->)encode\(/, 'The shared pass records nothing in ' + file);
    changed.set(path, source + '\n' + legacy);
    expected.push(path);
  }
  const refusal = 'sharpen the picture of FSR 3.1 with the shared pass';
  assert.ok(!violations(files).some(reason => reason.includes(refusal)));
  const problems = violations(changed);
  for (const path of expected)
    assert.ok(problems.some(reason => reason.includes(path) && reason.includes(refusal)), path);
});

test('ARC-02/07: all three devices meter and show the picture with the shared pass', () => {
  assert.ok(files.has('raysynapse/device/tests/passes/display-tests.cpp'));
  const changed = new Map(files);
  const expected = [];
  // The resolve reads the exposure between mapping.open() and mapping.record().
  const way = files.get('raysynapse/device/passes/picture-steps.hpp');
  const opens = way.indexOf('mapping.open('), resolves = way.indexOf('stock->record('), records = way.indexOf('mapping.record(');
  assert.ok(opens > 0 && resolves > opens && records > resolves, 'The way to the screen has another order');
  for (const file of ['d3d12/transport.cpp', 'webgpu/transport.cpp', 'vulkan/transport-passes.cpp'])
    assert.match(files.get('raysynapse/device/' + file), /\bpo::picture\(\s*sceneView,/, 'The shared pass records nothing in ' + file);
  for (const [file, legacy] of [
    ['d3d12/transport.cpp', 'const Shader meter(directory / "output-meter.dxil");'],
    ['webgpu/transport.cpp', 'const auto adapt = shader(directory, "output-adapt");'],
    ['vulkan/output.cpp', 'const auto meter = load("output-meter");'],
  ]) {
    const path = 'raysynapse/device/' + file;
    const source = files.get(path);
    changed.set(path, source + '\n' + legacy);
    expected.push(path);
  }
  const refusal = 'meter the picture with the shared display pass';
  assert.ok(!violations(files).some(reason => reason.includes(refusal)));
  const problems = violations(changed);
  for (const path of expected)
    assert.ok(problems.some(reason => reason.includes(path) && reason.includes(refusal)));
});

test('ARC-06/07: gather reads every level and the spread map at its declared register', () => {
  const shader = read('raysynapse/device/shaders/focus.slang');
  function bindings(text) {
    const gather = text.match(/#ifdef\s+GATHER\b([^]*?)#endif/)[1];
    const slots = gather.matchAll(/\[\[vk::binding\((\d+),0\)\]\]\s*Texture2D<float4>\s+(\w+)\s*:\s*register\(t(\d+)\)/g);
    const reads = Array.from(slots, ([, binding, name, slot]) => [name, +binding, +slot]);
    assert.deepEqual(reads, [['focusLevel0', 1, 0], ['focusLevel1', 2, 1], ['focusLevel2', 3, 2],
      ['focusLevel3', 4, 3], ['focusNear', 5, 4]], 'ARC-06: restore the focus gather input bindings');
  }
  bindings(shader);
  assert.throws(() => bindings(shader.replace('focusNear : register(t4)', 'focusNear')), /ARC-06/);
});
