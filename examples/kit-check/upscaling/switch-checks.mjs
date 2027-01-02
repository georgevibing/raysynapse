// SPDX-License-Identifier: MIT
// Pure helpers and frozen limit assertions for live upscaling switches.
import assert from 'node:assert/strict';

export const LIMITS = Object.freeze({
  maxGapMs: 100,
  maxLeftOutReady: 2,
  maxBlockingUpscaleCreates: 0,
  maxSteadyCreates: 0,
  maxColdReadyMs: 10000,
  maxFirstPictureRatio: 1.05,
});

// Chromium on Windows reports this for every page that sets a power preference, as the player does. It is not an error
// of the page.
const ALWAYS = /^The powerPreference option is currently ignored when calling requestAdapter\(\) on Windows\. See https:\/\/crbug\.com\/369219127$/;
export const ownMessages = (messages) => messages.filter((text) => !ALWAYS.test(text));

export function saltShaderGroup(text, salt) {
  if (!salt) return { text, salted: 0, total: 0 };
  const data = JSON.parse(text);
  const tweak = (value) => (Number(value) * (1 + Number(salt) * 1.3e-7)).toPrecision(9) + 'f';
  let salted = 0;
  if (data.format === 2 && typeof data.text === 'string') {
    const lines = data.text.split('\n');
    const updated = lines.map((line) => line.replace(/\b(0\.5|1\.0|2\.0)f\b/, (_, x) => {
      ++salted;
      return tweak(x);
    }));
    data.text = updated.join('\n');
    return { text: JSON.stringify(data), salted, total: Array.isArray(data.files) ? data.files.length : lines.length };
  }
  if (data.files && !Array.isArray(data.files)) {
    const keys = Object.keys(data.files);
    for (const key of keys) {
      data.files[key] = data.files[key].replace(/\b(0\.5|1\.0|2\.0)f\b/, (_, x) => {
        ++salted;
        return tweak(x);
      });
    }
    return { text: JSON.stringify(data), salted, total: keys.length };
  }
  throw Error('Unsupported upscaling shader group format');
}

export function isBlockingUpscaleCall(call) {
  if (call.k !== 'createComputePipeline' && call.k !== 'createRenderPipeline') return false;
  return /^(?:fsr31-|upscale-|Upscale )/i.test(call.label || '');
}

export function isUpscaleMemoryCall(call) {
  if (call.k !== 'createTexture' && call.k !== 'createBuffer') return false;
  return /^(?:FSR |Upscale (?:composed|sharp|reactive|composite))/i.test(call.label || '');
}

// Each sample is [nowMs, frameDelta], captured on requestAnimationFrame.
export function measureGaps(samples, startMs) {
  const after = samples.filter(([now]) => now >= startMs);
  let lastShown = startMs;
  let longestGapMs = 0;
  let leftOut = 0;
  let shown = 0;
  for (const [now, delta] of after) {
    if (delta > 0) {
      longestGapMs = Math.max(longestGapMs, now - lastShown);
      lastShown = now;
      shown += delta;
    } else {
      ++leftOut;
      longestGapMs = Math.max(longestGapMs, now - lastShown);
    }
  }
  return { longestGapMs: +longestGapMs.toFixed(1), leftOut, shown };
}

export function checkNoThirdTechnique(observedActives, allowed) {
  const set = new Set(allowed);
  const extra = observedActives.filter((name) => !set.has(name));
  assert.deepEqual(extra, [], `jumped through unexpected technique(s): ${extra.join(', ')}`);
}

export function checkSwitchStep(step, { ready }) {
  assert.ok(step.shown > 0, `${step.name}: no new pictures shown`);
  assert.ok(step.longestGapMs <= LIMITS.maxGapMs,
    `${step.name}: longest gap without a new picture was ${step.longestGapMs} ms (limit ${LIMITS.maxGapMs} ms)`);
  if (ready) {
    assert.ok(step.leftOut <= LIMITS.maxLeftOutReady,
      `${step.name}: ${step.leftOut} pictures left out when ready (limit ${LIMITS.maxLeftOutReady})`);
  }
  if (step.allowedActives) checkNoThirdTechnique(step.observedActives || [], step.allowedActives);
  if (step.disallowHeld) assert.equal(Boolean(step.heldSeen), false, `${step.name}: heldLastPicture became true while pending`);
}

export function checkSessionReport(report) {
  assert.equal(report.blockingUpscaleCreates, LIMITS.maxBlockingUpscaleCreates,
    `blocking upscaling create calls: ${report.blockingUpscaleCreates}`);
  assert.equal(report.preparedOffFsrAllocations, 0,
    `prepared-off allocated ${report.preparedOffFsrAllocations} FSR image/history resource(s)`);
  assert.equal(report.steadyCreates, LIMITS.maxSteadyCreates,
    `create calls in a steady second after FSR draws: ${report.steadyCreates}`);
  if (report.coldReadyAfterFirstMs != null) {
    assert.ok(report.coldReadyAfterFirstMs <= LIMITS.maxColdReadyMs,
      `cold programs ready in ${report.coldReadyAfterFirstMs} ms after first picture (limit ${LIMITS.maxColdReadyMs} ms)`);
  }
  if (report.firstPicturePreparedMs != null && report.firstPictureAbsentMs != null) {
    assert.ok(report.firstPictureAbsentMs > 0, 'absent first picture time must be positive');
    const ratio = report.firstPicturePreparedMs / report.firstPictureAbsentMs;
    assert.ok(ratio <= LIMITS.maxFirstPictureRatio,
      `first picture prepared-off ${report.firstPicturePreparedMs} ms vs absent ${report.firstPictureAbsentMs} ms (${ratio.toFixed(3)}x > ${LIMITS.maxFirstPictureRatio}x)`);
  }
  for (const step of report.steps) checkSwitchStep(step, { ready: Boolean(step.ready) });
}
