// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import { firstDraw } from './web/start.mjs';

// The unbuilt example contains no first-draw.js. Importing it before the device
// is ready would fail with a module resolution error instead of the guidance.
test('WebGPU must be available before requesting an application', async () => {
  await assert.rejects(firstDraw(undefined), /WebGPU.*HTTPS or localhost/);
  await assert.rejects(firstDraw({ requestAdapter: async () => null }), /hardware acceleration/);
  const fallback = { info: { isFallbackAdapter: true } };
  await assert.rejects(firstDraw({ requestAdapter: async () => fallback }), /hardware acceleration/);
});

test('a refused WebGPU device explains how to recover', async () => {
  const requestAdapter = async () => ({
    async requestDevice() { throw new Error('device unavailable'); },
  });
  await assert.rejects(firstDraw({ requestAdapter }), /driver and reload.*device unavailable/);
});
