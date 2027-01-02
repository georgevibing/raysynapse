// Storage checks for the filtered static compiler, after resource resolution
// and before NodeIO creates accessor arrays or invokes meshopt.
import assert from 'node:assert/strict';
import { GLB_BUFFER, ImageUtils, PropertyType } from '@gltf-transform/core';
import { EXTMeshoptCompression } from '@gltf-transform/extensions';

const meshopt = 'EXT_meshopt_compression';
const bytes = new Map([
  [5120, 1],
  [5121, 1],
  [5122, 2],
  [5123, 2],
  [5125, 4],
  [5126, 4],
]);
const components = new Map([
  ['SCALAR', 1],
  ['VEC2', 2],
  ['VEC3', 3],
  ['VEC4', 4],
  ['MAT2', 4],
  ['MAT3', 9],
  ['MAT4', 16],
]);
const offset = (n) => Number.isSafeInteger(n) && n >= 0;
const positive = (n) => offset(n) && n > 0;
// A pack counts vertices and indices in 32 bits.
const COUNT_LIMIT = 0xffffffff;
// The meshopt vertex codec stores at least two bits for each byte column of a block of 256 elements, so one byte holds
// at most 1024 decoded ones. The other codecs and sparse accessors stay far below that.
const EXPANSION = 1024;

function checkNode(node) {
  function vector(v, n) {
    return (
      Array.isArray(v) &&
      v.length === n &&
      v.every((x) => Number.isFinite(x) && Number.isFinite(Math.fround(x)))
    );
  }
  const { matrix: m, translation: t, rotation: r, scale: s } = node;
  if (m !== undefined) {
    assert(
      t === undefined &&
        s === undefined &&
        r === undefined &&
        vector(m, 16) &&
        m[3] === 0 &&
        m[7] === 0 &&
        m[11] === 0 &&
        m[15] === 1,
      'Invalid affine matrix or mixed glTF transforms',
    );
  } else {
    assert(
      (t === undefined || vector(t, 3)) &&
        (s === undefined || vector(s, 3)) &&
        (r === undefined || (vector(r, 4) && Math.abs(Math.hypot(...r) - 1) <= 0.0005)),
      'Invalid glTF translation, rotation or scale',
    );
  }
}

function checkCompression(c, view) {
  const { byteStride: s, count, mode, filter = 'NONE' } = c;
  const attributes = mode === 'ATTRIBUTES';
  const validMode = attributes
    ? s % 4 === 0 && s <= 256
    : (mode === 'INDICES' || (mode === 'TRIANGLES' && count % 3 === 0)) && (s === 2 || s === 4);
  const validFilter =
    filter === 'NONE' ||
    (attributes &&
      (filter === 'EXPONENTIAL' ||
        (filter === 'QUATERNION' && s === 8) ||
        (filter === 'OCTAHEDRAL' && (s === 4 || s === 8))));
  assert(
    positive(count) &&
      positive(s) &&
      count * s === view.byteLength &&
      (view.byteStride === undefined || view.byteStride === s) &&
      validMode &&
      validFilter,
    'Invalid meshopt surface expansion',
  );
}

function extent(w, h) {
  assert(
    w > 0 && h > 0 && w <= 16384 && h <= 16384 && w * h <= 4096 * 4096,
    'Surface working set exceeds 16 megapixels',
  );
}

