import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import {
  mkdirSync,
  mkdtempSync,
  readdirSync,
  realpathSync,
  readFileSync,
  rmSync,
  statSync,
  symlinkSync,
  truncateSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { after, before, describe, test } from 'node:test';
import { BATCH_LIMITS, runBatch } from './batch-report.mjs';

const CLI = resolve(import.meta.dirname, 'batch-report.mjs');

function buildGlb(json, binBytes = null) {
  const jsonRaw = new TextEncoder().encode(JSON.stringify(json));
  const jsonPad = (4 - (jsonRaw.byteLength % 4)) % 4;
  const jsonChunkLen = jsonRaw.byteLength + jsonPad;
  const binPad = binBytes ? (4 - (binBytes.byteLength % 4)) % 4 : 0;
  const binChunkLen = binBytes ? binBytes.byteLength + binPad : 0;
  const totalLen = 12 + 8 + jsonChunkLen + (binBytes ? 8 + binChunkLen : 0);

  const out = new Uint8Array(totalLen);
  const dv = new DataView(out.buffer);
  dv.setUint32(0, 0x46546c67, true);
  dv.setUint32(4, 2, true);
  dv.setUint32(8, totalLen, true);

  let pos = 12;
  dv.setUint32(pos, jsonChunkLen, true);
  dv.setUint32(pos + 4, 0x4e4f534a, true);
  pos += 8;
  out.set(jsonRaw, pos);
  out.fill(0x20, pos + jsonRaw.byteLength, pos + jsonChunkLen);
  pos += jsonChunkLen;

  if (binBytes) {
    dv.setUint32(pos, binChunkLen, true);
    dv.setUint32(pos + 4, 0x004e4942, true);
    pos += 8;
    out.set(binBytes, pos);
  }
  return Buffer.from(out);
}

function makeTriangleGlb(extraJson = {}) {
  const pos = new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]);
  const norm = new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1]);
  const idx = new Uint16Array([0, 1, 2, 0]);
  const bin = Buffer.concat([
    Buffer.from(pos.buffer),
    Buffer.from(norm.buffer),
    Buffer.from(idx.buffer),
  ]);
  const json = {
    asset: { version: '2.0', generator: 'RaySynapse Test' },
    scene: 0,
    scenes: [{ nodes: [0] }],
    nodes: [{ name: 'TriNode', mesh: 0 }],
    materials: [{ name: 'Clay', pbrMetallicRoughness: { baseColorFactor: [0.8, 0.4, 0.2, 1] } }],
    meshes: [{ name: 'TriMesh', primitives: [{ attributes: { POSITION: 0, NORMAL: 1 }, indices: 2, material: 0 }] }],
    buffers: [{ byteLength: bin.byteLength }],
    bufferViews: [
      { buffer: 0, byteOffset: 0, byteLength: pos.byteLength },
      { buffer: 0, byteOffset: pos.byteLength, byteLength: norm.byteLength },
      { buffer: 0, byteOffset: pos.byteLength + norm.byteLength, byteLength: 6 },
    ],
    accessors: [
      { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
      { bufferView: 1, componentType: 5126, count: 3, type: 'VEC3' },
      { bufferView: 2, componentType: 5123, count: 3, type: 'SCALAR' },
    ],
    ...extraJson,
  };
  return buildGlb(json, bin);
}

function makeWarningGlb() {
  return makeTriangleGlb({
    scenes: [{ nodes: [0, 1] }],
    nodes: [{ name: 'TriNode', mesh: 0 }, { name: 'ShotCam', camera: 0 }],
    cameras: [{ type: 'perspective', perspective: { yfov: 0.7, znear: 0.1 } }],
    animations: [{ name: 'Bend', channels: [], samplers: [] }],
  });
}

function sha256Hex(buf) {
  return createHash('sha256').update(buf).digest('hex');
}

function runCli(args, options = {}) {
  return spawnSync(process.execPath, [CLI, ...args], {
    encoding: 'utf8',
    maxBuffer: 8 * 1024 * 1024,
    ...options,
  });
}

