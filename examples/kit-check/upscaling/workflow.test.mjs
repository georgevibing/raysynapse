// SPDX-License-Identifier: MIT
// CPU-only configuration checks. They do not execute or qualify Windows drawing.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { posix, resolve } from 'node:path';
import test from 'node:test';
import { runInNewContext } from 'node:vm';
import { softwareParts } from './diagnostic-native-checks.mjs';
import { catalogEffectNames } from './effect-list.mjs';
import { shaderTests, textTests } from '../../../tools/run-tests.mjs';

const stored = file => readFileSync(file, 'utf8').replaceAll('\r\n', '\n');
const root = resolve(import.meta.dirname, '../../..');
const workflow = stored(resolve(root, '.github/workflows/upscaling.yml'));
const ciWorkflow = stored(resolve(root, '.github/workflows/ci.yml'));
const readme = stored(resolve(root, 'examples/kit-check/upscaling/README.md'));

// Select YAML blocks by indentation; command text and expressions keep their
// real values. No dependence on step names, line numbers or command wrapping.
function job(source, name) {
  const found = source.match(new RegExp(`^  ${name}:\\s*$`, 'm'));
  assert.ok(found, `Missing ${name} job`);
  const tail = source.slice(found.index + found[0].length);
  return tail.split(/^  [\w-]+:\s*$/m)[0];
}
function steps(source) {
  const starts = [...source.matchAll(/^      - (?:name|uses|id):/gm)].map(match => match.index);
  return starts.map((start, i) => source.slice(start, starts[i + 1] ?? source.length));
}
function scalar(source, key) {
  return source.match(new RegExp(`^\\s*${key}:\\s*([^\\n]+)`, 'm'))?.[1].trim();
}
function runs(step, { buildId, build = 'success', outcomes = {}, needs = {}, matrix = { config: 'Release' }, previous = 'success', cancelled = false } = {}) {
  let expression = scalar(step, 'if') ?? 'success()';
  expression = expression.replace(/^\$\{\{\s*/, '').replace(/\s*\}\}$/, '')
    .replace(/\.([A-Za-z_][A-Za-z0-9_-]*-[A-Za-z0-9_-]*)/g, "['$1']");
  const status = /\b(?:success|failure|cancelled|always)\s*\(/.test(expression);
  const needProxy = new Proxy(needs, {
    get(target, key) { return key in target ? target[key] : { result: 'success' }; },
  });
  return (!status && previous !== 'success') ? false : Boolean(runInNewContext(expression, {
    steps: { [buildId]: { outcome: build }, ...Object.fromEntries(Object.entries(outcomes).map(([id, outcome]) => [id, { outcome }])) },
    needs: needProxy,
    matrix,
    success: () => previous === 'success', failure: () => previous === 'failure',
    cancelled: () => cancelled, always: () => true,
  }, { timeout: 30000 }));
}
function inside(file, folder) {
  const relative = posix.relative(folder, file);
  return relative !== '..' && !relative.startsWith('../') && !posix.isAbsolute(relative);
}
function contract(source) {
  const native = job(source, 'direct3d12'), entries = steps(native);
  assert.equal(scalar(native, 'runs-on'), 'windows-latest', 'Keep the Server 2025 port check');
  assert.deepEqual(scalar(native, 'config')?.match(/\w+/g), ['Release', 'Debug']);
  assert.deepEqual(scalar(native, 'program')?.match(/\w+/g), ['drawing', 'refusal'], 'Both programs are built, beside each other');
  assert.equal(scalar(native, 'PROGRAM'), '${{ matrix.program }}');
  assert.equal(Number(scalar(native, 'CMAKE_BUILD_PARALLEL_LEVEL')), 4, 'Each native build has a runner of its own');
  const build = entries.find(step => step.includes('"examples/starter/template"'));
  assert.ok(build, 'Native diagnostic is built');
  assert.match(build, /refusal: \[\["-S", "examples\/kit-check"/);
  assert.match(build, /drawing: \[\["-S", "examples\/starter\/template"/);
  const buildId = scalar(build, 'id');
  assert.ok(buildId, 'Build outcome is observable independently of artifact sharing');
  const directory = build.match(/"-S",\s*"examples\/starter\/template",\s*"-B",\s*"([^"]+)"/)?.[1];
  assert.ok(directory, 'Diagnostic build directory');
  const sharePlayer = entries.find(step => scalar(step, 'path') === `${directory}/player`);
  assert.ok(sharePlayer, 'Share the Release player artifact');
  assert.match(sharePlayer, /name: upscaling-diagnostic-Release/);
  assert.equal(runs(sharePlayer, { buildId, matrix: { config: 'Release', program: 'drawing' } }), true, 'Release build uploads player');
  assert.equal(runs(sharePlayer, { buildId, matrix: { config: 'Debug', program: 'drawing' } }), false, 'Debug build does not upload Release player');
  assert.equal(runs(sharePlayer, { buildId, matrix: { config: 'Release', program: 'drawing' }, build: 'failure', previous: 'failure' }), false, 'A failed build cannot upload');
  const shareRefusals = entries.find(step => scalar(step, 'path') === 'out/kit-check/refusals-player');
  assert.ok(shareRefusals, 'Share the Release refusal player artifact');
  assert.match(shareRefusals, /name: upscaling-refusals-Release/);
  for (const [step, program, other] of [[sharePlayer, 'drawing', 'refusal'], [shareRefusals, 'refusal', 'drawing']]) {
    assert.equal(runs(step, { buildId, matrix: { config: 'Release', program } }), true, `The ${program} build shares its program`);
    assert.equal(runs(step, { buildId, matrix: { config: 'Release', program: other } }), false, `The ${other} build has no ${program} program to share`);
  }

  const integration = job(source, 'integration'), intSteps = steps(integration);
  assert.equal(scalar(integration, 'needs'), 'direct3d12');
  assert.equal(scalar(integration, 'runs-on'), scalar(native, 'runs-on'));
  assert.equal(scalar(integration, 'fail-fast'), 'false');
  assert.equal(runs(integration, { previous: 'failure' }), true, 'A Debug build failure does not hide the Release integration check');
  assert.deepEqual(scalar(integration, 'part')?.match(/[\w-]+/g), softwareParts, 'Every split software part appears once');
  const receive = intSteps.find(step => step.includes('uses: actions/download-artifact@'));
  assert.ok(receive && /name: upscaling-diagnostic-Release/.test(receive));
  assert.equal(scalar(receive, 'path'), scalar(sharePlayer, 'path'));
  const drawing = intSteps.find(step => /node\s+examples\/kit-check\/upscaling\/diagnostic-native\.mjs/.test(step));
  assert.ok(drawing, 'Run each split native diagnostic part');
  const command = drawing.replace(/\\\r?\n\s*/g, ' ');
  assert.match(command, /(?:\s)--software(?:\s|$)/, 'Use WARP on the Windows runner');
  assert.match(command, /(?:\s)--debug(?:\s|$)/, 'Check the debug layer');
  assert.match(command, /--part\s+"\$\{\{\s*matrix\.part\s*\}\}"/, 'Run one integration part per matrix job');
  assert.equal(command.match(/--player\s+(\S+)/)?.[1], `${directory}/player/playtest.exe`, 'Run the diagnostic just built');
  const minutes = Number(scalar(drawing, 'timeout-minutes'));
  assert.ok(minutes > 0 && minutes <= 5, 'WARP step has a five-minute ceiling');
  assert.equal(scalar(drawing, 'shell'), 'bash', 'Explicit bash preserves pipefail through tee');
  const artifact = intSteps.find(step => /uses:\s*actions\/upload-artifact@/.test(step) && scalar(step, 'path') === 'out/drawn');
  assert.ok(artifact, 'Preserve the native integration evidence');
  assert.equal(runs(artifact, { previous: 'failure' }), true, 'Upload after drawing fails');
  assert.match(artifact, /name: upscaling-diagnostic-\$\{\{ matrix\.part \}\}/);
  const destination = scalar(artifact, 'path');
  for (const [label, path] of [
    ['pictures', command.match(/--out\s+(\S+)/)?.[1]],
    ['console log', command.match(/\btee\s+"?([^"\s]+)"?/)?.[1]?.replace(/\$\{\{[^}]+\}\}/g, 'part')],
  ]) {
    assert.ok(path && destination && inside(path, destination), `Upload ${label}, including partial failures`);
  }
  assert.match(build, /"examples\/kit-check"[^\n]*"-DRAYSYNAPSE_ENABLE_STREAMLINE=ON"/, 'Compile the DLSS adapter and renderer on Windows');
  assert.match(build, /"examples\/kit-check"[^\n]*"-DRAYSYNAPSE_ENABLE_FSR_SIGNED=ON"/, 'Compile the AMD signed adapter and renderer on Windows');
  assert.match(build, /"examples\/kit-check"[^\n]*"-DRAYSYNAPSE_UPSCALE_TESTING=ON"/, 'Enable private vendor test hook only for kit-check');
  assert.doesNotMatch(build, /"examples\/starter\/template"[^\n]*RAYSYNAPSE_UPSCALE_TESTING/, 'Starter must not enable private vendor test hook');
  const refusals = job(source, 'refusals'), refusal = steps(refusals).find(step => /kit-check-refusals\.exe/.test(step));
  assert.equal(scalar(refusals, 'needs'), 'direct3d12');
  assert.equal(scalar(refusals, 'fail-fast'), 'false');
  assert.equal(scalar(refusals, 'continue-on-error'), undefined, 'Every refusal scene gates the workflow');
  assert.equal(scalar(refusal, 'timeout-minutes'), '30', 'Every refusal scene gets the full allocation-refusal budget');
  assert.equal(runs(refusals, { previous: 'failure' }), true, 'A failed picture does not hide the refusals');
  assert.match(refusal ?? '', /--software\s+--debug\s+--only/);
  assert.equal(scalar(refusal, 'shell'), 'bash', 'Explicit bash preserves pipefail through tee');
  const checks = [...stored(resolve(import.meta.dirname, '../refusals.cpp')).matchAll(/\.name = "(fsr-[a-z-]+)"/g)].map(match => match[1]);
  const vendorSource = stored(resolve(import.meta.dirname, '../vendor-refusals.cpp'));
  const vendorChecks = [...(vendorSource.match(/constexpr std::array scenes\{([^}]+)\}/)?.[1] ?? '').matchAll(/"(vendor-[a-z-]+)"/g)].map(match => match[1]);
  assert.ok(vendorChecks.length >= 14, 'Vendor refusal and fallback scenes declared');
  for (const required of ['vendor-missing-file', 'vendor-wrong-file', 'vendor-foreign-card', 'vendor-memory-refused'])
    assert.ok(vendorChecks.includes(required), `Missing required software-card fallback scene: ${required}`);
  const grouped = new Map([...(refusal ?? '').matchAll(/^\s*([\w-]+)\)\s*scenes=\(([^)]+)\)\s*;;/gm)]
    .map(match => [match[1], match[2].trim().split(/\s+/)]));
  const scheduled = (scalar(refusals, 'scene')?.match(/[\w-]+/g) ?? []).flatMap(entry => grouped.get(entry) ?? [entry]);
  assert.deepEqual(scheduled, [...checks, ...vendorChecks], 'Every FSR and vendor refusal scene appears once');
  const reference = job(source, 'reference');
  assert.match(reference, /for attempt in 1 2 3;/, 'Retry AMD SDK fetch three times');
  assert.match(reference, /--target upscaling-reference upscaling-inputs --parallel 2/);
  assert.match(reference, /Get-AuthenticodeSignature/);
  assert.match(reference, /--mode runtime --expected-version 3\.1\.6/);
  assert.match(reference, /--mode passes/);
  assert.match(source, /^permissions:\s*\n  contents: read\s*$/m, 'Keep read-only workflow permissions');
  assert.doesNotMatch(source, /\bsecrets\./, 'Workflow requires no secrets');
  return { directory, destination };
}

function referenceContract(source) {
  const reference = job(source, 'reference'), drawn = steps(reference);
  assert.equal(scalar(reference, 'runs-on'), 'windows-2022', "AMD's program needs the software adapter of Server 2022");
  assert.equal(Number(scalar(reference, 'CMAKE_BUILD_PARALLEL_LEVEL')), 2);
  assert.equal(scalar(reference, 'pictures'), '${{ steps.amd_runtime.outcome }}');
  const amd = drawn.find(step => step.includes('--mode runtime'));
  assert.ok(amd);
  assert.match(amd, /^ {8}id: amd_runtime$/m);
  assert.match(amd, /for sequence in \$\(ls out\/upscaling\/inputs\)/);
  assert.match(amd, /--adapter software/);
  assert.match(amd, /--input out\/upscaling\/inputs --output out\/upscaling\/runtime/);
  const handover = drawn.find(step => scalar(step, 'name') === 'upscaling-amd-runtime' || /^\s*name: upscaling-amd-runtime$/m.test(step));
  assert.ok(handover && drawn.indexOf(amd) < drawn.indexOf(handover), "Hand over AMD's pictures after drawing them");
  assert.match(handover, /path: \|\n\s+out\/upscaling\/inputs\n\s+out\/upscaling\/runtime\n/);
  assert.equal(runs(handover, { outcomes: { amd_runtime: 'success' }, previous: 'failure' }), true);
  assert.equal(runs(handover, { outcomes: { amd_runtime: 'failure' }, previous: 'failure' }), false);
  const cleanup = drawn.find(step => step.includes("-name '*.rsup' -delete"));
  assert.ok(cleanup && drawn.indexOf(handover) < drawn.indexOf(cleanup), 'Hand over before deleting recorded inputs');

  const compared = job(source, 'replay'), entries = steps(compared);
  assert.equal(scalar(compared, 'needs'), 'reference');
  assert.equal(scalar(compared, 'runs-on'), scalar(job(source, 'direct3d12'), 'runs-on'), 'Our shaders need Shader Model 6.5');
  assert.equal(scalar(compared, 'if'), "${{ !cancelled() && needs.reference.outputs.pictures == 'success' }}");
  const build = entries.find(step => step.includes('-DKIT_CHECK_UPSCALING_NATIVE_REPLAY=ON'));
  assert.ok(build, 'Build the isolated production graph host');
  assert.match(build, /"--target", "upscaling-native-replay", "--parallel", "2"/);
  const download = entries.find(step => step.includes('uses: actions/download-artifact@'));
  assert.match(download ?? '', /name: upscaling-amd-runtime\n\s+path: out\/upscaling\n/);
  const replay = entries.find(step => step.includes('node examples/kit-check/upscaling/native-replay.mjs'));
  assert.ok(replay && entries.indexOf(download) < entries.indexOf(replay), 'Compare native recorded outputs');
  const command = replay.replace(/\\\r?\n\s*/g, ' ');
  assert.match(command, /--software\s+--debug/);
  assert.match(command, /--player out\/upscaling-native-replay\/upscaling-native-replay\.exe/);
  assert.match(command, /--shaders out\/upscaling-native-replay\/native-replay-shaders/);
  assert.match(command, /--input out\/upscaling\/inputs/);
  assert.match(command, /--reference out\/upscaling\/runtime/);
  assert.doesNotMatch(command, /--sequence\b/, 'Compare all fifteen sequences');
  assert.equal(scalar(replay, 'shell'), 'bash', 'Explicit bash preserves pipefail through tee');
  for (const list of [drawn, entries]) {
    const upload = list.findLast(step => step.includes('uses: actions/upload-artifact@'));
    assert.equal(scalar(upload, 'path'), 'out/upscaling');
    assert.equal(runs(upload, { previous: 'failure' }), true);
  }
}

function effectsContract(source) {
  const native = job(source, 'direct3d12'), list = job(source, 'effect-list'), effects = job(source, 'effects');
  assert.match(list, /outputs:\s*\n\s+effects:\s*\$\{\{\s*steps\.list\.outputs\.effects\s*\}\}/);
  const listStep = steps(list).find(step => step.includes('node examples/kit-check/upscaling/effect-list.mjs'));
  assert.ok(listStep, 'Read the effect list from the shared C++ headers');
  assert.equal(scalar(listStep, 'id'), 'list');
  assert.equal(scalar(listStep, 'shell'), 'bash');
  assert.match(listStep, /effects=\$effects.*GITHUB_OUTPUT/);
  const needed = scalar(effects, 'needs')?.match(/[\w-]+/g) ?? [];
  assert.deepEqual(needed, ['direct3d12', 'effect-list'], 'Effects wait for the Release player and the shared scene list');
  assert.equal(scalar(effects, 'runs-on'), scalar(native, 'runs-on'));
  assert.equal(scalar(effects, 'fail-fast'), 'false');
  assert.equal(runs(effects, { previous: 'failure', needs: { 'effect-list': { result: 'success' } } }), true,
    'A Debug failure in direct3d12 does not hide the Release effects');
  assert.equal(runs(effects, { previous: 'failure', needs: { 'effect-list': { result: 'failure' } } }), false,
    'A failed effect-list job cannot expand fromJSON');
  assert.equal(scalar(effects, 'effect'), '${{ fromJSON(needs.effect-list.outputs.effects) }}',
    'Expand the matrix directly from the effect-list job output');
  assert.doesNotMatch(effects, /^          - [\w-]+$/m, 'Do not duplicate scene names in the workflow');
  const share = steps(native).find(step => scalar(step, 'path') === 'out/upscaling-diagnostic/player');
  const receive = steps(effects).find(step => step.includes('uses: actions/download-artifact@'));
  assert.ok(share && receive, 'Reuse one built player for all effects');
  assert.match(share, /name: upscaling-diagnostic-Release/);
  assert.match(receive, /name: upscaling-diagnostic-Release/);
  assert.equal(scalar(receive, 'path'), scalar(share, 'path'));
  const drawing = steps(effects).find(step => step.includes('node examples/kit-check/upscaling/diagnostic-native.mjs'));
  assert.match(drawing, /--software\s+--debug\s+--effect "\$\{\{ matrix\.effect \}\}"/);
  assert.match(drawing, /--player out\/upscaling-diagnostic\/player\/playtest\.exe/);
  assert.ok(Number(scalar(drawing, 'timeout-minutes')) <= 5);
  assert.equal(scalar(drawing, 'shell'), 'bash');
  const artifact = steps(effects).find(step => step.includes('uses: actions/upload-artifact@'));
  assert.equal(runs(artifact, { previous: 'failure' }), true);
  assert.equal(scalar(artifact, 'path'), 'out/drawn');
  assert.match(artifact, /name: upscaling-effect-\$\{\{ matrix\.effect \}\}/);
}

test('Windows WARP drawing is bounded, split into parts, follows its build and preserves failure evidence', () => {
  contract(workflow);
  referenceContract(workflow);
  effectsContract(workflow);
});

test('effect-list.mjs prints every scene from effects.hpp and tracks new scenes automatically', () => {
  const ran = spawnSync(process.execPath, [resolve(import.meta.dirname, 'effect-list.mjs')], { encoding: 'utf8', timeout: 30000 });
  assert.equal(ran.error, undefined);
  assert.equal(ran.status, 0, ran.stderr);
  const emitted = JSON.parse(ran.stdout);
  const direct = catalogEffectNames(import.meta.dirname);
  assert.deepEqual(emitted, direct);
  assert.ok(emitted.length > 0);
  assert.equal(new Set(emitted).size, emitted.length);
  const scratch = mkdtempSync(resolve(tmpdir(), 'rs-effect-list-'));
  try {
    writeFileSync(resolve(scratch, 'effects.hpp'), '#include "effects-air.hpp"\n#include "effects-finish.hpp"\n');
    writeFileSync(resolve(scratch, 'effects-air.hpp'),
      'inline std::vector<EffectScene> airEffects() { return { {.name = "sky-dome", .frame = [](EffectFrame&) { /* {"ignored", 0} */ }}, }; }\n');
    writeFileSync(resolve(scratch, 'effects-finish.hpp'),
      'inline std::vector<EffectScene> finishEffects() { return {\n' +
      '  {"bloom-local-rain", nullptr},\n' +
      '  {.name = "focus-compact-rain", .frame = [](EffectFrame& f) { draw({0, 1}, "TEXT"); }},\n' +
      '  {.name = "motion-blur-rain", .fallback = "combinationUnsupported"},\n' +
      '}; }\n');
    assert.deepEqual(catalogEffectNames(scratch), ['sky-dome', 'bloom-local-rain', 'focus-compact-rain', 'motion-blur-rain']);
    writeFileSync(resolve(scratch, 'effects-finish.hpp'),
      'inline std::vector<EffectScene> finishEffects() { return { {"sky-dome", nullptr} }; }\n');
    assert.throws(() => catalogEffectNames(scratch), /Duplicate effect scene/);
  } finally {
    rmSync(scratch, { recursive: true, force: true });
  }
});

test('workflow Bash commands parse without executing builds or drawings', () => {
  for (const name of ['effect-list', 'reference', 'replay', 'direct3d12', 'integration', 'refusals', 'effects']) for (const step of steps(job(workflow, name))) {
    if (scalar(step, 'shell') !== 'bash') continue;
    const block = step.match(/^        run: \|\r?\n((?: {10}[^\n]*\n|\n)*)/m)?.[1];
    assert.ok(block, `${name}: missing Bash body`);
    const parsed = spawnSync('bash', ['-n'], { input: block.replace(/^ {10}/gm, ''), encoding: 'utf8', timeout: 30000 });
    assert.equal(parsed.error, undefined);
    assert.equal(parsed.status, 0, parsed.stderr);
  }
});

test('recorded comparison rejects another OS, a partial sequence set and missing input equality', () => {
  for (const [before, after] of [
    ['runs-on: windows-2022', 'runs-on: windows-latest'],
    ['native-replay.mjs --software', 'native-replay.mjs --sequence flat-quality --software'],
    ['--input out/upscaling/inputs --out out/upscaling/native', '--input out/old-inputs --out out/upscaling/native'],
    ['--reference out/upscaling/runtime', '--reference out/old-amd/runtime'],
    ["needs.reference.outputs.pictures == 'success'", 'true'],
    ['            out/upscaling/inputs\n', ''],
  ]) {
    assert.ok(workflow.includes(before));
    assert.throws(() => referenceContract(workflow.replace(before, after)), before);
  }
});

test('effect matrix rejects hardcoded lists, missing fromJSON, hardware execution and hidden failure evidence', () => {
  const effects = job(workflow, 'effects');
  for (const [before, after] of [
    ['${{ fromJSON(needs.effect-list.outputs.effects) }}', '["homogeneous-fog"]'],
    ['--software --debug --effect', '--software --effect'],
    ['timeout-minutes: 5', 'timeout-minutes: 6'],
    ['if: always()', 'if: success()'],
  ]) assert.throws(() => effectsContract(workflow.replace(effects, effects.replace(before, after))));
});

test('workflow checks reject a hardware run, dropped part, hidden failure, stale executable and missing artifacts', () => {
  const integration = job(workflow, 'integration');
  for (const [before, after] of [
    ['diagnostic-native.mjs --software', 'diagnostic-native.mjs'],
    ['--part "${{ matrix.part }}"', ''],
    ['mode-change, ', ''],
    ['timeout-minutes: 5\n', 'timeout-minutes: 6\n'],
    ['--player out/upscaling-diagnostic/player/playtest.exe', '--player out/unrelated/player/playtest.exe'],
    ['path: out/drawn', 'path: out/drawn/refusals-only'],
    ['if: always()', 'if: success()'],
  ]) {
    assert.ok(integration.includes(before), `Negative control exists: ${before}`);
    assert.throws(() => contract(workflow.replace(integration, integration.replace(before, after))));
  }
  for (const [before, after] of [
    ['--software --debug --only', '--debug --only'],
    ['fsr-enable-four, ', ''],
    [', vendor-effects', ''],
    ['vendor-amd ', ''],
    ['vendor-missing-file ', ''],
    [', "-DRAYSYNAPSE_ENABLE_STREAMLINE=ON"', ''],
    [', "-DRAYSYNAPSE_ENABLE_FSR_SIGNED=ON"', ''],
    [', "-DRAYSYNAPSE_UPSCALE_TESTING=ON"', ''],
  ]) {
    assert.ok(workflow.includes(before), `Negative control exists: ${before}`);
    assert.throws(() => contract(workflow.replace(before, after)));
  }
});

test('main CI compiles both adapters and the renderer with DLSS enabled and proves WARP fallbacks', () => {
  assert.equal(scalar(job(ciWorkflow, 'cpp-core'), 'timeout-minutes'), '25', 'Do not lengthen cpp-core timeout');
  const core = job(ciWorkflow, 'cpp-packages');
  assert.equal(scalar(core, 'timeout-minutes'), '25', 'Do not lengthen cpp-packages timeout');
  const adapterStep = steps(core).find(step => step.includes('RAYSYNAPSE_ENABLE_STREAMLINE=ON'));
  assert.ok(adapterStep, 'Windows cpp-packages compiles both native upscaler adapters');
  assert.equal(scalar(adapterStep, 'timeout-minutes'), '6', 'Keep adapter step timeout at 6 minutes');
  assert.match(adapterStep, /-DRAYSYNAPSE_ENABLE_STREAMLINE=ON\s+-DRAYSYNAPSE_ENABLE_FSR_SIGNED=ON/);
  for (const target of ['raysynapse-upscale', 'upscaling-adapters', 'raysynapse-upscale-tests',
                        'raysynapse-upscale-vendor-tests', 'raysynapse-upscale-selection-tests', 'raysynapse-upscale-runtime-tests'])
    assert.ok(adapterStep.includes(target), `ci.yml missing target ${target}`);
  assert.match(adapterStep, /raysynapse-upscale-\(tests\|vendor-tests\|selection-tests\|runtime-tests\)/);

  const starter = job(ciWorkflow, 'starter-project');
  assert.equal(scalar(starter, 'timeout-minutes'), '60', 'Do not lengthen starter-project timeout');
  assert.doesNotMatch(starter, /kit-check/, 'That job has no time left for the kit check');
  const shaders = job(ciWorkflow, 'shaders-windows');
  assert.equal(scalar(shaders, 'runs-on'), 'windows-latest');
  const fallbackStep = steps(shaders).find(step => step.includes('kit-check-upscale-fallbacks'));
  assert.ok(fallbackStep, 'A Windows job builds the renderer with DLSS enabled and runs WARP fallbacks');
  assert.match(fallbackStep, /"-DRAYSYNAPSE_ENABLE_STREAMLINE=ON",\s*"-DRAYSYNAPSE_ENABLE_FSR_SIGNED=ON",\s*"-DRAYSYNAPSE_UPSCALE_TESTING=ON"/);
  assert.match(fallbackStep, /"kit-check-host-shaders",\s*"kit-check-upscale-fallbacks",\s*"kit-check-dlss-pc"/);
  assert.match(fallbackStep, /host-shaders\.mjs out\/kit-check\/host-shaders-player\/kit-check-host-shaders\.exe out\/drawn\/host-shaders/);
  assert.match(fallbackStep, /kit-check-upscale-fallbacks\.exe out\/drawn\/upscale-fallbacks --software --debug/);
  const lint = textTests();
  for (const testFile of [
    'tools/upscaling-dlss-pc.test.mjs',
    'tools/upscaling-vendors.test.mjs',
    'tools/upscaling-vendors-runtime.test.mjs',
    'examples/starter/upscale-runtime.test.mjs',
    'examples/starter/upscaling-package.test.mjs',
    'examples/kit-check/upscaling/workflow.test.mjs',
    'raysynapse/device/d3d12/upscale-transport.test.mjs',
  ]) assert.ok(lint.includes(testFile), `tools/lint.mjs must run ${testFile} in CI node-tests`);
  const slangStep = steps(shaders).find(step => step.includes('...shaderTests'));
  assert.ok(slangStep, 'The same job runs every test that compiles shaders');
  assert.match(slangStep, /RAYSYNAPSE_REQUIRE_SLANG:\s*"1"/);
  assert.ok(shaderTests.includes('tools/upscaling-vendors-transport.test.mjs'));
  for (const step of [fallbackStep, slangStep]) {
    const block = step.match(/^        run: \|\r?\n((?: {10}[^\n]*\n|\n)*)/m)?.[1];
    assert.ok(block, 'The step has a Bash body');
    const parsed = spawnSync('bash', ['-n'], { input: block.replace(/^ {10}/gm, ''), encoding: 'utf8', timeout: 30000 });
    assert.equal(parsed.error, undefined);
    assert.equal(parsed.status, 0, parsed.stderr);
  }
  assert.match(ciWorkflow, /^permissions:\s*\n  contents: read\s*$/m, 'Keep read-only CI permissions');
  assert.doesNotMatch(ciWorkflow, /\bsecrets\./, 'CI workflow requires no secrets');
});

test('documented Windows commands build and run the same diagnostic', () => {
  const section = readme.split('### Windows integration check\n')[1]?.split(/^### /m)[0];
  assert.ok(section, 'Document Windows integration');
  const command = section.match(/```powershell\n([^]*?)\n```/)?.[1];
  assert.ok(command);
  const directory = command.match(/-B\s+(\S+)/)?.[1];
  assert.ok(directory);
  assert.ok(command.includes(`cmake --build ${directory} --parallel 2`));
  assert.ok(command.includes(`--player ${directory}/player/playtest.exe`));
  assert.match(command, /-DCMAKE_PROJECT_INCLUDE=\$PWD\/examples\/kit-check\/upscaling\/diagnostic\.cmake/);
  assert.match(command, /--software\s+--debug/);
  assert.match(section, /480×270/);
  assert.match(section, /12 frames/);
  assert.match(section, /--part/);
  assert.match(section, /omit `--software`/);
  assert.match(readme, /### Browser integration check/);
  assert.match(readme, /### Record the renderer's inputs/);
});
