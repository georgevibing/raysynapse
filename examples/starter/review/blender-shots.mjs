// SPDX-License-Identifier: MIT
// Compare the film shots of an imported level with where Blender had the cameras, frame by frame.
// Limits, fixed before the first run: 1 mm, 0.001 rad, a field of view within 0.0005 rad, a focus within 5 mm.
//   blender --background --factory-startup --python examples/starter/review/blender-shots.py -- out/shots.glb
//   node examples/starter/review/blender-shots.mjs out/shots.glb
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { decodeLevel, importLevel, levelReport } from '../../../raysynapse/animation/level.mjs';

const input = process.argv[2];
if (!input || process.argv.length > 3) {
  console.error('Usage: node examples/starter/review/blender-shots.mjs out/shots.glb');
  process.exit(2);
}
const { blender, actions, aspect, truth } = JSON.parse(readFileSync(input.replace(/\.glb$/, '.json'), 'utf8'));
const scratch = mkdtempSync(join(tmpdir(), 'blender-shots-')), problems = [];
const need = (ok, what) => ok || problems.push(what);
const minus = (a, b) => a.map((x, i) => x - b[i]), dot = (a, b) => a.reduce((sum, x, i) => sum + x * b[i], 0), unit = (v) => v.map((x) => x / Math.hypot(...v));
try {
  const file = join(scratch, 'shots.level');
  const result = await importLevel(input, file);
  for (const line of levelReport(input, result)) console.log(line);
  const { shots } = decodeLevel(readFileSync(file), file), by = Object.fromEntries(shots.map((shot) => [shot.name, shot]));
  const order = shots.map((shot) => shot.name).join(', ');
  // Without markers the still camera begins at 0.
  need(order === (actions ? 'Hold, Arrive, Ride, Watch' : 'Arrive, Ride, Watch, Zoom, Hold'), `The shots are ${order}`);
  need(!result.notes.length, `The import has notes: ${result.notes.join(' ')}`);
  for (const [name, frames] of Object.entries(truth)) {
    const shot = by[name], worst = { eye: 0, turn: 0, yfov: 0, focus: 0 };
    if (!shot) continue;
    // A marker's shot lasts until the next marker, one frame longer than its last picture.
    const length = shot.seconds || shot.keys.at(-1).at, wanted = actions && name !== 'Hold' ? frames.at(-1).at : frames.length / 24;
    need(Math.abs(length - wanted) < 1e-3, `${name} takes ${length} s, not ${wanted}`);
    need(Math.abs(shot.frame - aspect) < 1e-3, `${name} has a frame of ${shot.frame}, not ${aspect}`);
    for (const want of frames) {
      const key = shot.keys.reduce((a, b) => (Math.abs(b.at - want.at) < Math.abs(a.at - want.at) ? b : a));
      if (Math.abs(key.at - want.at) > 1e-3 && shot.keys.length > 1) {
        need(false, `${name} has no key at ${want.at.toFixed(3)} s`);
        break;
      }
      const way = minus(key.target, key.eye), f = unit(way), flat = Math.hypot(f[0], f[2]);
      const side = [-f[2] / flat, 0, f[0] / flat], top = [-f[1] * side[2], flat, f[1] * side[0]];
      const up = top.map((x, i) => x * Math.cos(key.roll) + side[i] * Math.sin(key.roll));
      worst.eye = Math.max(worst.eye, Math.hypot(...minus(key.eye, want.eye)));
      worst.turn = Math.max(worst.turn, Math.hypot(...minus(f, want.forward)), Math.hypot(...minus(up, want.up)));
      worst.yfov = Math.max(worst.yfov, Math.abs(2 * Math.atan(12 / key.focal) - want.yfov));
      if (name === 'Arrive') worst.focus = Math.max(worst.focus, Math.abs(dot(way, f) - want.face));
      if (name === 'Ride') worst.focus = Math.max(worst.focus, Math.abs(dot(way, f) - 3.5));
    }
    console.log(`${name}: ${frames.length} frames, off by at most ${(worst.eye * 1000).toFixed(3)} mm, ${worst.turn.toFixed(6)} rad, lens ${worst.yfov.toFixed(6)} rad, focus ${(worst.focus * 1000).toFixed(3)} mm`);
    need(worst.eye <= 0.001 && worst.turn <= 0.001 && worst.yfov <= 0.0005 && worst.focus <= 0.005, `${name} is not where Blender has it`);
  }
  need(Math.abs((by.Arrive?.keys[0].stop ?? 0) - 2.8) < 1e-3 && by.Arrive?.handheld === 0.5, 'Arrive has lost its stop or its hand-held look');
  need(by.Ride?.keys[0].stop === 4, 'Ride has lost its stop');
} finally {
  rmSync(scratch, { recursive: true, force: true });
}
if (problems.length) {
  console.error(problems.map((p) => `FAIL ${p}`).join('\n'));
  process.exit(1);
}
console.log(`Every film shot follows Blender ${blender}.`);
