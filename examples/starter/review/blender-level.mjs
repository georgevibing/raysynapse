// SPDX-License-Identifier: MIT
// Check what blender-level.py exported: import the .glb as a level and compare its lights,
// cameras and custom properties with what the script authored in Blender. Limits are fixed here
// before any run: light colour and intensity within 1%, camera field of view within 0.1°.
//   blender --background --factory-startup --python examples/starter/review/blender-level.py -- out/level.glb
//   node examples/starter/review/blender-level.mjs out/level.glb
// An export made with --plain (Emission nodes left at their defaults) must fail the light checks.
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { decodeLevel, importLevel } from '../../../raysynapse/animation/level.mjs';

const input = process.argv[2];
if (!input || process.argv.length > 3) {
  console.error('Usage: node examples/starter/review/blender-level.mjs out/level.glb');
  process.exit(2);
}

// Blender's Unitless export: a sun of strength S gives S lux; a point or spot of P watts gives P / 4π cd.
const expected = {
  lights: [
    { name: 'Sun', type: 'directional', colour: [1, 0.9, 0.8], intensity: 3 },
    { name: 'Lamp', type: 'point', colour: [1, 0.8, 0.6], intensity: 100 / (4 * Math.PI) },
    { name: 'Spot', type: 'spot', colour: [0.6, 0.8, 1], intensity: 200 / (4 * Math.PI), outer: Math.PI / 6, inner: (Math.PI / 6) * 0.8 },
  ],
  // A 36 mm sensor fitted to the 16:9 width: yfov = 2 atan(18 / 1.7778 / lens).
  cameras: [{ name: 'Overview', lens: 28 }, { name: 'Gate', lens: 50 }],
  properties: { Spawn: { spawn: 'player' }, GateTrigger: { trigger: 'gate', radius: 2.5, count: 3, enabled: true } },
};

const scratch = mkdtempSync(join(tmpdir(), 'blender-level-'));
const problems = [];
try {
  const out = join(scratch, 'level.level');
  await importLevel(input, out);
  const level = decodeLevel(readFileSync(out), out);
  const near = (a, b, limit = 0.01) => Math.abs(a - b) <= limit * Math.max(Math.abs(b), 1e-6);
  for (const want of expected.lights) {
    const got = level.lights.find((l) => l.name === want.name);
    if (!got) {
      problems.push(`light "${want.name}" is missing`);
      continue;
    }
    if (got.type !== want.type) problems.push(`light "${want.name}" has type ${got.type}, expected ${want.type}`);
    if (!want.colour.every((c, i) => near(got.colour[i], c)))
      problems.push(`light "${want.name}" has colour [${got.colour.map((c) => c.toFixed(3))}], expected [${want.colour}]`);
    if (!near(got.intensity, want.intensity)) problems.push(`light "${want.name}" has intensity ${got.intensity.toFixed(4)}, expected ${want.intensity.toFixed(4)}`);
    if (want.outer !== undefined && !(near(got.outer, want.outer) && near(got.inner, want.inner)))
      problems.push(`light "${want.name}" has cone ${got.inner.toFixed(4)} to ${got.outer.toFixed(4)}, expected ${want.inner.toFixed(4)} to ${want.outer.toFixed(4)}`);
  }
  for (const want of expected.cameras) {
    const got = level.cameras.find((c) => c.name === want.name);
    const yfov = 2 * Math.atan(18 / (16 / 9) / want.lens);
    if (!got) problems.push(`camera "${want.name}" is missing`);
    else if (Math.abs(got.yfov - yfov) > (0.1 * Math.PI) / 180) problems.push(`camera "${want.name}" has yfov ${got.yfov.toFixed(4)}, expected ${yfov.toFixed(4)}`);
  }
  for (const [nodeName, props] of Object.entries(expected.properties)) {
    const node = level.nodes.find((n) => n.name === nodeName);
    for (const [key, value] of Object.entries(props)) {
      const got = node?.properties.find((p) => p.key === key);
      if (!got || got.value !== value) problems.push(`"${nodeName}" ${key} is ${got ? JSON.stringify(got.value) : 'missing'}, expected ${JSON.stringify(value)}`);
    }
  }
  const mirrored = level.nodes.filter((n) => n.model >= 0 && det3(n.world) < 0).length;
  if (mirrored !== 1) problems.push(`${mirrored} mirrored placements, expected 1`);
  console.log(`${input}: ${level.models.length} models, ${level.nodes.filter((n) => n.model >= 0).length} placements, ${level.lights.length} lights, ${level.cameras.length} cameras`);
} finally {
  rmSync(scratch, { recursive: true, force: true });
}
if (problems.length) {
  console.error(problems.map((p) => `FAIL ${p}`).join('\n'));
  process.exit(1);
}
console.log('Every light, camera and property matches what Blender authored.');

function det3(m) {
  return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
}
