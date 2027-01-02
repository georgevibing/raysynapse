import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { NodeIO } from '@gltf-transform/core';
import { PNG } from 'pngjs';
import { compileScene } from '../../raysynapse/assets/gltf.mjs';
import { convert, examplePanel, makePanel } from './light-panel.mjs';
import { packGlb } from './web/pack-glb.mjs';

function verifyCells({ draws, materials, indices, vertices, textures }, { width, height, data }) {
  assert.equal(textures.length, 0);
  // Sample away from both cell edges and the shared triangle diagonal.
  const edge = (a, b, x, y) => (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
  const faces = [];
  for (const { material, first, count } of draws) {
    for (let k = first; k < first + count; k += 3) {
      const [a, b, c] = Array.from(indices.slice(k, k + 3), i => vertices.subarray(i * 16, i * 16 + 6));
      assert(edge(a, b, c[0], c[1]) > 0);
      for (const v of [a, b, c]) assert.deepEqual([...v.slice(2)], [0, 0, 0, 1]);
      faces.push({ a, b, c, rgb: materials[material].factors.slice(4, 7) });
    }
  }
  // Every internal edge must have an exact partner across materials.
  // A corner landing part-way along an edge can crack after raster snapping.
  const exposed = new Set();
  for (const { a, b, c } of faces) {
    for (const [p, q] of [[a, b], [b, c], [c, a]]) {
      if ((p[0] === q[0] && Math.abs(p[0]) === 0.5) ||
          (p[1] === q[1] && (p[1] === 0 || p[1] === Math.fround(height / width)))) continue;
      const from = p[0] + ',' + p[1], to = q[0] + ',' + q[1];
      if (!exposed.delete(to + ':' + from)) exposed.add(from + ':' + to);
    }
  }
  assert.equal(exposed.size, 0, 'Unmatched internal edges can leave holes in the sign');
  for (let row = 0; row < height; row++) {
    for (let col = 0; col < width; col++) {
      const x = (col + 0.3743) / width - 0.5;
      const y = (height - row - 0.5139) / width;
      const hits = faces.filter(({ a, b, c }) =>
        edge(a, b, x, y) >= 0 && edge(b, c, x, y) >= 0 && edge(c, a, x, y) >= 0);
      assert.equal(hits.length, 1, 'coverage at ' + [col, row]);
      for (const [channel, radiance] of hits[0].rgb.entries()) {
        // Independent inverse transfer. Strength must have been applied once.
        const v = radiance / 4;
        const s = v <= 0.0031308 ? 12.92 * v : 1.055 * v ** (1 / 2.4) - 0.055;
        assert.equal(Math.round(s * 255), data[(row * width + col) * 4 + channel]);
      }
    }
  }
}

function report(file, strict, expected) {
  const cmd = join(import.meta.dirname, 'batch-report.mjs');
  const args = strict ? [cmd, '--strict', file] : [cmd, file];
  const result = spawnSync(process.execPath, args, { encoding: 'utf8' });
  assert.equal(result.status, expected, result.stderr || result.stdout);
  return JSON.parse(result.stdout).files[0].report;
}

export async function checkPanels(parse) {
  const dir = mkdtempSync(join(realpathSync(tmpdir()), 'rs-panel-')); // The importer refuses links, and macOS keeps /var behind one.
  try {
    const png = join(dir, 'sign.png');
    const control = new PNG({ width: 2, height: 2 });
    control.data.set([255, 255, 255, 255, 0, 0, 0, 255, 128, 128, 128, 255, 255, 5, 0, 255]);
    writeFileSync(png, PNG.sync.write(control));

    // The same artwork as an emissive texture on one quad becomes uniformly bright. The report has to say so.
    const io = new NodeIO();
    const solid = { width: 1, height: 1, data: Uint8Array.of(255, 255, 255, 255) };
    const source = await io.readBinary((await makePanel(solid)).bytes);
    source.getRoot().listMaterials()[0].setEmissiveTexture(
      source.createTexture().setMimeType('image/png').setImage(readFileSync(png)));
    const uv = source.createAccessor().setBuffer(source.getRoot().listBuffers()[0])
      .setType('VEC2').setArray(Float32Array.of(0, 1, 1, 1, 1, 0, 0, 0));
    source.getRoot().listMeshes()[0].listPrimitives()[0].setAttribute('TEXCOORD_0', uv);
    const original = join(dir, 'textured.glb');
    await io.write(original, source);
    report(original, false, 0);
    const warning = report(original, true, 2);
    assert(warning.features.approximated.some(item => item.code === 'material.emissive_texture'));
    assert(warning.fixes.some(item => item.action.includes('light-panel.mjs')));
    const fallback = parse((await packGlb(Uint8Array.from(readFileSync(original)).buffer)).bytes);
    assert.deepEqual(fallback.materials[0].factors.slice(4, 7), [1, 1, 1]);
    assert.deepEqual(fallback.materials[0].maps, [-1, -1, -1]);

    for (const example of [false, true]) {
      const image = example ? examplePanel() : control;
      const output = join(dir, example ? 'open.glb' : 'converted.glb');
      const args = [example ? '--example' : png, output, '--strength', '4'];
      const result = spawnSync(process.execPath, [join(import.meta.dirname, 'light-panel.mjs'), ...args],
        { encoding: 'utf8' });
      assert.equal(result.status, 0, result.stderr);
      const stats = JSON.parse(result.stdout);
      const bytes = readFileSync(output);
      await assert.rejects(convert(args), { code: 'EEXIST' });
      assert.deepEqual(readFileSync(output), bytes);
      assert.equal(stats.materials, example ? 3 : 4);
      assert.equal(stats.triangles, example ? 296 : 8);
      report(output, true, 0);
      const packed = join(dir, 'offline.pack');
      await compileScene(output, packed);
      verifyCells(parse(readFileSync(packed)), image);
      const web = await packGlb(Uint8Array.from(bytes).buffer);
      verifyCells(parse(web.bytes), image);
    }
    const invalid = join(dir, 'invalid.glb');
    for (const option of [['--width', '0'], ['--strength', 'NaN'], ['--strength', '1001']])
      await assert.rejects(convert([png, invalid, ...option]), /Choose/);
    const bad = readFileSync(png);
    bad.writeUInt32BE(513, 16);
    writeFileSync(png, bad);
    await assert.rejects(convert([png, invalid]), /512/);
    assert.throws(() => readFileSync(invalid), { code: 'ENOENT' });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}
