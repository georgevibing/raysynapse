#!/usr/bin/env node
// Usage: node examples/model-viewer/metrics/rig-bounds.mjs <frames.json> (exit 0 pass, 1 fail, 2 invalid).
// Limits: rigMinimum/rigMaximum are conservative 8-corner actor AABBs (QA metadata, not pixel checks);
//   requires identical model bounds and shadowCenter/shadowExtent across frames, excess <= 1e-5 m.
// Recovery: exit 2 -> re-capture fresh rig frames.json; exit 1 -> inspect reported tick/clip in viewer.
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

export const OVERFLOW_LIMIT = 1e-5;
const AXES = ['x', 'y', 'z'];
const isVec3 = v => Array.isArray(v) && v.length === 3 && v.every(Number.isFinite);
const sameVec3 = (a, b) => a[0] === b[0] && a[1] === b[1] && a[2] === b[2];

function checkBox(lo, hi, name, i) {
  if (!isVec3(lo) || !isVec3(hi)) throw new Error(`Frame ${i}: invalid ${name} bounds`);
  for (let a = 0; a < 3; ++a)
    if (lo[a] > hi[a]) throw new Error(`Frame ${i}: inverted ${name} bounds on ${AXES[a]}`);
}

export function analyzeRigBounds(raw) {
  const rows = Array.isArray(raw) ? raw : raw?.rows;
  if (!Array.isArray(rows) || !rows.length) throw new Error('Expected non-empty frames array');
  let modelMin, modelMax, shadowCenter, shadowExtent, worst = null, firstOffender = null;

  for (let i = 0; i < rows.length; ++i) {
    const v = rows[i]?.view;
    if (!v || typeof v !== 'object') throw new Error(`Frame ${i}: missing view`);
    checkBox(v.rigMinimum, v.rigMaximum, 'rig', i);
    checkBox(v.modelMinimum, v.modelMaximum, 'model', i);
    if (!isVec3(v.shadowCenter)) throw new Error(`Frame ${i}: invalid shadowCenter`);
    if (!Number.isFinite(v.shadowExtent) || v.shadowExtent <= 0) throw new Error(`Frame ${i}: invalid shadowExtent`);
    if (!Number.isInteger(v.rigClip) || v.rigClip < -1) throw new Error(`Frame ${i}: invalid rigClip`);
    if (!Number.isFinite(v.rigTime) || v.rigTime < 0) throw new Error(`Frame ${i}: missing or invalid rigTime`);

    const tick = Number.isInteger(rows[i].tick) ? rows[i].tick : i;
    const clip = v.rigClip;
    if (i === 0) {
      ({ modelMinimum: modelMin, modelMaximum: modelMax, shadowCenter, shadowExtent } = v);
    } else {
      if (!sameVec3(v.modelMinimum, modelMin) || !sameVec3(v.modelMaximum, modelMax))
        firstOffender ??= { reason: 'model-bounds', tick, clip };
      if (!sameVec3(v.shadowCenter, shadowCenter) || v.shadowExtent !== shadowExtent)
        firstOffender ??= { reason: 'shadow', tick, clip };
    }
    for (let a = 0; a < 3; ++a) {
      for (const [axis, overflow] of [
        [`-${AXES[a]}`, v.modelMinimum[a] - v.rigMinimum[a]],
        [`+${AXES[a]}`, v.rigMaximum[a] - v.modelMaximum[a]],
      ]) {
        if (!worst || overflow > worst.overflow) worst = { axis, tick, clip, overflow };
        if (overflow > OVERFLOW_LIMIT) firstOffender ??= { reason: 'overflow', axis, tick, clip, overflow };
      }
    }
  }
  return { ok: !firstOffender, count: rows.length, worst, firstOffender };
}

export function formatReport({ ok, count, worst, firstOffender }) {
  const off = !firstOffender ? 'none' : firstOffender.reason === 'overflow'
    ? `${firstOffender.axis} tick=${firstOffender.tick} clip=${firstOffender.clip} overflow=${firstOffender.overflow.toFixed(6)} m`
    : `${firstOffender.reason} tick=${firstOffender.tick} clip=${firstOffender.clip}`;
  return [
    `count: ${count}`,
    `worst: ${worst.axis} tick=${worst.tick} clip=${worst.clip} overflow=${worst.overflow.toFixed(6)} m`,
    `first-offender: ${off}`,
    `result: ${ok ? 'PASS' : 'FAIL'}`,
  ].join('\n');
}

if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href) {
  if (process.argv.length !== 3) {
    console.error('Usage: node examples/model-viewer/metrics/rig-bounds.mjs <frames.json>');
    process.exitCode = 2;
  } else try {
    const res = analyzeRigBounds(JSON.parse(fs.readFileSync(process.argv[2], 'utf8')));
    console.log(formatReport(res));
    process.exitCode = res.ok ? 0 : 1;
  } catch (err) {
    console.error(err.message);
    process.exitCode = 2;
  }
}
