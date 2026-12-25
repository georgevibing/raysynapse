// SPDX-License-Identifier: MIT
// check.mjs --culling: a walk with Quality::occlusionCulling (culling.hpp) against the same walk without it.
// Chosen before the first run:
//  - every picture is the same byte for byte;
//  - the state names what runs, and what is in the way without it;
//  - it leaves out at least a quarter of what it tests on the walk, or the pictures prove nothing;
//  - each moment shows a picture of its own.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

export function checkCulling(dir) {
  const { shots, equal, states } = JSON.parse(readFileSync(join(dir, 'culling.json'), 'utf8'));
  const images = new Map(shots.map((name) => [name, PNG.sync.read(readFileSync(join(dir, `${name}.png`)))]));
  const failures = [];
  const apart = (a, b) => {
    const x = images.get(a), y = images.get(b);
    assert.deepEqual([x.width, x.height], [y.width, y.height]);
    let count = 0, most = 0;
    for (let i = 0; i < x.data.length; i += 4) {
      const d = Math.max(Math.abs(x.data[i] - y.data[i]), Math.abs(x.data[i + 1] - y.data[i + 1]), Math.abs(x.data[i + 2] - y.data[i + 2]));
      count += d > 0, most = Math.max(most, d);
    }
    return { count, most };
  };
  let before;
  for (const [on, off] of equal) {
    const { count, most } = apart(on, off), state = states[on];
    console.log(`${on.padEnd(18)} ${count} pixels differ up to ${most}, ${state.hidden} of ${state.tested} hidden, ${state.triangles} triangles`);
    if (count) failures.push(`${on} is not the picture without it: ${count} pixels up to ${most}`);
    if (state.technique !== 'occlusion' || state.reason || !state.bytes) failures.push(`${on}: ${JSON.stringify(state)}`);
    // A view that gains little rests between two tests, and then its picture proves nothing. The larger hidden::COST.
    if (!on.endsWith('-turn') && !(state.triangles > 2 * images.get(on).width * images.get(on).height)) failures.push(`${on} rests: ${JSON.stringify(state)}`);
    if (on.endsWith('-further') && !(state.hidden >= .25 * state.tested && state.tested > 40)) failures.push(`${on} hides little: ${JSON.stringify(state)}`);
    if (states[off].technique !== 'view' || !states[off].reason.includes('is off') || states[off].hidden) failures.push(`${off}: ${JSON.stringify(states[off])}`);
    if (before?.split('-')[0] === on.split('-')[0] && apart(before, on).count < 5000) failures.push(`${on} shows what ${before} shows`);
    before = on;
  }
  assert.equal(failures.length, 0, `\n${failures.join('\n')}`);
  console.log(`culling: ${equal.length} pairs passed`);
}
