// SPDX-License-Identifier: MIT
// Verify the reference path separately from reflect.mjs, which grades the images.
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';

function expected(shot) {
  if (/^(empty-off|thin-reference|block-reference|off-reserved|off-absent|noise-off-\d+)$/.test(shot)) return 0;
  if (/^(noise(-flicker)?|crossing)-[1-9]\d*$/.test(shot) || shot === 'ball-exact') return 1;
  if (shot === 'cut-fresh') return 2;
  if (shot === 'cut' || shot === 'cut-uncut') return 62;
  if (shot.startsWith('ball')) return 40;
  if (shot.startsWith('strength-') && shot !== 'strength-before') return 61;
  if (shot.startsWith('target')) return 120;
  return 60;
}

function verify(shots, tsv, log) {
  const [header, ...rows] = tsv.trim().split(/\r?\n/);
  assert.equal(header, 'shot\tdispatches\tadapter');
  assert.equal(shots.length, 198);
  assert.equal(rows.length, shots.length);
  let total = 0;
  rows.forEach((row, i) => {
    const [shot, count, device] = row.split('\t');
    assert.equal(shot, shots[i]);
    assert.equal(device, 'NVIDIA GeForce RTX 4090', shot);
    assert.equal(Number(count), expected(shot), shot);
    total += Number(count);
  });
  assert.equal(total, 3988);
  assert.match(log, /SSSR 1\.5 D3D12 view=0 960x540 4x sky=1/);
  for (const view of [0, 1, 2]) assert(log.includes('SSSR 1.5 D3D12 view=' + view + ' 960x540 1x sky=128'));
  assert(log.includes('AMD FidelityFX SSSR 1.5 D3D12 dispatches ' + total + ' NVIDIA GeForce RTX 4090'));
}

const dir = process.env.KIT_CHECK_SSSR_CAPTURE;
test('SSSR dispatches on the active reflection frames of each view',
  { skip: !dir && 'Set KIT_CHECK_SSSR_CAPTURE to the saved comparison directory' }, () => {
    const { shots } = JSON.parse(readFileSync(join(dir, 'reflections.json'), 'utf8'));
    const tsv = readFileSync(join(dir, 'sssr.tsv'), 'utf8');
    const log = readFileSync(dir + '.log', 'utf8');
    assert.equal(readFileSync(dir + '.err', 'utf8').trim(), '', 'D3D12 diagnostics');
    verify(shots, tsv, log);
    const files = new Set(readdirSync(dir).filter(name => name.endsWith('.png')));
    for (const shot of shots) assert(files.delete(shot + '.png'), shot);
    assert.equal(files.size, 0, 'Unexpected frames');
    assert.throws(() => verify(shots, tsv.replace('mirror\t60', 'mirror\t0'), log), /mirror/);
    assert.throws(() => verify(shots, tsv.replace('off-reserved\t0', 'off-reserved\t60'), log), /off-reserved/);
    assert.throws(() => verify(shots, tsv.replace('target-alone\t120', 'target-alone\t60'), log), /target-alone/);
  });
