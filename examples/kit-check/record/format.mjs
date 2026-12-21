// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { gzipSync } from 'node:zlib';

export const headerSize = 128;
export const fixedBytes = 768 + 112 + 32;

export function decodeHeader(data) {
  assert.equal(data.length, headerSize);
  const fields = ['width', 'height', 'samples', 'target', 'tick', 'hostCut', 'reset', 'linear', 'sceneWidth', 'sceneHeight'];
  const header = Object.fromEntries(fields.map((key, i) => [key, data.readUInt32LE(4 * i)]));
  const { width, height, samples, target, tick, sceneWidth, sceneHeight } = header;
  assert([1, 4].includes(samples) && [0, 1, 0xffffffff].includes(target));
  assert(width <= 320 && height <= 180 && tick < 120);
  assert(sceneWidth && sceneWidth <= width && sceneHeight && sceneHeight <= height);
  const name = data.subarray(40, data.indexOf(0, 40)).toString();
  assert(/^[a-z0-9-]+$/.test(name) && data.at(-1) === 0);
  for (const key of ['hostCut', 'reset', 'linear']) {
    assert(header[key] <= 1);
    header[key] = !!header[key];
  }
  return { name, ...header, bytes: fixedBytes + width * height * samples * 20 };
}

// Native pipe and browser paths both emit Constants then OutputFrame then GPU words.
// On disk move the output settings to the tail so the observer's two raw planes
// follow the camera directly. Identical little-endian layout on both players.
export function encode(payload) {
  return gzipSync(Buffer.concat([
    payload.subarray(0, 768),
    payload.subarray(880, -32),
    payload.subarray(768, 880),
    payload.subarray(-32),
  ]), { level: 1 });
}

export async function collect(pipe, receive) {
  let have = 0, bytes = headerSize, data = Buffer.allocUnsafe(bytes), meta;
  for await (const chunk of pipe) {
    for (let offset = 0; offset < chunk.length;) {
      const n = Math.min(chunk.length - offset, bytes - have);
      chunk.copy(data, have, offset, offset + n);
      offset += n;
      have += n;
      if (have !== bytes) continue;
      if (meta) {
        receive(meta, encode(data));
        meta = null;
        bytes = headerSize;
      } else {
        meta = decodeHeader(data);
        bytes = meta.bytes;
      }
      have = 0;
      data = Buffer.allocUnsafe(bytes);
    }
  }
  assert(!have && !meta, 'Incomplete temporal readback');
}

export function storeInputs(out) {
  const groups = new Map();
  const write = (name, value) => writeFileSync(name, JSON.stringify(value) + '\n', { flag: 'wx' });
  return {
    receive({ name, ...input }, gzip) {
      if (!groups.has(name)) {
        groups.set(name, { inputs: [], other: [] });
        mkdirSync(join(out, name));
        console.log('Recording', name);
      }
      const second = input.target === 1;
      const list = groups.get(name)[second ? 'other' : 'inputs'];
      assert.equal(list.length, input.tick, 'Missing tick in ' + name);
      assert.equal(gzip.readUInt32LE(gzip.length - 4), input.bytes, 'Unexpected gzip size');
      writeFileSync(join(out, name, input.tick + (second ? '-other' : '') + '.bin.gz'), gzip, { flag: 'wx' });
      list.push(input);
    },
    finish(steps) {
      for (const step of steps) {
        if (step.event === 'reference') continue;
        const { inputs, other } = groups.get(step.name) ?? {};
        assert.equal(inputs?.length, step.frames, 'Missing sequence ' + step.name);
        assert.equal(other.length, step.route === 2 ? step.frames : 0);
        for (const input of inputs)
          assert.equal(input.target, step.route ? 0 : 0xffffffff);
        Object.assign(step, { inputs, other });
        write(join(out, step.name, 'step.json'), step);
        groups.delete(step.name);
      }
      assert.equal(groups.size, 0);
      write(join(out, 'record.json'), { steps });
    },
  };
}
