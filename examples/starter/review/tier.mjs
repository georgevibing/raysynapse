// SPDX-License-Identifier: MIT
// node examples/starter/review/tier.mjs <unmodified scratch game>
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

assert(process.argv[2], 'Supply a generated scratch game');
const cwd = resolve(process.argv[2]);
const file = join(cwd, 'raster.hpp');
const original = readFileSync(file, 'utf8');
assert.equal(original.replaceAll('\r\n', '\n'), readFileSync(new URL('../template/raster.hpp', import.meta.url), 'utf8').replaceAll('\r\n', '\n'),
  'Use a fresh scratch game with an unmodified tier table');
const fogged = original.replace('4, 1024, 80, 0, .01f', '4, 1024, 80, 8, .01f');
assert.notEqual(original, fogged, 'Missing High tier');
try {
  writeFileSync(file, fogged);
  const check = spawnSync(process.execPath, ['dev.mjs', 'check', '--json'], { cwd, encoding: 'utf8', stdio: ['ignore', 'pipe', 'inherit'] });
  process.stdout.write(check.stdout);
  assert.equal(check.status, 0);
  const report = JSON.parse(check.stdout);
  assert(report.ok);
  for (const player of Object.values(report.players)) {
    const { rendering } = JSON.parse(readFileSync(player.state, 'utf8'));
    assert.equal(rendering.cascades, 4);
    assert.equal(rendering.fog, true);
  }
} finally {
  assert.equal(readFileSync(file, 'utf8'), fogged, 'Concurrent edit detected. Leaving raster.hpp untouched');
  writeFileSync(file, original);
}
