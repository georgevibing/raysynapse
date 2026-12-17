// Little-endian SKIN0001 prefix, then the ordinary scene pack. See import.cpp.
import assert from 'node:assert/strict';
import { endianness } from 'node:os';
import { writePack } from '../assets/pack.mjs';

export const IDENTITY = Object.freeze([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]);

function count(value, maximum, minimum = 1) {
  assert(
    Number.isInteger(value) && value >= minimum && value <= maximum,
    'Invalid rig index or count',
  );
  return value;
}

function prefix(write, signature, rig, vertices) {
  const { bones, bindings, influences, morphs = [], clips = [] } = rig;
  function ints(...values) {
    write(Int32Array.from(values));
  }
  function floats(values, length) {
    const data = values instanceof Float32Array ? values : Float32Array.from(values);
    assert(data.length === length && data.every(Number.isFinite), 'Invalid numeric rig record');
    write(data);
  }
  function string(name) {
    const bytes = Buffer.from(name, 'utf8');
    ints(count(bytes.length, 4096));
    write(bytes);
  }
  assert.equal(endianness(), 'LE');
  assert.equal(Buffer.byteLength(signature), 8, 'Expected eight rig signature bytes');
  write(Buffer.from(signature));
  ints(
    count(bones.length, 16384),
    count(bindings.length, 65536),
    count(vertices, 2_000_000),
    count(morphs.length, 8192, 0),
    count(clips.length, 4096, 0),
  );
  for (const [i, bone] of bones.entries()) {
    string(bone.name);
    ints(count(bone.parent, i - 1, -1));
    floats(bone.translation ?? [0, 0, 0], 3);
    floats(bone.rotation ?? [0, 0, 0, 1], 4);
    floats(bone.scale ?? [1, 1, 1], 3);
  }
  for (const { bone, matrix = IDENTITY } of bindings) {
    ints(count(bone, bones.length - 1, 0));
    floats(matrix, 16);
  }
  let remaining = vertices;
  for (const chunk of influences) {
    assert(chunk instanceof Uint32Array, 'Expected packed indices and weights');
    remaining -= count(chunk.length / 16, remaining);
    write(chunk);
  }
  assert.equal(remaining, 0, 'Missing influences');
  let deltas = 8_000_000;
  for (const shape of morphs) {
    string(shape.name);
    floats([shape.rest ?? 0], 1);
    const size = shape.chunks.reduce((sum, c) => sum + c.length / 10, 0);
    ints(count(size, Math.min(deltas, vertices), 0));
    deltas -= size;
    for (const chunk of shape.chunks) {
      assert(chunk instanceof Uint32Array && chunk.length % 10 === 0, 'Invalid packed morph');
      write(chunk);
    }
  }
  let tracks = 250_000;
  let samples = 8_000_000;
  for (const clip of clips) {
    string(clip.name);
    floats([clip.duration], 1);
    ints(count(clip.tracks.length, Math.min(tracks, 65536)));
    tracks -= clip.tracks.length;
    const used = new Set();
    for (const { channel, target, interpolation, times, values } of clip.tracks) {
      const stride = interpolation === 2 ? 3 : 1;
      const keys = count(times.length, Math.floor(samples / stride));
      samples -= keys * stride;
      ints(
        count(channel, 3, 0),
        count(target, (channel === 3 ? morphs : bones).length - 1, 0),
        count(interpolation, 2, 0),
        keys,
      );
      const key = `${channel}/${target}`;
      assert(!used.has(key), 'Duplicate animation channel');
      used.add(key);
      assert(
        times.every((t, i) => t >= 0 && t <= clip.duration && (!i || t > times[i - 1])),
        'Invalid animation times',
      );
      floats(times, keys);
      floats(values, keys * stride * 4);
    }
  }
}

// The animated mesh is already in one rig-local coordinate system. Each
// influence chunk has eight uint32 indices then eight float32 weights per vertex.
export function writeRig(
  output,
  rig,
  mesh,
  { signature = 'SKIN0001', meshSignature = 'SCENE001', name = 'Actor' } = {},
) {
  const vertices = mesh.vertices.reduce((sum, chunk) => sum + chunk.length / 16, 0);
  const scene = { ...mesh, nodes: [{ name, parent: -1, matrix: IDENTITY }] };
  return writePack(output, scene, {
    magic: meshSignature,
    writePrefix: (write) => prefix(write, signature, rig, vertices),
  });
}
