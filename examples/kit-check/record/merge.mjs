// SPDX-License-Identifier: MIT
// Combine a thin-geometry capture with an independent nearest-draw pass.
// The colour run owns every field apart from the unsigned draw plane.
import assert from 'node:assert/strict';
import { appendFileSync, copyFileSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { gunzipSync, gzipSync } from 'node:zlib';
import { fixedBytes } from './format.mjs';

export function mergeTick(colour, identity, meta, name, report) {
  const count = meta.width * meta.height * meta.samples;
  assert.equal(colour.length, fixedBytes + count * 20, name);
  assert.equal(identity.length, colour.length, name);
  const motion = 768 + 8 * count, ids = motion + 8 * count;
  // Match coverage and both depths exactly. Velocity can differ at half
  // rounding boundaries between PSOs. Log every changed word and keep the
  // original velocities and exposure exclusively from the colour pass.
  assert(colour.subarray(0, 768).equals(identity.subarray(0, 768)), name + ' frame constant mismatch');
  if (!colour.subarray(motion, ids).equals(identity.subarray(motion, ids))) {
    const differences = [];
    for (let sample = 0; sample < count; ++sample) {
      const start = motion + sample * 8;
      assert.equal(colour.readUInt32LE(start + 4), identity.readUInt32LE(start + 4), name + ' depth mismatch');
      if (colour.readUInt32LE(start) === identity.readUInt32LE(start)) continue;
      const velocity = bytes => [bytes.readUInt16LE(start), bytes.readUInt16LE(start + 2)];
      differences.push({ sample, colour: velocity(colour), identity: velocity(identity) });
    }
    report({ name, differences });
  }
  identity.copy(colour, ids, ids, ids + count * 4);
  return colour;
}

function merge(colour, identity, out) {
  const steps = dir => JSON.parse(readFileSync(join(dir, 'record.json'))).steps;
  const primary = steps(colour), ids = steps(identity);
  assert.equal(primary.length, ids.length);
  mkdirSync(out);
  const log = join(out, 'velocity.jsonl');
  writeFileSync(log, '', { flag: 'wx' });
  const report = row => appendFileSync(log, JSON.stringify(row) + '\n');
  const put = (path, data) => writeFileSync(join(out, path), data, { flag: 'wx' });
  let ticks = 0;
  for (const [i, step] of primary.entries()) {
    const other = ids[i];
    assert.equal(step.observation, 'colour');
    assert.equal(other.observation, 'identity');
    assert(/^[a-z0-9-]+$/.test(step.name) && step.name === other.name);
    assert.deepEqual({ ...step, observation: null, gains: null }, { ...other, observation: null, gains: null });
    step.observation = 'paired';
    for (let t = 0; step.layer !== 'foreground' && t < step.frames; ++t) {
      const file = step.name + '-' + t + '.png';
      copyFileSync(join(colour, file), join(out, file));
    }
    if (step.event === 'reference') continue;
    assert(step.thin && step.inputs.length === step.frames && step.other.length === (step.route === 2 ? step.frames : 0));
    mkdirSync(join(out, step.name));
    for (const key of ['inputs', 'other']) {
      for (const [t, meta] of step[key].entries()) {
        const path = join(step.name, t + (key === 'other' ? '-other' : '') + '.bin.gz');
        const read = dir => gunzipSync(readFileSync(join(dir, path)), { maxOutputLength: meta.bytes });
        put(path, gzipSync(mergeTick(read(colour), read(identity), meta, path, report), { level: 1 }));
        ++ticks;
      }
    }
    put(join(step.name, 'step.json'), JSON.stringify(step) + '\n');
    console.log(step.name, ticks);
  }
  put('temporal.json', JSON.stringify({ steps: primary.map(({ inputs, other, ...rest }) => rest) }) + '\n');
  put('record.json', JSON.stringify({ steps: primary }) + '\n');
  console.log('Matched frame constants and depth for', ticks, 'inputs. Velocity comparisons in', log);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  if (process.argv.length !== 5) throw Error('Usage: node merge.mjs <colour> <identity> <new directory>');
  merge(...process.argv.slice(2));
}