export function checkSurfaceImage(data, mime) {
  assert(data instanceof Uint8Array && data.byteLength > 0, 'Missing surface image payload');
  const actual = ImageUtils.getMimeType(data);
  assert(
    (actual === 'image/png' || actual === 'image/jpeg') && (mime === undefined || mime === actual),
    'Use PNG or JPEG sources for surface filtering with matching MIME types',
  );
  // Keep the scanner bounded by the individual image rather than the
  // backing buffer of a GLB or Node.js buffer pool.
  const b = Buffer.from(data.buffer, data.byteOffset, data.byteLength);
  if (actual === 'image/png') {
    let idat = false;
    for (let i = 8; i + 12 <= b.length; ) {
      const size = b.readUInt32BE(i);
      const type = b.toString('latin1', i + 4, i + 8);
      assert((type === 'IHDR') === (i === 8) && (i !== 8 || size === 13), 'Invalid PNG header');
      i += size + 12;
      if (i > b.length) break;
      if (type === 'IHDR') extent(b.readUInt32BE(16), b.readUInt32BE(20));
      if (type === 'IDAT' && size) idat = true;
      if (type === 'IEND' && idat && size === 0) return;
    }
    assert.fail('Truncated or incomplete PNG payload');
  }
  // Walk bounded JPEG headers up to the first scan. APP segments may
  // themselves contain an entire embedded thumbnail, including its EOI.
  let frame = false;
  for (let i = 2; i + 4 <= b.length; ) {
    if (b[i++] !== 255) break;
    while (b[i] === 255) i++;
    const marker = b[i++];
    if (i + 2 > b.length) break;
    const size = b.readUInt16BE(i);
    if (size < 2 || size > b.length - i) break;
    if (marker >= 0xc0 && marker <= 0xc2) {
      assert(!frame && size >= 8, 'Invalid JPEG frame');
      extent(b.readUInt16BE(i + 5), b.readUInt16BE(i + 3));
      frame = true;
    }
    i += size;
    if (marker === 0xda) {
      if (frame && b.indexOf(jpegEnd, i) > i) return;
      break;
    }
  }
  assert.fail('Truncated or unsupported JPEG payload');
}
const jpegEnd = Buffer.from([0xff, 0xd9]);

function checkIndices(accessor, data, start) {
  const { indices, count } = accessor.sparse;
  const width = bytes.get(indices.componentType);
  const first = start + (indices.byteOffset ?? 0);
  const view = new DataView(data.buffer, data.byteOffset + first, count * width);
  let last = -1;
  for (let i = 0; i < count; i++) {
    const value =
      width === 1
        ? view.getUint8(i)
        : width === 2
          ? view.getUint16(i * 2, true)
          : view.getUint32(i * 4, true);
    if (value <= last || value >= accessor.count)
      assert.fail(
        `Invalid sparse index order or range in view ${indices.bufferView} at index ${i}`,
      );
    last = value;
  }
}

// glTF Transform decodes views in its BUFFER hook, before allocating accessor
// arrays and applying sparse writes. Check those exact post-filter bytes once
// per consumer. A shared view can have different offsets and index limits.
export class SurfaceMeshopt extends EXTMeshoptCompression {
  preread(context, type) {
    super.preread(context, type);
    if (type !== PropertyType.BUFFER) return this;
    const { accessors = [], bufferViews } = context.jsonDoc.json;
    for (const accessor of accessors) {
      if (!accessor.sparse) continue;
      const i = accessor.sparse.indices.bufferView;
      const view = bufferViews[i];
      if (!view.extensions?.[meshopt]) continue;
      const data = context.bufferViews[i];
      assert(data?.byteLength === view.byteLength, 'Missing decoded sparse index view');
      checkIndices(accessor, data, 0);
    }
    return this;
  }
}

