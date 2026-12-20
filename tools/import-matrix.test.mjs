// SPDX-License-Identifier: MIT
// Automated glTF 2.0 import support matrix tests:
// - Verifies every fixture in IMPORT_MATRIX against decoded SCENE002/SKIN0002 bytes.
// - Derives both Game status and Browser viewer drop (pack-glb.mjs) status from the live runs (I5, I6).
// - Verifies full report parity (refusals, clips, notes, dropped, frozen, leftOut) between the
//   browser viewer ("In a game" via model-report.mjs) and the game importer (engine/animation/model.mjs).
// - Verifies docs/import-support.md matches the live-derived table verbatim (zero drift).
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
  const measured = new Map();

  for (const entry of IMPORT_MATRIX) {
    test(`${entry.id}: ${entry.status}`, async (t) => {
      if (entry.needsBasis) {
        const skip = basisTestSkipReason('all');
        if (skip) return t.skip(skip);
      }
      const dir = mkdtempSync(join(tmpdir(), `rs-matrix-${entry.id}-`));
      t.after(() => rmSync(dir, { recursive: true, force: true }));
      const res = await runMatrixEntry(entry, dir);
      measured.set(entry.id, res);
    });
  }

  test('docs/import-support.md matches the live-derived matrix table with zero drift', () => {
    const actual = readFileSync(SUPPORT_DOC_PATH, 'utf8').replaceAll('\r\n', '\n');
    const expected = renderSupportMarkdown(measured).replaceAll('\r\n', '\n');
    assert.equal(
      actual,
      expected,
      'docs/import-support.md drifted from live tools/import-matrix.mjs outcomes; run: node tools/import-matrix.mjs --write',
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
