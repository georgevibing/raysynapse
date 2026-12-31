// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { join, relative, resolve } from 'node:path';
import test from 'node:test';
import { gunzipSync } from 'node:zlib';
import { collect, decodeHeader, fixedBytes, headerSize } from './record/format.mjs';
import { mergeTick } from './record/merge.mjs';
import { observe } from './record/prepare.mjs';

test('paired thin capture retains colour, alpha and exposure and refuses changed depth or camera', () => {
  const { head, body } = packet(4);
  const meta = decodeHeader(head);
  const id = Buffer.from(body);
  id.fill(0, 768, 768 + 32 * 8);
  id.fill(3, 768 + 32 * 16);
  const result = mergeTick(Buffer.from(body), id, meta, 'pair');
  assert.deepEqual(result.subarray(0, 768 + 32 * 16), body.subarray(0, 768 + 32 * 16));
  assert.deepEqual(result.subarray(-144), body.subarray(-144));
  assert.deepEqual(result.subarray(768 + 32 * 16, -144), Buffer.alloc(32 * 4, 3));
  id[768 + 32 * 8] ^= 1;
  const logs = [];
  const same = mergeTick(Buffer.from(body), id, meta, 'pair', row => logs.push(row));
  assert.deepEqual(same, result);
  assert.equal(logs[0].differences[0].sample, 0);
  id[768 + 32 * 8 + 6] ^= 1;
  assert.throws(() => mergeTick(Buffer.from(body), id, meta, 'pair'), /depth mismatch/);
  id[0] ^= 1;
  assert.throws(() => mergeTick(Buffer.from(body), id, meta, 'pair'), /constant mismatch/);
});

function packet(samples, target = 0xffffffff) {
  const head = Buffer.alloc(headerSize);
  [4, 2, samples, target, 0, 1, 1, 0, 2, 1].forEach((value, i) => head.writeUInt32LE(value, 4 * i));
  head.write('pan-scale50-' + samples + 'x', 40);
  const bytes = fixedBytes + 4 * 2 * samples * 20;
  const body = Buffer.alloc(bytes);
  for (let i = 0; i < body.length; ++i) body[i] = i % 229;
  return { head, body };
}

test('the recorder preserves all samples across pipe splits and moves output settings after the two planes and IDs', async () => {
  const packets = [packet(1), packet(4, 0), packet(4, 1)];
  const wire = Buffer.concat(packets.flatMap(({ head, body }) => [head, body]));
  let i = 0;
  await collect([wire.subarray(0, 99), wire.subarray(99, 2331), wire.subarray(2331)], (header, bytes) => {
    const { head, body } = packets[i++];
    assert.deepEqual(header, decodeHeader(head));
    assert.equal(header.bytes, body.length);
    assert(header.hostCut && header.reset && !header.linear);
    const decoded = gunzipSync(bytes);
    assert.deepEqual(decoded.subarray(0, 768), body.subarray(0, 768));
    assert.deepEqual(decoded.subarray(768, -144), body.subarray(880, -32));
    assert.deepEqual(decoded.subarray(-144, -32), body.subarray(768, 880));
    assert.deepEqual(decoded.subarray(-32), body.subarray(-32));
  });
  assert.equal(i, 3);
  await assert.rejects(collect([wire.subarray(0, -1)], () => {}), /Incomplete temporal readback/);
});

test('reject malformed sample counts, escaped output paths and a viewport beyond the backing image', () => {
  for (const bad of [0, 2, 8]) assert.throws(() => decodeHeader(packet(bad).head));
  const { head } = packet(1);
  head.write('../', 40);
  assert.throws(() => decodeHeader(head));
  const other = packet(4).head;
  other.writeUInt32LE(5, 32);
  assert.throws(() => decodeHeader(other));
});

const engine = resolve(import.meta.dirname, '../../engine');
const source = file => readFileSync(file, 'utf8').replaceAll('\r\n', '\n');
const short = file => relative(join(engine, 'device'), file).replaceAll('\\', '/');
const everywhere = ['d3d12/transport.cpp', 'passes/resolve.hpp', 'shaders/resolve.slang', 'webgpu/transport.cpp'];
const observations = [
  ['opaque', false, ['shaders/transport.slang']],
  ['colour', false, []],
  ['colour', true, ['shaders/thin.slang']],
  ['identity', false, ['scene-programs.cpp', 'shaders/transport.slang', 'webgpu/scene-pass.cpp']],
  ['identity', true, ['scene-programs.cpp', 'shaders/thin.slang', 'shaders/transport.slang', 'webgpu/scene-pass.cpp']],
];

test('every observation of the recorder finds its files and insertion points in the engine as it is', () => {
  const fixture = source(join(import.meta.dirname, 'record/fixture.cmake'));
  assert.deepEqual(new Set([...fixture.matchAll(/set\(observation (\w+)\)/g)].map(m => m[1])), new Set(observations.map(([mode]) => mode)));
  assert(existsSync(join(import.meta.dirname, 'record/observe.hpp')), 'Both adapters include it');
  assert.throws(() => observe(engine, 'opaque', true), /requires thin geometry/);
  for (const [mode, foreground, own] of observations) {
    const what = mode + (foreground ? ' with the foreground' : '');
    const changed = new Map([...observe(engine, mode, foreground)].map(([path, text]) => [short(join(engine, path)), text]));
    const files = [...everywhere, ...own].sort();
    assert.deepEqual([...changed.keys()].sort(), files, what);
    for (const [name, text] of changed) assert.notEqual(text, source(join(engine, 'device', name)), what);

    // The samples have a place that nothing else in these programs has, and the pass names the same one.
    const slots = changed.get('passes/resolve.hpp').match(/\{Resource::recorded, \{\.number = 9, \.access = storageWrite, \.place = 3\}\}/g);
    assert.equal(slots?.length, foreground ? 2 : 1, what);
    const programs = [changed.get('shaders/resolve.slang') + source(join(engine, 'device/shaders/temporal.slang'))];
    if (foreground) programs.push(changed.get('shaders/thin.slang'));
    for (const text of programs)
      for (const place of ['vk::binding(9,0)', 'register(u3)']) assert.equal(text.split(place).length, 2, what + ', ' + place);

    for (const name of files) {
      const without = answer => file => short(file) === name ? answer(file) : source(file);
      const gone = without(file => readFileSync(file + '.gone', 'utf8'));
      assert.throws(() => observe(engine, mode, foreground, gone), { code: 'ENOENT' }, what + ' without ' + name);
      assert.throws(() => observe(engine, mode, foreground, without(() => '')), new RegExp('Update the temporal fixture for ' + name), what);
    }
  }
});

