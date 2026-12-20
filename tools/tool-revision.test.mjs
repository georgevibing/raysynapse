// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import { TOOL_REVISION as NODE_REVISION } from '../engine/assets/tool-revision.mjs';
import { TOOL_REVISION as PACK_REVISION } from '../engine/assets/pack.mjs';
import { TOOL_REVISION as BROWSER_REVISION } from '../examples/model-viewer/web/tool-revision.mjs';
import { checkToolRevision, parseCppRevision, REVISION_TARGETS } from './tool-revision.mjs';
import { readFileSync } from 'node:fs';

test('C++, Node and browser tool-revision constants agree and include package version + commit hash', () => {
  const verified = checkToolRevision();
  const cpp = parseCppRevision(readFileSync(REVISION_TARGETS.cpp, 'utf8'));
  assert.equal(cpp, verified);
  assert.equal(NODE_REVISION, verified);
  assert.equal(PACK_REVISION, verified);
  assert.equal(BROWSER_REVISION, verified);
  assert.match(verified, /^raysynapse \d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?\+[0-9a-f]{7,12}$/);
});
