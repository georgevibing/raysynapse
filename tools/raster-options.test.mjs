// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import { guide, pipeline, rules, table } from './raster-options.mjs';

test('raster options cover both structs and regenerate the published table', () => {
  const { doc, updated } = guide();
  assert(doc === updated, 'run node tools/raster-options.mjs --write');
  assert.throws(() => table(rules.replace(/^RS_OPTION\(Quality, fogTile,.*$/m, '')), /Missing option Quality_fogTile/);
  assert.throws(() => table(rules.replace('RS_REQUIRES(Effects_fog, Quality_fogTile', 'RS_REQUIRES(Effects_fog, Quality_missing')), /Unknown requirement/);
  assert.match(table(), /Effects::fog. \| Requires .Quality::fogTile/);
  for (const owner of ['Quality', 'Effects']) {
    const start = 'struct ' + owner + ' {';
    assert.throws(() => table(rules, pipeline.replace(start, start + '\n    bool unlisted = false;')), /Missing option .*_unlisted/);
  }
});