test('the saved constants hold every field that the resolve and its foreground read', () => {
  const [, fields] = source(join(engine, 'device/shaders/constants.slang')).match(/struct Constants \{([^]+?)\n\};/);
  const names = [...fields.replaceAll(/\/\/.*/g, '').matchAll(/(\w+)(?:\[\d+\])?\s*[,;]/g)].map(m => m[1]);
  const later = names.slice(names.indexOf('cutaways'));
  assert(later.length > 1 && later.includes('contact') && names.includes('occlusion'));
  assert.match(source(join(engine, 'device/transport.hpp')), /offsetof\(Constants, cutaways\) == 768/);
  const read = text => later.filter(name => new RegExp('frame\\.' + name + '\\b').test(text));
  for (const name of ['resolve', 'temporal', 'thin', 'display'])
    assert.deepEqual(read(source(join(engine, 'device/shaders', name + '.slang'))), [], name);
  assert.deepEqual(read('float width=frame.contact.y;'), ['contact']);
});

const path = process.env.KIT_CHECK_RECORDED_INPUTS;
test('the chart captured both roll directions and real four-sample coverage, including automatic exposure and reset', {
  skip: !path && 'Set KIT_CHECK_RECORDED_INPUTS to a pilot or full input directory',
}, () => {
  const { steps } = JSON.parse(readFileSync(join(path, 'record.json')));
  const read = (name, tick, second = false) => {
    const step = steps.find(s => s.name === name);
    const meta = step[second ? 'other' : 'inputs'][tick];
    const raw = gunzipSync(readFileSync(join(path, name, tick + (second ? '-other' : '') + '.bin.gz')));
    assert.equal(meta.bytes, raw.length);
    assert.equal(raw.length, fixedBytes + meta.samples * meta.width * meta.height * 20);
    assert.equal(raw.readFloatLE(352), meta.sceneWidth);
    assert.equal(raw.readFloatLE(356), meta.sceneHeight);
    return { meta, raw };
  };
  const id = 'pan-scale67-4x-targets';
  const layer = steps.find(s => s.name === id).layer;
  const { meta, raw } = read(id, 1);
  assert.equal(meta.target, 0);
  assert.equal(meta.samples, 4);
  const reverse = read(id, 1, true);
  assert.equal(reverse.meta.target, 1);
  assert.notDeepEqual(raw.subarray(0, 64), reverse.raw.subarray(0, 64));
  let split = 0;
  const count = meta.width * meta.height * 4;
  for (let i = 0; i < count; ++i) {
    const offset = 768 + 16 * count + 4 * i;
    const key = raw.readUInt32LE(offset);
    const depth = raw.readUInt16LE(768 + 8 * (count + i) + 6);
    if (!depth) assert.equal(key, 0xffffffff);
    else {
      assert(key < 24);
      if (!layer) assert.equal(raw.readUInt16LE(768 + i * 8 + 6), 0x3c00);
      if (i % 4 && key !== raw.readUInt32LE(offset - 4)) ++split;
    }
  }
  assert(split > 0, 'No distinct samples across silhouette edges');
  if (layer === 'background') {
    const root = process.env.KIT_CHECK_RECORDED_LAYER || path + '-fg';
    const entry = JSON.parse(readFileSync(join(root, id, 'step.json')));
    assert.equal(entry.layer, 'foreground');
    assert.equal(entry.inputs[1].sceneWidth, meta.width);
    assert.equal(entry.inputs[1].sceneHeight, meta.height);
    const top = gunzipSync(readFileSync(join(root, id, '1.bin.gz')));
    assert.deepEqual(top.subarray(0, 768), raw.subarray(0, 768));
    let edge = 0, clear = 0;
    for (let i = 0; i < count; ++i) {
      const opacity = top.readUInt16LE(768 + i * 8 + 6);
      const draw = top.readUInt32LE(768 + 16 * count + 4 * i);
      const depth = top.readUInt16LE(768 + 8 * (count + i) + 6);
      if (!depth) {
        assert.equal(draw, 0xffffffff);
        assert.equal(opacity, 0);
        ++clear;
      } else {
        assert(draw < 24 && opacity <= 0x3c00);
        if (opacity && opacity < 0x3c00) ++edge;
      }
    }
    assert(clear && edge, 'Expected empty and partially covered foreground samples');
  }
  assert.equal(read('resize-scale67-1x', 20).meta.width, 240);
  assert(read('resize-scale67-1x', 23).meta.reset);
  const auto = read('automatic-scale50-4x', 21);
  assert(auto.meta.linear);
  assert.equal(auto.raw.readFloatLE(auto.raw.length - 140), 1);
});
