// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { PNG } from 'pngjs';
import { crossingChecks } from './reflect.mjs';

test('a dark floor alone cannot pass the transition or supply its own reference', t => {
  const temp = () => {
    const dir = mkdtempSync(join(tmpdir(), 'kit-reflection-'));
    t.after(() => rmSync(dir, { recursive: true, force: true }));
    return dir;
  };
  const make = (green, wall, jump = false) => {
    const dir = temp();
    const save = (shot, grey, extra = 0) => {
      const img = new PNG({ width: 10, height: 10 });
      for (let i = 0; i < 400; i += 4) img.data.set([grey, grey + extra, grey, 255], i);
      writeFileSync(join(dir, shot + '.png'), PNG.sync.write(img));
    };
    save('crossing-empty', 0);
    save('crossing-exact', 0, 60);
    save('crossing-baked', 0, 60);
    save('room-open', 130);
    save('room-dark', wall);
    for (let i = 0; i <= 40; ++i) save('crossing-' + i, 0, jump && i === 17 ? 0 : green);
    return dir;
  };
  const log = { width: 10, height: 10, roomPx: [5, 5], crossing: Array.from({ length: 41 },
    (_, i) => ({ shot: 'crossing-' + i, px: [5, 5], outside: i >= 22 })) };
  const reference = make(60, 2), dark = make(0, 2);
  const failed = dir => crossingChecks(dir, log, reference).filter(r => !r.pass).map(r => r.check);
  assert.deepEqual(failed(make(60, 4)), []);
  assert.deepEqual(failed(dark), ['crossing-outside']);
  assert.deepEqual(failed(make(60, 2, true)), ['crossing-step']);
  assert.deepEqual(failed(make(60, 5)), ['room-dark']);
  assert.throws(() => crossingChecks(dark, log, dark), /Inconclusive reference/);
  assert.throws(() => crossingChecks(dark, { ...log, crossing: log.crossing.slice(1) }), /complete/);
});
