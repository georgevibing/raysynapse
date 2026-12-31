// SPDX-License-Identifier: MIT
// CPU negative controls for browser live-switch limits and shader salting.
import assert from 'node:assert/strict';
import test from 'node:test';
import {
  saltShaderGroup, isBlockingUpscaleCall, isUpscaleMemoryCall,
  measureGaps, checkNoThirdTechnique, checkSessionReport, ownMessages,
} from './switch-checks.mjs';

test('only the note that Chromium gives on Windows is left out of the messages', () => {
  const note = 'The powerPreference option is currently ignored when calling requestAdapter() on Windows. See https://crbug.com/369219127';
  const others = ['The powerPreference option is unknown', note + ' and more', 'Error: ' + note, 'WebGPU: device lost', ''];
  assert.deepEqual(ownMessages([note, ...others, note]), others);
});

test('saltShaderGroup salts both format-1 and format-2 upscaling shader packs', () => {
  const f1 = JSON.stringify({ format: 1, notice: 'n', files: { 'fsr31-clear-wide.wgsl': 'let a = 1.0f;\nlet b = 0.5f;' } });
  const r1 = saltShaderGroup(f1, 7);
  assert.equal(r1.salted, 1);
  assert.notEqual(JSON.parse(r1.text).files['fsr31-clear-wide.wgsl'], JSON.parse(f1).files['fsr31-clear-wide.wgsl']);

  const f2 = JSON.stringify({ format: 2, notice: 'n', files: ['a.wgsl', 'b.wgsl'], sets: [[0, 1]], of: [0, 0], shared: [], text: 'let a = 2.0f;\nlet b = 1.0f;' });
  const r2 = saltShaderGroup(f2, 3);
  assert.equal(r2.salted, 2);
  assert.notEqual(JSON.parse(r2.text).text, JSON.parse(f2).text);
  assert.equal(saltShaderGroup(f2, 0).text, f2);
});

test('blocking create and prepared-off memory detectors match upscaling labels only', () => {
  assert.equal(isBlockingUpscaleCall({ k: 'createComputePipeline', label: 'fsr31-clear-wide' }), true);
  assert.equal(isBlockingUpscaleCall({ k: 'createRenderPipeline', label: 'upscale-finish-ps' }), true);
  assert.equal(isBlockingUpscaleCall({ k: 'createRenderPipeline', label: 'upscale-camera-standard' }), true);
  assert.equal(isBlockingUpscaleCall({ k: 'createComputePipelineAsync', label: 'fsr31-clear-wide' }), false);
  assert.equal(isBlockingUpscaleCall({ k: 'createComputePipeline', label: 'skin' }), false);

  assert.equal(isUpscaleMemoryCall({ k: 'createTexture', label: 'FSR luma 0' }), true);
  assert.equal(isUpscaleMemoryCall({ k: 'createTexture', label: 'Upscale composed color' }), true);
  assert.equal(isUpscaleMemoryCall({ k: 'createTexture', label: 'Upscale sharp result' }), true);
  assert.equal(isUpscaleMemoryCall({ k: 'createBuffer', label: 'Upscale bridge constants' }), false);
  assert.equal(isUpscaleMemoryCall({ k: 'createTexture', label: 'Camera light' }), false);
});

test('measureGaps captures both frame stalls and omitted pictures', () => {
  const steady = [[100, 1], [116, 1], [133, 1], [150, 1]];
  assert.deepEqual(measureGaps(steady, 100), { longestGapMs: 17, leftOut: 0, shown: 4 });
  const omitted = [[100, 1], [116, 0], [133, 0], [150, 1]];
  assert.deepEqual(measureGaps(omitted, 100), { longestGapMs: 50, leftOut: 2, shown: 2 });
  const freeze = [[100, 1], [350, 1]];
  assert.deepEqual(measureGaps(freeze, 100), { longestGapMs: 250, leftOut: 0, shown: 2 });
});

test('checkSessionReport accepts passing limits and rejects every limit violation', () => {
  const base = {
    blockingUpscaleCreates: 0,
    preparedOffFsrAllocations: 0,
    steadyCreates: 0,
    coldReadyAfterFirstMs: 4200,
    firstPicturePreparedMs: 1040,
    firstPictureAbsentMs: 1000,
    steps: [
      { name: 'cold-0s-off-to-quality', ready: false, longestGapMs: 34, leftOut: 0, shown: 120,
        observedActives: ['Off', 'Built-in FSR 3.1'], allowedActives: ['Off', 'Built-in FSR 3.1'] },
      { name: 'ready-quality-to-performance', ready: true, longestGapMs: 33, leftOut: 1, shown: 60,
        observedActives: ['Built-in FSR 3.1'], allowedActives: ['Built-in FSR 3.1'] },
    ],
  };
  checkSessionReport(base);
  checkNoThirdTechnique(['Off', 'Built-in FSR 3.1'], ['Off', 'Built-in FSR 3.1']);

  assert.throws(() => checkSessionReport({ ...base, blockingUpscaleCreates: 1 }), /blocking upscaling create/);
  assert.throws(() => checkSessionReport({ ...base, preparedOffFsrAllocations: 1 }), /prepared-off allocated/);
  assert.throws(() => checkSessionReport({ ...base, steadyCreates: 1 }), /steady second/);
  assert.throws(() => checkSessionReport({ ...base, coldReadyAfterFirstMs: 10001 }), /cold programs ready/);
  assert.throws(() => checkSessionReport({ ...base, firstPicturePreparedMs: 1060 }), /first picture/);
  assert.throws(() => checkSessionReport({
    ...base,
    steps: [{ ...base.steps[0], longestGapMs: 101 }],
  }), /longest gap/);
  assert.throws(() => checkSessionReport({
    ...base,
    steps: [{ ...base.steps[1], leftOut: 3 }],
  }), /pictures left out/);
  assert.throws(() => checkSessionReport({
    ...base,
    steps: [{ ...base.steps[0], observedActives: ['Off', 'Temporal reconstruction', 'Built-in FSR 3.1'] }],
  }), /unexpected technique/);
});