export function checkSurfaceBounds({ json, resources }, replacingImages = false) {
  const { buffers = [], bufferViews: views = [], accessors = [], images = [], nodes = [] } = json;
  function resource(i) {
    return resources[buffers[i].uri ?? GLB_BUFFER];
  }
  function range({ buffer, byteOffset = 0, byteLength }, placeholder = false) {
    const n = buffers[buffer]?.byteLength;
    assert(
      offset(buffer) &&
        positive(n) &&
        offset(byteOffset) &&
        positive(byteLength) &&
        byteLength <= n - byteOffset,
      'Invalid glTF buffer range',
    );
    if (!placeholder) assert(resource(buffer)?.byteLength >= n, 'Truncated glTF buffer');
  }
  // Charge each decoded stream once against the bytes that the buffers hold. References to it incur no byte charge.
  const stored = new Set(buffers.map((_, i) => resource(i)).filter(Boolean));
  const streamLimit = EXPANSION * [...stored].reduce((sum, data) => sum + data.byteLength, 0);
  let expanded = 0;
  for (const view of views) {
    const c = view.extensions?.[meshopt];
    const stride = view.byteStride;
    assert(
      stride === undefined || (positive(stride) && stride <= 252 && stride % 4 === 0),
      'Invalid glTF byteStride',
    );
    range(view, c !== undefined && json.extensionsRequired?.includes(meshopt));
    if (c !== undefined) {
      assert(
        c && json.extensionsUsed?.includes(meshopt),
        'Missing or undeclared meshopt compression',
      );
      checkCompression(c, view);
      range(c);
      expanded += view.byteLength;
      assert(expanded <= streamLimit, 'Surface meshopt expansion exceeds the stored data');
    }
  }

  function span({ bufferView, byteOffset = 0 }, count, size, component, tight = false) {
    const view = views[bufferView];
    assert(
      offset(bufferView) &&
        view &&
        offset(byteOffset) &&
        byteOffset % component === 0 &&
        ((view.byteOffset ?? 0) + byteOffset) % component === 0,
      'Invalid glTF accessor offset',
    );
    const stride = view.byteStride ?? size;
    // A packed TypedArray slice can otherwise consume adjacent views.
    assert(
      (!tight || (view.byteStride === undefined && view.target === undefined)) &&
        stride >= size &&
        count - 1 <= Math.floor((view.byteLength - byteOffset - size) / stride),
      'Accessor exceeds glTF buffer view',
    );
  }

  let total = 0;
  for (const a of accessors) {
    const component = bytes.get(a.componentType);
    const size = components.get(a.type) * component;
    assert(positive(a.count) && size && a.count <= COUNT_LIMIT, 'Invalid surface accessor size');
    total += size * a.count;
    assert(total <= streamLimit, 'Decoded surface accessors exceed the stored data');
    if (a.bufferView !== undefined) span(a, a.count, size, component);
    else assert(a.byteOffset === undefined || a.byteOffset === 0, 'Invalid glTF accessor offset');
    if (a.sparse !== undefined) {
      const { count, indices, values } = a.sparse;
      assert(
        positive(count) &&
          count <= a.count &&
          [5121, 5123, 5125].includes(indices?.componentType) &&
          values &&
          values.componentType === undefined &&
          values.type === undefined,
        'Invalid glTF sparse accessor',
      );
      const width = bytes.get(indices.componentType);
      span(indices, count, width, width, true);
      span(values, count, size, component, true);
      // The reader merges sparse metadata over the base accessor. Omitted
      // offsets on the two overlays mean zero, independently of the base.
      if (a.byteOffset) {
        if (indices.byteOffset === undefined) indices.byteOffset = 0;
        if (values.byteOffset === undefined) values.byteOffset = 0;
      }
      const view = views[indices.bufferView];
      if (!view.extensions?.[meshopt]) checkIndices(a, resource(view.buffer), view.byteOffset ?? 0);
    }
  }

  for (const node of nodes) checkNode(node);
  for (const image of images) {
    const { bufferView, uri, mimeType } = image;
    if (bufferView === undefined) {
      assert(
        typeof uri === 'string' && resources[uri]?.byteLength > 0,
        'Missing surface image payload',
      );
      if (!replacingImages) checkSurfaceImage(resources[uri], mimeType);
    } else {
      const view = views[bufferView];
      assert(
        offset(bufferView) &&
          view &&
          uri === undefined &&
          mimeType !== undefined &&
          view.byteStride === undefined &&
          !view.extensions?.[meshopt],
        'Invalid embedded surface image',
      );
      const start = view.byteOffset ?? 0;
      if (!replacingImages)
        checkSurfaceImage(resource(view.buffer).subarray(start, start + view.byteLength), mimeType);
    }
  }
}
