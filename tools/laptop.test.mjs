// Checks the output of examples/kit-check/laptop.mjs. No build, browser or graphics card.
import assert from "node:assert/strict";
import {test} from "node:test";
import {lampTimes} from "../examples/kit-check/lamps.js";
import {withoutPaths} from "../examples/kit-check/laptop.mjs";

test("the file of the times names no folder of its owner", () => {
  const text = "at C:/Users/anna/rs/a.mjs, C:\\Users\\anna\\rs\\b.mjs and C:\\Users\\anna\\c.mjs";
  assert.equal(withoutPaths(text, ["C:\\Users\\anna\\rs", "C:\\Users\\anna"]), "at ./a.mjs, .\\b.mjs and ~\\c.mjs");
});

// A graphics card whose clock says stamp(i). Each frame leaves one stamp before it and one after it.
async function timesWith(stamp) {
  Object.assign(globalThis, {window: {errors: []}, GPUBufferUsage: {}, GPUMapMode: {}});
  const encoder = {beginComputePass: () => ({end() {}}), finish: () => 0, resolveQuerySet() {}, copyBufferToBuffer() {}};
  const device = {
    createQuerySet: () => ({}), createCommandEncoder: () => encoder,
    createBuffer: ({size}) => ({mapAsync: async () => {}, unmap() {}, getMappedRange: () => BigUint64Array.from({length: size / 8}, (_, i) => stamp(i)).buffer}),
    queue: {submit() {}, onSubmittedWorkDone: async () => {}},
  };
  const plan = {stages: [{name: "Low", cases: [0, 1]}], cases: [{name: "plain", plain: 0}, {name: "one shadow", plain: 0}]};
  const mod = {UTF8ToString: text => text, _lampsPlan: () => JSON.stringify(plan), _lampsOpen: () => 1, _lampsDraw: () => { device.queue.submit([0]); return 1; }};
  return lampTimes(mod, device, () => {}, true);
}

test("a graphics card without a usable clock stops the times of the lamps", async () => {
  const good = i => BigInt(1e6 + i * 2e6);
  assert.deepEqual((await timesWith(good))[0].rows.map(row => row.frame), [2, 2]);
  for (const bad of [() => 0n, i => i % 2 ? 0n : good(i), i => i % 2 ? good(i) : 0n, i => i === 3 ? 1n : good(i)])
    await assert.rejects(timesWith(bad), /gave no usable time/);
});
