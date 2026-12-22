// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';

// Keep the order of roomcheck::modes for the browser entry point.
export const modes = ['off', 'shared', 'automatic', 'low', 'enhanced', 'probes'];

export function technique(mode, active, web = false) {
  assert(modes.includes(mode), 'Unexpected diffuse mode ' + mode);
  if (!web && mode === 'enhanced' && active === 'rayTraced') return;
  assert.equal(active, mode === 'off' ? 'off' : mode === 'probes' ? 'probes' : 'surface', mode + ' technique');
}
