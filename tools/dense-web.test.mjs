// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';

const script = join(import.meta.dirname, '../examples/kit-check/reference/dense-web.mjs'), source = readFileSync(script, 'utf8');
const says = (...args) => {
  const { status, stderr } = spawnSync(process.execPath, [script, ...args], { encoding: 'utf8' });
  assert.equal(status, 1);
  return stderr;
};

test('the timing script refuses a switch that would do nothing', () => {
  assert.match(says('player', 'scene', 'out', '--flow'), /--flow needs --time/);
  assert.match(says('player', 'scene', 'out', '--time', '--flw'), /--flw is not a switch.*--flow/);
  assert.match(says('player', '--time', '--flow'), /Usage: .*--time \[--medium\] \[--reverse\] \[--flow\]/);
});

test('its help and the guide name every switch', () => {
  const known = source.match(/const known = \[(.*)\]/)[1].match(/--\w+/g), help = source.slice(0, source.indexOf('import '));
  const guide = readFileSync(join(import.meta.dirname, '../examples/kit-check/reference/README.md'), 'utf8').split('\n').filter((line) => line.startsWith('node dense-web.mjs')).join('\n');
  for (const name of known) for (const text of [help, guide]) assert.ok(text.includes(name), name);
});