describe('batch-report CLI', () => {
  let root;
  let dirA;
  let dirB;
  let validPath;
  let warningPath;
  let malformedPath;
  let dupAPath;
  let dupBPath;
  let oversizedPath;
  let subDirPath;
  let validBytes;
  let warningBytes;
  let malformedBytes;
  let dupBBytes;

  before(() => {
    root = mkdtempSync(join(realpathSync(tmpdir()), 'rs-batch-secret-'));
    dirA = join(root, 'secret-folder-alpha');
    dirB = join(root, 'secret-folder-beta');
    subDirPath = join(root, 'nested-directory');
    mkdirSync(dirA);
    mkdirSync(dirB);
    mkdirSync(subDirPath);

    validBytes = makeTriangleGlb();
    warningBytes = makeWarningGlb();
    malformedBytes = Buffer.from('not-a-valid-glb-payload', 'utf8');
    dupBBytes = makeTriangleGlb({ asset: { version: '2.0', generator: 'Second Folder Variant' } });

    validPath = join(root, 'valid.glb');
    warningPath = join(root, 'camera-and-anim.glb');
    malformedPath = join(root, 'corrupt.glb');
    dupAPath = join(dirA, 'ticket.glb');
    dupBPath = join(dirB, 'ticket.glb');
    oversizedPath = join(root, 'oversized-sparse.glb');

    writeFileSync(validPath, validBytes);
    writeFileSync(warningPath, warningBytes);
    writeFileSync(malformedPath, malformedBytes);
    writeFileSync(dupAPath, validBytes);
    writeFileSync(dupBPath, dupBBytes);
    writeFileSync(oversizedPath, Buffer.alloc(0));
    truncateSync(oversizedPath, BATCH_LIMITS.maxFileBytes + 4096);
  });

  after(() => {
    rmSync(root, { recursive: true, force: true });
  });

  test('accepts a valid GLB with exit 0, exact sha256, and no path leaks', () => {
    const res = runCli([validPath]);
    assert.equal(res.status, 0, res.stderr);
    assert.equal(res.stderr, '');
    assert(!res.stdout.includes(root), 'stdout must not leak temp directory path');

    const data = JSON.parse(res.stdout);
    assert.equal(data.mode, 'metadata-preflight');
    assert.equal(data.strict, false);
    assert.equal(data.truncated, false);
    assert.deepEqual(data.totals, {
      files: 1,
      compatible: 1,
      warnings: 0,
      rejected: 0,
      bytesInspected: validBytes.byteLength,
    });
    assert.equal(data.files.length, 1);
    const entry = data.files[0];
    assert.equal(entry.ordinal, 1);
    assert.equal(entry.file, 'valid.glb');
    assert.equal(entry.size, validBytes.byteLength);
    assert.equal(entry.sha256, sha256Hex(validBytes));
    assert.equal(entry.ok, true);
    assert.equal(entry.status, 'compatible');
    assert.equal(entry.reportTruncated, false);
    assert.equal(entry.report.ok, true);
    assert(entry.report.features.supported.some((item) => item.code === 'geometry.triangles'));
  });

  test('rejects malformed GLB with exit 3 and never marks it compatible', () => {
    const res = runCli([malformedPath]);
    assert.equal(res.status, 3);
    assert(!res.stdout.includes(root));

    const data = JSON.parse(res.stdout);
    assert.equal(data.totals.compatible, 0);
    assert.equal(data.totals.rejected, 1);
    const entry = data.files[0];
    assert.equal(entry.ordinal, 1);
    assert.equal(entry.file, 'corrupt.glb');
    assert.equal(entry.size, malformedBytes.byteLength);
    assert.equal(entry.sha256, sha256Hex(malformedBytes));
    assert.equal(entry.ok, false);
    assert.equal(entry.status, 'rejected');
    assert.equal(entry.report.ok, false);
    assert.equal(entry.report.status, 'rejected');
    assert(entry.report.fixes.length > 0 && typeof entry.report.fixes[0].action === 'string');
  });

  test('handles repeated basenames in distinct folders by ordinal and sha256 without leaking folders', () => {
    const res = runCli([dupAPath, dupBPath]);
    assert.equal(res.status, 0, res.stderr);
    assert(!res.stdout.includes('secret-folder-alpha'));
    assert(!res.stdout.includes('secret-folder-beta'));
    assert(!res.stdout.includes(root));

    const data = JSON.parse(res.stdout);
    assert.equal(data.totals.files, 2);
    assert.equal(data.totals.compatible, 2);
    assert.equal(data.files[0].ordinal, 1);
    assert.equal(data.files[1].ordinal, 2);
    assert.equal(data.files[0].file, 'ticket.glb');
    assert.equal(data.files[1].file, 'ticket.glb');
    assert.notEqual(data.files[0].sha256, data.files[1].sha256);
    assert.equal(data.files[0].sha256, sha256Hex(validBytes));
    assert.equal(data.files[1].sha256, sha256Hex(dupBBytes));
  });

  test('rejects oversized sparse file before reading with exit 3 and null sha256', () => {
    const res = runCli([oversizedPath]);
    assert.equal(res.status, 3);
    assert(!res.stdout.includes(root));

    const data = JSON.parse(res.stdout);
    assert.equal(data.totals.rejected, 1);
    assert.equal(data.totals.bytesInspected, 0);
    const entry = data.files[0];
    assert.equal(entry.file, 'oversized-sparse.glb');
    assert.equal(entry.size, BATCH_LIMITS.maxFileBytes + 4096);
    assert.equal(entry.sha256, null);
    assert.equal(entry.ok, false);
    assert.equal(entry.status, 'rejected');
    assert.equal(entry.report.features.rejected[0].code, 'budget.file_size');
  });

  test('rejects directory and symlink before reading without leaking paths', () => {
    const res = runCli([subDirPath]);
    assert.equal(res.status, 3);
    assert(!res.stdout.includes(root));
    assert(!res.stderr.includes(root));

    const data = JSON.parse(res.stdout);
    assert.equal(data.totals.rejected, 1);
    assert.equal(data.totals.bytesInspected, 0);
    assert.equal(data.files[0].file, 'nested-directory');
    assert.equal(data.files[0].sha256, null);
    assert.equal(data.files[0].ok, false);
    assert.equal(data.files[0].report.features.rejected[0].code, 'io.directory');

    const linkPath = join(root, 'link-to-valid.glb');
    let linkCreated = false;
    try {
      symlinkSync(validPath, linkPath, 'file');
      linkCreated = true;
    } catch (err) {
      if (err?.code !== 'EPERM' && err?.code !== 'EACCES') throw err;
    }
    if (linkCreated) {
      const linkRes = runCli([linkPath]);
      assert.equal(linkRes.status, 3);
      assert(!linkRes.stdout.includes(root));
      const linkData = JSON.parse(linkRes.stdout);
      assert.equal(linkData.files[0].sha256, null);
      assert.equal(linkData.files[0].ok, false);
      assert.equal(linkData.files[0].report.features.rejected[0].code, 'io.symlink');
    }

    const junctionDir = join(root, 'junction-parent');
    symlinkSync(dirA, junctionDir, process.platform === 'win32' ? 'junction' : 'dir');
    try {
      for (const [args, opts] of [
        [[join(junctionDir, 'ticket.glb')], {}],
        [['./junction-parent/ticket.glb'], { cwd: root }],
      ]) {
        const juncRes = runCli(args, opts);
        assert.equal(juncRes.status, 3);
        assert(!juncRes.stdout.includes(root));
        assert(!juncRes.stdout.includes('junction-parent'));
        const juncData = JSON.parse(juncRes.stdout);
        assert.equal(juncData.totals.rejected, 1);
        assert.equal(juncData.totals.bytesInspected, 0);
        assert.equal(juncData.files[0].sha256, null);
        assert.equal(juncData.files[0].ok, false);
        assert.equal(juncData.files[0].report.features.rejected[0].code, 'io.symlink');
      }
    } finally {
      rmSync(junctionDir, { recursive: true, force: true });
    }
  });

  test('exits 0 on ordinary warnings, 2 on --strict warnings, and 3 when rejection also occurs', () => {
    const normal = runCli([warningPath]);
    assert.equal(normal.status, 0);
    const normalData = JSON.parse(normal.stdout);
    assert.equal(normalData.totals.warnings, 1);
    assert.equal(normalData.files[0].status, 'compatible_with_warnings');
    const camItem = normalData.files[0].report.features.approximated.find(
      (item) => item.code === 'scene.cameras_omitted',
    );
    assert(camItem && camItem.detail.includes('nodes[1].camera'));
    assert(normalData.files[0].report.fixes.some((fix) => fix.action.includes('bind/rest pose')));

    const strict = runCli(['--strict', warningPath]);
    assert.equal(strict.status, 2);
    const strictData = JSON.parse(strict.stdout);
    assert.equal(strictData.strict, true);
    assert.equal(strictData.totals.warnings, 1);

    const strictRejected = runCli(['--strict', warningPath, malformedPath]);
    assert.equal(strictRejected.status, 3);
    const mixedData = JSON.parse(strictRejected.stdout);
    assert.equal(mixedData.totals.warnings, 1);
    assert.equal(mixedData.totals.rejected, 1);
  });

  test('never mutates input files or creates output files', () => {
    const beforeFiles = readdirSync(root).sort();
    const beforeStat = statSync(validPath);
    const beforeBuf = readFileSync(validPath);

    const res = runCli([validPath, warningPath, malformedPath]);
    assert.equal(res.status, 3);

    const afterFiles = readdirSync(root).sort();
    const afterStat = statSync(validPath);
    const afterBuf = readFileSync(validPath);

    assert.deepEqual(afterFiles, beforeFiles);
    assert.equal(afterStat.size, beforeStat.size);
    assert.equal(afterStat.mtimeMs, beforeStat.mtimeMs);
    assert.equal(Buffer.compare(afterBuf, beforeBuf), 0);
  });

  test('enforces usage errors and boundary limits (maxFiles, maxTotalBytes, maxResponseBytes)', () => {
    assert.equal(runCli([]).status, 1);
    assert.equal(runCli(['--unknown-flag', validPath]).status, 1);

    const urlRes = runCli(['https://example.com/secret/model.glb']);
    assert.equal(urlRes.status, 1);
    assert(!urlRes.stderr.includes('example.com'));

    for (const badPath of [
      'file:///tmp/secret/model.glb',
      'file:secret.glb',
      'smb://secret-host/share/model.glb',
      'C://secret-host/model.glb',
      'C:secret.glb',
      '\\\\secret-host\\share\\model.glb',
      '//secret-host/share/model.glb',
      '\\\\?\\C:\\secret\\model.glb',
      '\\\\.\\PhysicalDrive0',
      '\\??\\C:\\secret\\model.glb',
      'NUL',
      '../secret.glb',
      `${dirA}/../valid.glb`,
    ]) {
      const badRes = runCli([badPath]);
      assert.equal(badRes.status, 1, `expected exit 1 for ${badPath}`);
      assert.equal(badRes.stdout, '');
      assert(!badRes.stderr.includes('secret'));
    }

    const directUnc = runBatch(['\\\\secret-host\\share\\model.glb']);
    assert.equal(directUnc.exitCode, 3);
    assert.equal(directUnc.output.files[0].sha256, null);
    assert.equal(directUnc.output.files[0].report.features.rejected[0].code, 'io.invalid_path');

    const dotRelRes = runCli(['./valid.glb'], { cwd: root });
    assert.equal(dotRelRes.status, 0, dotRelRes.stderr);
    const dotRelData = JSON.parse(dotRelRes.stdout);
    assert.equal(dotRelData.files[0].file, 'valid.glb');
    assert.equal(dotRelData.files[0].sha256, sha256Hex(validBytes));

    const helpRes = runCli(['--help']);
    assert.equal(helpRes.status, 0);
    assert(helpRes.stdout.includes('Usage:'));

    const tooMany = Array.from({ length: BATCH_LIMITS.maxFiles + 1 }, () => validPath);
    const limitRes = runCli(tooMany);
    assert.equal(limitRes.status, 1);
    assert.equal(limitRes.stdout, '');

    const byteBounded = runBatch([validPath, dupBPath], {
      limits: { maxTotalBytes: validBytes.byteLength },
    });
    assert.equal(byteBounded.exitCode, 3);
    assert.equal(byteBounded.output.totals.compatible, 1);
    assert.equal(byteBounded.output.totals.rejected, 1);
    assert.equal(byteBounded.output.totals.bytesInspected, validBytes.byteLength);
    assert.equal(byteBounded.output.files[1].sha256, null);
    assert.equal(byteBounded.output.files[1].report.features.rejected[0].code, 'budget.batch_bytes');

    const respBounded = runBatch([warningPath, validPath], {
      limits: { maxResponseBytes: 1800 },
    });
    assert.equal(respBounded.exitCode, 0);
    assert.equal(respBounded.output.truncated, true);
    assert(respBounded.output.files.some((entry) => entry.reportTruncated));
    assert(Buffer.byteLength(`${JSON.stringify(respBounded.output)}\n`, 'utf8') <= 1800);
  });

  test('stays strictly within 2 MiB UTF-8 response bound for 128x 64-required + 64-optional long extensions', () => {
    const reqExts = Array.from({ length: 64 }, (_, i) => `EXT_req_${String(i).padStart(2, '0')}_${'r'.repeat(90)}`);
    const optExts = Array.from({ length: 64 }, (_, i) => `EXT_opt_${String(i).padStart(2, '0')}_${'o'.repeat(90)}`);
    const stressPath = join(root, 'ext-stress.glb');
    writeFileSync(stressPath, makeTriangleGlb({
      asset: { version: '2.0', generator: 'C:/private/leak.txt' },
      extensionsRequired: reqExts,
      extensionsUsed: [...reqExts, ...optExts],
    }));
    try {
      const res = runCli(Array.from({ length: BATCH_LIMITS.maxFiles }, () => stressPath));
      assert.equal(res.status, 3);
      assert.equal(res.stderr, '');
      const utf8Bytes = Buffer.byteLength(res.stdout, 'utf8');
      assert(utf8Bytes <= BATCH_LIMITS.maxResponseBytes, `stdout ${utf8Bytes} exceeded ${BATCH_LIMITS.maxResponseBytes}`);
      assert(!res.stdout.includes(root));

      const data = JSON.parse(res.stdout);
      assert.equal(data.truncated, true);
      assert.equal(data.totals.files, BATCH_LIMITS.maxFiles);
      assert.equal(data.totals.rejected, BATCH_LIMITS.maxFiles);
      assert.equal(data.files.length, BATCH_LIMITS.maxFiles);
      assert(data.files.some((entry) => entry.reportTruncated));
      for (const entry of data.files) {
        assert.equal(entry.ok, false);
        assert.equal(entry.status, 'rejected');
        if (entry.reportTruncated) {
          assert.equal(entry.report.truncated, true);
          assert.equal(entry.report.ok, false);
          assert(Buffer.byteLength(JSON.stringify(entry), 'utf8') < 1280);
        }
      }
      // Untrusted embedded GLB metadata is distinct from host path suppression.
      const single = JSON.parse(runCli([stressPath]).stdout);
      assert.equal(single.files[0].report.file.generator, 'C:/private/leak.txt');
    } finally {
      rmSync(stressPath, { force: true });
    }
  });

  test('refuses a short read even when the prefix is a complete GLB', () => {
    const target = join(root, 'changing.glb');
    writeFileSync(target, Buffer.concat([validBytes, Buffer.alloc(8)]));
    // Isolate a simulated early EOF in a child, leaving the input unchanged.
    const preload = `
      import fs from 'node:fs';
      import { syncBuiltinESMExports } from 'node:module';
      const original = fs.readSync;
      let shortFd;
      fs.readSync = (fd, buffer, offset, length, position) => {
        if (fd === shortFd) return 0;
        if (position === null && length === ${validBytes.length + 8}) {
          shortFd = fd;
          return original(fd, buffer, offset, length - 8, position);
        }
        return original(fd, buffer, offset, length, position);
      };
      syncBuiltinESMExports();
    `;
    const res = spawnSync(process.execPath, [
      '--import', 'data:text/javascript,' + encodeURIComponent(preload), CLI, target,
    ], { encoding: 'utf8' });
    assert.equal(res.status, 3, res.stderr);
    const [entry] = JSON.parse(res.stdout).files;
    assert.equal(entry.sha256, null);
    assert.equal(entry.report.features.rejected[0].code, 'io.file_changed');
  });

  test('produces deterministic byte-for-byte identical results across repeated runs', () => {
    const batch = [validPath, warningPath, malformedPath, subDirPath, dupAPath, dupBPath];
    const first = runCli(batch);
    const second = runCli(batch);
    assert.equal(first.status, 3);
    assert.equal(second.status, first.status);
    assert.equal(second.stderr, first.stderr);
    assert.equal(second.stdout, first.stdout);
  });
});
