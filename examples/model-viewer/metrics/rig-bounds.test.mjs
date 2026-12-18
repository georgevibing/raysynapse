import test from 'node:test';
import assert from 'node:assert/strict';
import { OVERFLOW_LIMIT, analyzeRigBounds, formatReport } from './rig-bounds.mjs';

const frame = (overrides = {}) => ({ view: {
  rigTime: 0, rigClip: 0, rigMinimum: [-0.4, 0.1, -0.3], rigMaximum: [0.4, 1.9, 0.3],
  modelMinimum: [-0.5, 0.0, -0.5], modelMaximum: [0.5, 2.0, 0.5],
  shadowCenter: [0, 1, 0], shadowExtent: 1.5, ...overrides,
} });

test('Passes within 1e-5 m and preserves negative margin without snapping to zero', () => {
  const inside = analyzeRigBounds([frame()]);
  assert.equal(inside.ok, true);
  assert.equal(inside.count, 1);
  assert.equal(inside.firstOffender, null);
  assert.ok(inside.worst.overflow < 0 && Math.abs(inside.worst.overflow + 0.1) < 1e-12);
  assert.match(formatReport(inside), /^count: 1\nworst: .*overflow=-0\.100000 m\nfirst-offender: none\nresult: PASS$/);
  const edge = analyzeRigBounds({ rows: [
    frame({ modelMaximum: [0, 2, 0], rigMaximum: [OVERFLOW_LIMIT, 2, 0], rigClip: -1 }),
  ] });
  assert.equal(edge.ok, true);
  assert.equal(edge.worst.overflow, OVERFLOW_LIMIT);
});

test('Fails on overflow > 1e-5 m and reports worst case and first offender', () => {
  const res = analyzeRigBounds([
    frame({ rigTime: 0 }),
    frame({ rigTime: 0.5, rigClip: 0, rigMinimum: [-0.50005, 0, -0.5] }),
    frame({ rigTime: 1.0, rigClip: 2, rigMaximum: [0.4, 2.025, 0.4] }),
  ]);
  assert.equal(res.ok, false);
  assert.deepEqual([res.firstOffender.reason, res.firstOffender.axis, res.firstOffender.tick], ['overflow', '-x', 1]);
  assert.ok(Math.abs(res.firstOffender.overflow - 0.00005) < 1e-12);
  assert.deepEqual([res.worst.axis, res.worst.tick, res.worst.clip], ['+y', 2, 2]);
  assert.ok(Math.abs(res.worst.overflow - 0.025) < 1e-12);
  assert.match(formatReport(res), /first-offender: -x tick=1 clip=0.*\nresult: FAIL$/);
});

test('Requires exact shadowCenter, shadowExtent and model bounds across frames', () => {
  for (const [patch, reason] of [
    [{ shadowCenter: [1e-7, 1, 0] }, 'shadow'],
    [{ shadowExtent: 1.5 + 1e-7 }, 'shadow'],
    [{ modelMaximum: [0.5 + 1e-7, 2.0, 0.5] }, 'model-bounds'],
  ]) {
    const res = analyzeRigBounds([frame(), frame({ rigTime: 0.1, rigClip: 1, ...patch })]);
    assert.equal(res.ok, false);
    assert.deepEqual(res.firstOffender, { reason, tick: 1, clip: 1 });
    assert.match(formatReport(res), new RegExp(`first-offender: ${reason} tick=1 clip=1\\nresult: FAIL$`));
  }
});

test('Rejects missing, nonfinite, inverted bounds, invalid clip, missing time or bad extent', () => {
  for (const bad of [null, [], { rows: [] }, [{}], [{ view: null }]]) assert.throws(() => analyzeRigBounds(bad));
  for (const patch of [
    { rigMinimum: undefined }, { rigMaximum: [0, NaN, 0] }, { rigMinimum: [0.6, 0, 0], rigMaximum: [0.4, 1, 1] },
    { modelMinimum: [1, 0, 0], modelMaximum: [0, 1, 1] }, { rigClip: -2 }, { rigClip: 0.5 }, { rigClip: undefined },
    { rigTime: undefined }, { rigTime: -0.1 }, { rigTime: Infinity },
    { shadowCenter: [0, 1] }, { shadowExtent: 0 }, { shadowExtent: -1 }, { shadowExtent: NaN },
  ]) assert.throws(() => analyzeRigBounds([frame(patch)]), JSON.stringify(patch));
});
