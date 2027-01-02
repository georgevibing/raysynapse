import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import {
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  realpathSync,
  rmSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import test from 'node:test';
import { pathToFileURL } from 'node:url';
import { buildCameraScene, resolvePackModuleUrl, writeCameraPack } from './model.mjs';

import { TOOL_REVISION } from '../../raysynapse/assets/pack.mjs';

const modelScript = resolve(import.meta.dirname, 'model.mjs');

function resolveTestRepoRoot() {
  const envRoot = process.env.RAYSYNAPSE_ROOT?.trim();
  const root = envRoot ? resolve(envRoot) : resolve(import.meta.dirname, '../..');
  assert(
    existsSync(join(root, 'raysynapse', 'assets', 'pack.mjs')),
    `Cannot locate raysynapse/assets/pack.mjs under ${root}`,
  );
  return root;
}

function expectedPackBytes(scene) {
  const str = (s) => 4 + Buffer.byteLength(s, 'utf8');
  // SCENE002 header: 8 magic + 3*4 (version, requiredFeatures, headerFlags) + toolRevision + 6*4 counts + 4 extCount
  let bytes = 8 + 12 + str(TOOL_REVISION) + 6 * 4 + 4;
  for (const node of scene.nodes) bytes += str(node.name) + 4 + 64;
  bytes += scene.draws.length * 40;
  for (const mat of scene.materials) bytes += str(mat.name) + 11 * 4 + 5 * 4;
  for (const chunk of scene.vertices) bytes += chunk.byteLength;
  for (const chunk of scene.indices) bytes += chunk.byteLength;
  for (const tex of scene.textures) {
    bytes += str(tex.name) + 4 * 4;
    for (const mip of tex.mips) bytes += mip.byteLength;
  }
  return bytes;
}

function sandbox(t) {
  const temp = realpathSync(tmpdir());
  const dir = mkdtempSync(join(temp, 'model-viewer-test-'));
  t.after(() => {
    assert.equal(dirname(realpathSync(dir)), temp);
    rmSync(dir, { recursive: true, force: true });
  });
  return dir;
}

function mulMat4(a, b) {
  const out = new Float32Array(16);
  for (let i = 0; i < 16; ++i) {
    const r = i % 4;
    const c = i - r;
    out[i] = a[r] * b[c] + a[r + 4] * b[c + 1] + a[r + 8] * b[c + 2] + a[r + 12] * b[c + 3];
  }
  return out;
}

function det3(m) {
  return (
    m[0] * (m[5] * m[10] - m[6] * m[9]) -
    m[4] * (m[1] * m[10] - m[2] * m[9]) +
    m[8] * (m[1] * m[6] - m[2] * m[5])
  );
}

function flattenGeometry(scene) {
  const vertexCount = scene.vertices.reduce((n, c) => n + c.length / 16, 0);
  const indexCount = scene.indices.reduce((n, c) => n + c.length, 0);
  const vertices = new Float32Array(vertexCount * 16);
  let vOff = 0;
  for (const chunk of scene.vertices) {
    vertices.set(chunk, vOff);
    vOff += chunk.length;
  }
  const indices = new Uint32Array(indexCount);
  let iOff = 0;
  for (const chunk of scene.indices) {
    indices.set(chunk, iOff);
    iOff += chunk.length;
  }
  return { vertices, indices, vertexCount, indexCount };
}

function parsePackBinary(buffer) {
  const view = new DataView(buffer.buffer, buffer.byteOffset, buffer.byteLength);
  let off = 0;
  const readU32 = () => {
    const v = view.getUint32(off, true);
    off += 4;
    return v;
  };
  const readI32 = () => {
    const v = view.getInt32(off, true);
    off += 4;
    return v;
  };
  const readString = () => {
    const len = readU32();
    assert(len >= 1 && len <= 4096);
    const s = buffer.subarray(off, off + len).toString('utf8');
    off += len;
    return s;
  };

  const magic = buffer.subarray(0, 8).toString('ascii');
  off = 8;
  assert(magic === 'SCENE001' || magic === 'SCENE002', `Unexpected magic ${magic}`);
  if (magic === 'SCENE002') {
    assert.equal(readU32(), 2);
    readU32(); // requiredFeatures
    readU32(); // headerFlags
    const revLen = readU32();
    assert(revLen <= 128);
    off += revLen;
  }
  const nodeCount = readU32();
  const drawCount = readU32();
  const materialCount = readU32();
  const textureCount = readU32();
  const vertexCount = readU32();
  const indexCount = readU32();

  for (let i = 0; i < nodeCount; ++i) {
    readString();
    const parent = readI32();
    assert(parent >= -1 && parent < i);
    off += 64;
  }
  off += drawCount * 40;
  for (let i = 0; i < materialCount; ++i) {
    readString();
    off += 11 * 4 + 5 * 4;
  }
  off += vertexCount * 64 + indexCount * 4;
  for (let i = 0; i < textureCount; ++i) {
    readString();
    const w = readU32();
    const h = readU32();
    const format = readU32();
    const levels = readU32();
    assert(format <= 4);
    let mw = w;
    let mh = h;
    for (let l = 0; l < levels; ++l) {
      const bc = format >= 3;
      const bytes = bc
        ? Math.ceil(mw / 4) * Math.ceil(mh / 4) * 16
        : mw * mh * (format === 2 ? 8 : 4);
      off += bytes;
      mw = Math.max(1, mw >> 1);
      mh = Math.max(1, mh >> 1);
    }
  }
  if (magic === 'SCENE002') {
    const extCount = readU32();
    assert.equal(extCount, 0);
  }
  assert.equal(off, buffer.byteLength, 'Expected exact EOF with no trailing bytes');
  return { nodeCount, drawCount, materialCount, textureCount, vertexCount, indexCount };
}

test('buildCameraScene is deterministic across repeated calls', () => {
  const a = buildCameraScene();
  const b = buildCameraScene();
  assert.deepEqual(a.nodes, b.nodes);
  assert.deepEqual(a.draws, b.draws);
  assert.deepEqual(a.materials, b.materials);
  assert.equal(a.vertices.length, b.vertices.length);
  for (let i = 0; i < a.vertices.length; ++i) assert.deepEqual(a.vertices[i], b.vertices[i]);
  assert.equal(a.indices.length, b.indices.length);
  for (let i = 0; i < a.indices.length; ++i) assert.deepEqual(a.indices[i], b.indices[i]);
  assert.equal(a.textures.length, b.textures.length);
  for (let i = 0; i < a.textures.length; ++i) {
    assert.equal(a.textures[i].name, b.textures[i].name);
    assert.equal(a.textures[i].format, b.textures[i].format);
    assert.equal(a.textures[i].mips.length, b.textures[i].mips.length);
    for (let m = 0; m < a.textures[i].mips.length; ++m) {
      assert.deepEqual(a.textures[i].mips[m], b.textures[i].mips[m]);
    }
  }
});

test('generated scene passes full surface validation, winding, bounds and tangent checks', () => {
  const scene = buildCameraScene();
  const { vertices, indices, vertexCount, indexCount } = flattenGeometry(scene);

  // Nodes: unique names, parent-first hierarchy, positive-determinant affine world matrices.
  const nodeNames = new Set();
  const world = [];
  for (const [i, node] of scene.nodes.entries()) {
    assert(node.name.length >= 1 && Buffer.byteLength(node.name) <= 4096);
    assert(!nodeNames.has(node.name), `Duplicate node name ${node.name}`);
    nodeNames.add(node.name);
    assert(node.parent >= -1 && node.parent < i, 'Nodes must be parent-first');
    const local = new Float32Array(node.matrix);
    assert.equal(local.length, 16);
    assert(local.every(Number.isFinite));
    assert.equal(local[3], 0);
    assert.equal(local[7], 0);
    assert.equal(local[11], 0);
    assert.equal(local[15], 1);
    const w = node.parent < 0 ? local : mulMat4(world[node.parent], local);
    assert(det3(w) > 1e-12, `Node ${node.name} must have positive determinant`);
    world.push(w);
  }

  // Textures: unique names, valid mip pyramids, positive Z on tangent-space normal maps.
  const texNames = new Set();
  for (const tex of scene.textures) {
    assert(tex.name.length >= 1 && !texNames.has(tex.name), `Duplicate texture ${tex.name}`);
    texNames.add(tex.name);
    assert(tex.width >= 1 && tex.height >= 1 && tex.width <= 16384 && tex.height <= 16384);
    const maxLevels = Math.floor(Math.log2(Math.max(tex.width, tex.height))) + 1;
    assert.equal(tex.mips.length, maxLevels, `Expected complete mip chain for ${tex.name}`);
    let w = tex.width;
    let h = tex.height;
    for (const mip of tex.mips) {
      assert.equal(mip.byteLength, w * h * 4);
      w = Math.max(1, w >> 1);
      h = Math.max(1, h >> 1);
    }
    if (tex.name.includes('Normal')) {
      for (let i = 2; i < tex.mips[0].length; i += 4) {
        assert(tex.mips[0][i] >= 128, `Negative normal Z in ${tex.name}`);
      }
    }
  }

  // Materials: unique names, valid factor ranges, and exact sRGB/linear map semantics.
  const matNames = new Set();
  for (const m of scene.materials) {
    assert(m.name.length >= 1 && !matNames.has(m.name), `Duplicate material ${m.name}`);
    matNames.add(m.name);
    assert.equal(m.factors.length, 11);
    assert(m.factors.every(Number.isFinite));
    for (let k = 0; k < 4; ++k) assert(m.factors[k] >= 0 && m.factors[k] <= 1, 'base out of [0,1]');
    for (let k = 4; k < 7; ++k)
      assert(m.factors[k] >= 0 && m.factors[k] <= 65504, 'emissive out of range');
    assert(m.factors[7] >= 0 && m.factors[7] <= 1, 'roughness out of [0,1]');
    assert(m.factors[8] >= 0 && m.factors[8] <= 1, 'metallic out of [0,1]');
    assert(m.factors[9] >= 0 && m.factors[9] <= 8, 'normalScale out of [0,8]');
    assert(m.factors[10] >= 0, 'cutoff negative');
    assert.equal(m.maps.length, 3);
    const [albedo, normal, orm] = m.maps;
    if (albedo >= 0) {
      const fmt = scene.textures[albedo].format;
      assert(fmt === 1 || fmt === 4, `${m.name} albedo must be sRGB`);
    }
    for (const linearSlot of [normal, orm]) {
      if (linearSlot >= 0) {
        const fmt = scene.textures[linearSlot].format;
        assert(fmt === 0 || fmt === 2 || fmt === 3, `${m.name} data map must be linear`);
      }
    }
  }

  // Vertices: finite attributes, unit normals & orthonormal tangent frames, colours in [0,1].
  for (let i = 0; i < vertexCount; ++i) {
    const o = i * 16;
    for (let k = 0; k < 16; ++k) assert(Number.isFinite(vertices[o + k]), `Non-finite vertex ${i}`);
    const nx = vertices[o + 3];
    const ny = vertices[o + 4];
    const nz = vertices[o + 5];
    const tx = vertices[o + 8];
    const ty = vertices[o + 9];
    const tz = vertices[o + 10];
    const tw = vertices[o + 11];
    assert(Math.abs(nx * nx + ny * ny + nz * nz - 1) < 0.001, `Non-unit normal at vertex ${i}`);
    assert(Math.abs(tx * tx + ty * ty + tz * tz - 1) < 0.001, `Non-unit tangent at vertex ${i}`);
    assert(Math.abs(nx * tx + ny * ty + nz * tz) < 0.001, `Non-orthogonal tangent at vertex ${i}`);
    assert.equal(Math.abs(tw), 1, `Invalid tangent handedness at vertex ${i}`);
    for (let k = 12; k < 16; ++k) {
      assert(vertices[o + k] >= 0 && vertices[o + k] <= 1, `Vertex colour out of [0,1] at ${i}`);
    }
  }

  // Draws, index bounds, Float32 AABB containment, non-degenerate area & CCW outward winding.
  let coveredIndices = 0;
  for (const [dIdx, draw] of scene.draws.entries()) {
    assert(draw.node >= 0 && draw.node < scene.nodes.length);
    assert(draw.material >= 0 && draw.material < scene.materials.length);
    assert(draw.count > 0 && draw.count % 3 === 0);
    assert(draw.first >= 0 && draw.first + draw.count <= indexCount);
    for (let k = 0; k < 3; ++k) assert(draw.min[k] <= draw.max[k]);
    const minF = new Float32Array(draw.min);
    const maxF = new Float32Array(draw.max);
    for (let t = draw.first; t < draw.first + draw.count; t += 3) {
      const ia = indices[t];
      const ib = indices[t + 1];
      const ic = indices[t + 2];
      assert(ia < vertexCount && ib < vertexCount && ic < vertexCount);
      for (const idx of [ia, ib, ic]) {
        const o = idx * 16;
        for (let k = 0; k < 3; ++k) {
          assert(
            vertices[o + k] >= minF[k] && vertices[o + k] <= maxF[k],
            `Vertex ${idx} outside draw ${dIdx} bounds on axis ${k}`,
          );
        }
      }
      const oa = ia * 16;
      const ob = ib * 16;
      const oc = ic * 16;
      const e1x = vertices[ob] - vertices[oa];
      const e1y = vertices[ob + 1] - vertices[oa + 1];
      const e1z = vertices[ob + 2] - vertices[oa + 2];
      const e2x = vertices[oc] - vertices[oa];
      const e2y = vertices[oc + 1] - vertices[oa + 1];
      const e2z = vertices[oc + 2] - vertices[oa + 2];
      const cx = e1y * e2z - e1z * e2y;
      const cy = e1z * e2x - e1x * e2z;
      const cz = e1x * e2y - e1y * e2x;
      const area2 = Math.hypot(cx, cy, cz);
      assert(area2 > 1e-11, `Degenerate triangle in draw ${dIdx} at index ${t}`);
      const anx = vertices[oa + 3] + vertices[ob + 3] + vertices[oc + 3];
      const any = vertices[oa + 4] + vertices[ob + 4] + vertices[oc + 4];
      const anz = vertices[oa + 5] + vertices[ob + 5] + vertices[oc + 5];
      assert(
        cx * anx + cy * any + cz * anz > 0,
        `Inverted winding in draw ${dIdx} (node ${scene.nodes[draw.node].name}, mat ${scene.materials[draw.material].name}) at tri ${t}`,
      );
    }
    coveredIndices += draw.count;
  }
  assert.equal(coveredIndices, indexCount);
});

test('hero camera proportions, orientation, palette and performance budgets hold', () => {
  const scene = buildCameraScene();
  const { vertices, indices, vertexCount, indexCount } = flattenGeometry(scene);
  const world = [];
  for (const node of scene.nodes) {
    const local = new Float32Array(node.matrix);
    world.push(node.parent < 0 ? local : mulMat4(world[node.parent], local));
  }

  // Compute full world-space bounding box across all draws.
  const lo = [Infinity, Infinity, Infinity];
  const hi = [-Infinity, -Infinity, -Infinity];
  for (const draw of scene.draws) {
    const m = world[draw.node];
    for (let t = draw.first; t < draw.first + draw.count; ++t) {
      const o = indices[t] * 16;
      const x = vertices[o];
      const y = vertices[o + 1];
      const z = vertices[o + 2];
      const wx = m[0] * x + m[4] * y + m[8] * z + m[12];
      const wy = m[1] * x + m[5] * y + m[9] * z + m[13];
      const wz = m[2] * x + m[6] * y + m[10] * z + m[14];
      lo[0] = Math.min(lo[0], wx);
      lo[1] = Math.min(lo[1], wy);
      lo[2] = Math.min(lo[2], wz);
      hi[0] = Math.max(hi[0], wx);
      hi[1] = Math.max(hi[1], wy);
      hi[2] = Math.max(hi[2], wz);
    }
  }
  const sizeX = hi[0] - lo[0];
  const sizeY = hi[1] - lo[1];

  const center = [(lo[0] + hi[0]) * 0.5, (lo[1] + hi[1]) * 0.5, (lo[2] + hi[2]) * 0.5];

  // Classic 35mm camera proportions: wider than tall, lens protruding cleanly toward +Z.
  assert(sizeX > sizeY * 1.3 && sizeX < sizeY * 2.2, `Unexpected aspect ratio ${sizeX} x ${sizeY}`);
  assert(hi[2] > 0.45 && lo[2] < -0.35, `Expected front lens (+Z) and rear detailing (-Z)`);
  assert(hi[1] > 0.45 && lo[1] < -0.35, `Expected top controls (+Y) and underside baseplate (-Y)`);
  assert(Math.hypot(...center) < 0.2, `Hero should sit centered near origin, got ${center}`);

  // Material diversity: metallic + dielectric + blended glass + warm orange accent.
  const metals = scene.materials.map((m) => m.factors[8]);
  const roughs = scene.materials.map((m) => m.factors[7]);
  assert(Math.min(...metals) < 0.1 && Math.max(...metals) > 0.75);
  assert(Math.min(...roughs) < 0.1 && Math.max(...roughs) > 0.8);
  assert(
    scene.materials.some((m) => m.blend),
    'Expected blended optical glass material',
  );
  assert(
    scene.materials.some((m) => m.factors[0] > 0.7 && m.factors[2] < 0.1),
    'Expected warm orange accent material',
  );
  // Separate transparent glass draws for clean back-to-front sorting.
  const transparentDraws = scene.draws.filter((d) => scene.materials[d.material].blend);
  assert(transparentDraws.length >= 4, 'Expected separate transparent draws for optical panes');

  // Computed geometry & pack size checks (defensible against scene data and 32 MiB viewer limit).
  const triangleCount = indexCount / 3;
  const packBytes = expectedPackBytes(scene);
  assert(vertexCount > 0 && vertexCount <= 100_000, `Unexpected vertex count ${vertexCount}`);
  assert(
    Number.isInteger(triangleCount) && triangleCount > 0 && triangleCount <= 100_000,
    `Unexpected tri count ${triangleCount}`,
  );
  assert(
    packBytes > 0 && packBytes <= 32 * 1024 * 1024,
    `Pack size exceeds viewer budget: ${packBytes} bytes`,
  );
});

test('CLI generates deterministic SCENE001 pack from any cwd and rejects bad args', async (t) => {
  const dir = sandbox(t);
  const scene = buildCameraScene();
  const expectedBytes = expectedPackBytes(scene);
  const outA = join(dir, 'nested', 'example-a.pack');
  const outB = join(dir, 'example-b.pack');

  // Run CLI from OS temp directory (simulating CMake invoking from an arbitrary build tree).
  const first = spawnSync(process.execPath, [modelScript, outA], {
    cwd: tmpdir(),
    encoding: 'utf8',
  });
  assert.equal(first.status, 0, first.stderr);

  const stats = await writeCameraPack(outB);
  const bytesA = readFileSync(outA);
  const bytesB = readFileSync(outB);
  const hashA = createHash('sha256').update(bytesA).digest('hex');
  const hashB = createHash('sha256').update(bytesB).digest('hex');
  assert.equal(hashA, hashB, 'CLI and API pack outputs must be byte-for-byte identical');
  assert.equal(
    bytesA.byteLength,
    expectedBytes,
    'Pack size must match exact computed SCENE001 size',
  );

  const parsed = parsePackBinary(bytesA);
  assert.equal(parsed.vertexCount, stats.vertexCount);
  assert.equal(parsed.indexCount, stats.indexCount);
  assert.equal(parsed.drawCount, stats.drawCount);
  assert.equal(parsed.nodeCount, stats.nodeCount);
  assert.equal(parsed.materialCount, stats.materialCount);
  assert.equal(parsed.textureCount, stats.textureCount);

  const bad = spawnSync(process.execPath, [modelScript], { cwd: tmpdir(), encoding: 'utf8' });
  assert.notEqual(bad.status, 0);
  assert.match(bad.stderr, /Usage:/);
});

test('standalone copy locates raysynapse/assets/pack.mjs via RAYSYNAPSE_ROOT', async (t) => {
  const dir = sandbox(t);
  const repoRoot = resolveTestRepoRoot();
  const scene = buildCameraScene();
  const expectedBytes = expectedPackBytes(scene);

  // Check URL resolution both with relative default and explicit RAYSYNAPSE_ROOT.
  assert.equal(
    resolvePackModuleUrl(''),
    new URL('../../raysynapse/assets/pack.mjs', import.meta.url).href,
  );
  assert.equal(
    resolvePackModuleUrl(repoRoot),
    pathToFileURL(resolve(repoRoot, 'raysynapse/assets/pack.mjs')).href,
  );

  // Copy model.mjs alone into an isolated directory without ../../raysynapse/assets/pack.mjs.
  const standaloneDir = join(dir, 'standalone');
  mkdirSync(standaloneDir, { recursive: true });
  const copiedScript = join(standaloneDir, 'model.mjs');
  cpSync(modelScript, copiedScript);
  const outStandalone = join(dir, 'standalone.pack');
  const outRef = join(dir, 'ref.pack');

  const envWithoutRoot = { ...process.env };
  delete envWithoutRoot.RAYSYNAPSE_ROOT;
  const missing = spawnSync(process.execPath, [copiedScript, outStandalone], {
    cwd: tmpdir(),
    env: envWithoutRoot,
    encoding: 'utf8',
  });
  assert.notEqual(missing.status, 0);
  assert.match(missing.stderr, /RAYSYNAPSE_ROOT/);

  const ok = spawnSync(process.execPath, [copiedScript, outStandalone], {
    cwd: tmpdir(),
    env: { ...envWithoutRoot, RAYSYNAPSE_ROOT: repoRoot },
    encoding: 'utf8',
  });
  assert.equal(ok.status, 0, ok.stderr);

  const stats = await writeCameraPack(outRef, { raysynapseRoot: repoRoot });
  const standaloneBytes = readFileSync(outStandalone);
  const refBytes = readFileSync(outRef);
  assert.equal(standaloneBytes.byteLength, expectedBytes);
  assert.equal(
    createHash('sha256').update(standaloneBytes).digest('hex'),
    createHash('sha256').update(refBytes).digest('hex'),
  );
  const parsed = parsePackBinary(standaloneBytes);
  assert.equal(parsed.vertexCount, stats.vertexCount);
  assert.equal(parsed.indexCount, stats.indexCount);

  await assert.rejects(
    () => writeCameraPack(join(dir, 'bad-root.pack'), { raysynapseRoot: join(dir, 'nonexistent') }),
    /RAYSYNAPSE_ROOT/,
  );
});
