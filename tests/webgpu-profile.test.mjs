// SPDX-License-Identifier: MIT
// Tests which browser adapters the image profiles accept. Needs no browser.
import assert from 'node:assert/strict';
import {test} from 'node:test';
import {hardwareAdapter} from './webgpu-profile.mjs';

test('a hardware GPU of every vendor is accepted', () => {
  const hardware = (vendor, architecture, description = '') => ({vendor, architecture, description, isFallbackAdapter: false});
  const devices = [{vendorId: 0x1002, vendorString: 'AMD', deviceString: 'AMD Radeon(TM) Graphics'}, {vendorId: 0x10de, vendorString: 'NVIDIA', deviceString: 'NVIDIA GeForce RTX 4090'}];
  assert.equal(hardwareAdapter(hardware('nvidia', 'lovelace'), devices), 'NVIDIA GeForce RTX 4090');
  assert.equal(hardwareAdapter(hardware('apple', 'metal-3'), [{vendorId: 0x106b, vendorString: 'Apple', deviceString: 'Apple M5'}]), 'Apple M5');
  assert.equal(hardwareAdapter(hardware('apple', 'metal-3'), []), 'apple metal-3');
  assert.equal(hardwareAdapter(hardware('qualcomm', 'adreno-7xx', 'Adreno X1-85'), []), 'Adreno X1-85');
  assert.equal(hardwareAdapter(hardware('', ''), devices), 'an unnamed GPU');
});

test('a software adapter is refused', () => {
  for (const info of [
    {vendor: 'google', architecture: 'swiftshader', description: '', isFallbackAdapter: true},
    {vendor: 'apple', architecture: 'metal-3', description: ''},
    {vendor: 'microsoft', architecture: '', description: 'Microsoft Basic Render Driver', isFallbackAdapter: false},
    {vendor: 'google', architecture: 'swiftshader', description: '', isFallbackAdapter: false},
  ]) assert.throws(() => hardwareAdapter(info, []), /Hardware WebGPU required/, JSON.stringify(info));
  // Chrome names Google as the vendor of hardware too, so the name can come from another GPU.
  const swiftshader = {vendor: 'google', architecture: 'swiftshader', description: '', isFallbackAdapter: false};
  assert.throws(() => hardwareAdapter(swiftshader, [{vendorString: 'Google Inc. (NVIDIA)', deviceString: 'NVIDIA GeForce RTX 4090'}]), /Hardware WebGPU required/);
});
