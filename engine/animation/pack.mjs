// Little-endian SKIN0002 prefix (or SKIN0001 when version=1), then the ordinary scene pack. See import.cpp.
import assert from 'node:assert/strict';
import { endianness } from 'node:os';
import { EXTENSION_FLAG, SCENE_MAGIC, TOOL_REVISION, writePack } from '../assets/pack.mjs';

export const IDENTITY = Object.freeze([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]);
export const RIG_VERSION = 2;
export const RIG_MAGIC = 'SKIN0002';

function count(value, maximum, minimum = 1) {
  assert(
    Number.isInteger(value) && value >= minimum && value <= maximum,
    'Invalid rig index or count',
  );
  return value;
}

function prefix(
  write,
  { signature, version, requiredFeatures, headerFlags, toolRevision, extensions },
  rig,
  vertices,
) {
  const { bones, bindings, influences, morphs = [], clips = [] } = rig;
  function ints(...values) {
    write(Int32Array.from(values));
  }
  function uints(...values) {
    write(Uint32Array.from(values));
  }
  function floats(values, length) {
    const data = values instanceof Float32Array ? values : Float32Array.from(values);
    assert(data.length === length && data.every(Number.isFinite), 'Invalid numeric rig record');
    write(data);
  }
  function string(name, max = 4096, min = 1) {
    const bytes = Buffer.from(name, 'utf8');
    ints(count(bytes.length, max, min));
    if (bytes.length) write(bytes);
  }
  assert.equal(endianness(), 'LE');
  assert(version === 1 || version === 2, 'Unsupported rig pack version');
  assert.equal(Buffer.byteLength(signature), 8, 'Expected eight rig signature bytes');
  write(Buffer.from(signature));
  if (version >= 2) {
    assert(typeof toolRevision === 'string' && !toolRevision.includes('\0'), 'Invalid toolRevision');
    uints(version, requiredFeatures >>> 0, headerFlags >>> 0);
    string(toolRevision, 128, 0);
  }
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
  if (version >= 2) {
    assert(Array.isArray(extensions) && extensions.length <= 64, 'Invalid rig extensions list');
    uints(extensions.length);
    for (const ext of extensions) {
      const tag = Buffer.from(ext.tag ?? '', 'ascii');
      assert.equal(tag.length, 4, 'Rig extension tag must be four ASCII bytes');
      for (const byte of tag) assert(byte >= 0x21 && byte <= 0x7e, 'Invalid rig extension tag byte');
      const chunkVersion = (ext.version ?? 1) >>> 0;
      assert(chunkVersion >= 1, 'Rig extension chunk version must be >= 1');
      const payload = ext.bytes instanceof Uint8Array ? ext.bytes : Buffer.from(ext.bytes ?? []);
      const flags = (ext.flags ?? (ext.required ? EXTENSION_FLAG.required : 0)) >>> 0;
      assert.equal(flags & ~EXTENSION_FLAG.knownMask, 0, 'Unsupported rig extension chunk flags');
      write(tag);
      uints(chunkVersion, flags, payload.byteLength);
      if (payload.byteLength) write(payload);
    }
  }
}

// The data of the rig about its face and loose parts, as an optional chunk that older readers skip: animation::FaceNotes,
// then animation::SwingSetup. See readLiving() in import.cpp.
export const LIVING_TAG = 'LIFE';
export function livingChunk({ face = {}, swing = {} }) {
  const parts = [];
  const uints = (...values) => parts.push(Buffer.from(Uint32Array.from(values).buffer));
  const floats = (...values) => {
    assert(values.every(Number.isFinite), 'Invalid number in the notes of a rig');
    parts.push(Buffer.from(Float32Array.from(values).buffer));
  };
  const string = (text) => {
    const bytes = Buffer.from(text, 'utf8');
    uints(bytes.length);
    parts.push(bytes);
  };
  const { expressions = [], joints = [], gaze } = face, { bodies = [], chains = [] } = swing;
  uints(expressions.length);
  for (const { name, shapes, blink = 1, gaze: look = 1, speech = 1 } of expressions) {
    string(name);
    uints(shapes.length);
    for (const [shape, weight] of shapes) {
      string(shape);
      floats(weight);
    }
    floats(blink, look, speech);
  }
  uints(joints.length);
  for (const [name, bone] of joints) {
    string(name);
    uints(bone);
  }
  uints(gaze ? 1 : 0);
  if (gaze) floats(...gaze.flat());
  uints(bodies.length);
  for (const { bone, a, b, radius } of bodies) {
    uints(bone);
    floats(...a, ...b, radius);
  }
  uints(chains.length);
  for (const { name, joints: links, bodies: near, tip, shaped = false, anchored = false } of chains) {
    string(name);
    uints(links.length);
    for (const { bone, stiffness, drag, gravity, radius, limit = Math.PI, down } of links) {
      uints(bone);
      floats(stiffness, drag, gravity, radius, limit, ...down);
    }
    uints(near.length, ...near);
    floats(...tip);
    uints((shaped ? 1 : 0) | (anchored ? 2 : 0));
  }
  return { tag: LIVING_TAG, version: 1, bytes: Buffer.concat(parts) };
}

// The animated mesh is already in one rig-local coordinate system. Each
// influence chunk has eight uint32 indices then eight float32 weights per vertex.
export function writeRig(
  output,
  rig,
  mesh,
  {
    version = RIG_VERSION,
    signature = version === 1 ? 'SKIN0001' : RIG_MAGIC,
    meshSignature = version === 1 ? 'SCENE001' : SCENE_MAGIC,
    requiredFeatures = 0,
    headerFlags = 0,
    toolRevision = TOOL_REVISION,
    rigExtensions = [],
    sceneExtensions = [],
    pages, // As writePack takes it, for the images.
    name = 'Actor',
  } = {},
) {
  const vertices = mesh.vertices.reduce((sum, chunk) => sum + chunk.length / 16, 0);
  const scene = { ...mesh, nodes: [{ name, parent: -1, matrix: IDENTITY }] };
  return writePack(output, scene, {
    version,
    magic: meshSignature,
    toolRevision,
    extensions: sceneExtensions,
    pages,
    writePrefix: (write) =>
      prefix(
        write,
        {
          signature,
          version,
          requiredFeatures,
          headerFlags,
          toolRevision,
          extensions: rig.living && version >= 2 ? [...rigExtensions, livingChunk(rig.living)] : rigExtensions,
        },
        rig,
        vertices,
      ),
  });
}
