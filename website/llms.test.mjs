import assert from 'node:assert/strict';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';

import { docs, validateLlmsSite } from './docs.mjs';

test('site docs build writes valid llms.txt, llms-full.txt and plain Markdown copies with negative control', (t) => {
  const out = mkdtempSync(join(tmpdir(), 'raysynapse-llms-'));
  t.after(() => rmSync(out, { recursive: true, force: true }));
  mkdirSync(join(out, 'media'), { recursive: true });

  docs(out);

  // Positive control: every link in llms.txt resolves, llms-full.txt has digest + recipes, every guide has index.md.
  assert.deepEqual(validateLlmsSite(out), []);
  const llms = readFileSync(join(out, 'llms.txt'), 'utf8');
  assert(llms.startsWith('# RaySynapse\n'));
  assert(llms.includes('## API digest') && llms.includes('## Starter recipes') && llms.includes('## Guides'));
  assert(!/\bWebGL\b/i.test(llms), 'llms.txt must not mention WebGL');

  const full = readFileSync(join(out, 'llms-full.txt'), 'utf8');
  for (const needle of [
    'engine::stage::Stage',
    'engine::gpu::Pipeline',
    'engine::animation::Graph',
    'setSunCascades',
    'ExposureMode',
    'CompressionSupport',
    '# Drive a character with the animation graph',
    '# Sun shadow cascades',
    '# Automatic exposure',
    '# HDR display output',
    '# Compressed textures',
  ]) {
    assert(full.includes(needle), `llms-full.txt missing ${needle}`);
  }
  assert(existsSync(join(out, 'docs/index.md')));
  assert(existsSync(join(out, 'docs/agents/index.md')));
  assert(existsSync(join(out, 'docs/api/stage.md')));
  assert(existsSync(join(out, 'docs/recipes/animation-graph.md')));

  // Negative control: adding a broken link to llms.txt MUST be caught by validateLlmsSite().
  writeFileSync(join(out, 'llms.txt'), llms + '\n- [Broken](docs/does-not-exist/index.md): missing\n');
  const errs = validateLlmsSite(out);
  assert(errs.some((e) => e.includes('docs/does-not-exist/index.md')), `expected broken link error, got ${errs}`);
});
