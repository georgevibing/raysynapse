// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import { parkedFog } from '../examples/kit-check/fog.mjs';

test('fog distinguishes frozen gates, improvements, records and regressions', () => {
  for (const games of [true, false]) for (const web of [true, false]) {
    for (const name of ['pan', 'stability', 'target', 'resize']) {
      const rate = value => parkedFog(name, value, games, web);
      const { record, limit } = rate(0);
      assert.equal(limit, name === 'stability' ? 1 : 2);
      assert.equal(rate(limit).status, 'passes');
      assert.equal(rate(record).status, 'at its record');
      assert.equal(rate((limit + record) / 2).status, 'improved, still parked');
      assert.equal(rate(record + .00001).status, 'REGRESSED');
      assert.throws(() => rate(NaN), /Invalid fog measurement/);
    }
  }
  assert.equal(parkedFog('other', 3), null);
  assert.equal(parkedFog('stability', 1.485, false, false).status, 'REGRESSED');
  assert.equal(parkedFog('stability', 1.485, false, true).status, 'improved, still parked');
});
