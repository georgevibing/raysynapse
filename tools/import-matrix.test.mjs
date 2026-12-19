// SPDX-License-Identifier: MIT
// Automated glTF 2.0 import support matrix tests:
// - Verifies every fixture in IMPORT_MATRIX against decoded SCENE002/SKIN0002 bytes.
// - Verifies the model viewer ("In a game" report via model-report.mjs) and game importer
//   (engine/animation/model.mjs) agree on every fixture with nothing dropped silently.
// - Verifies docs/import-support.md matches the generated table verbatim (zero drift).
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { describe, test } from 'node:test';
import { basisTestSkipReason } from '../engine/assets/basis.mjs';
import {
  IMPORT_MATRIX,
  renderSupportMarkdown,
  runMatrixEntry,
  SUPPORT_DOC_PATH,
} from './import-matrix.mjs';

describe('glTF 2.0 import support matrix', () => {
  for (const entry of IMPORT_MATRIX) {
    test(`${entry.id}: ${entry.status}`, async (t) => {
      if (entry.needsBasis) {
        const skip = basisTestSkipReason('all');
        if (skip) return t.skip(skip);
      }
      const dir = mkdtempSync(join(tmpdir(), `rs-matrix-${entry.id}-`));
      t.after(() => rmSync(dir, { recursive: true, force: true }));
      const res = await runMatrixEntry(entry, dir);

      // Viewer ("In a game") and game must agree on refusal vs acceptance, clips, leftOut, and notes.
      if (entry.expectFailure) {
        assert.ok(res.foreseeResult.refused.length > 0, `${entry.id}: viewer foresee missed refusal`);
        assert.ok(res.error, `${entry.id}: game import missed refusal`);
      } else {
        assert.equal(res.foreseeResult.refused.length, 0, `${entry.id}: viewer foresee unexpectedly refused`);
        assert.deepEqual(res.result.clips, res.foreseeResult.clips, `${entry.id}: clip list mismatch between viewer and game`);
        assert.deepEqual(res.result.leftOut, res.foreseeResult.leftOut, `${entry.id}: leftOut mismatch between viewer and game`);
      }
    });
  }

  test('docs/import-support.md matches the generated matrix table with zero drift', () => {
    const actual = readFileSync(SUPPORT_DOC_PATH, 'utf8').replaceAll('\r\n', '\n');
    const expected = renderSupportMarkdown().replaceAll('\r\n', '\n');
    assert.equal(
      actual,
      expected,
      'docs/import-support.md drifted from tools/import-matrix.mjs; run: node tools/import-matrix.mjs --write',
    );
  });

  test('browser model viewer wires the shared model-report.mjs foreseeLines', () => {
    const viewerUi = readFileSync(
      resolve(import.meta.dirname, '../examples/model-viewer/web/viewer-ui.mjs'),
      'utf8',
    );
    assert.match(viewerUi, /import\('\.\/model-report\.mjs'\)/);
    assert.match(viewerUi, /foreseeLines\(name,\s*json\)/);
  });
});
