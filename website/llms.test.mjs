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

  // Positive control: every link in llms.txt AND every Markdown guide copy resolves inside out (I8).
  assert.deepEqual(validateLlmsSite(out), []);
  const llms = readFileSync(join(out, 'llms.txt'), 'utf8');
  assert(llms.startsWith('# RaySynapse\n'));
  assert(llms.includes('## API digest') && llms.includes('## Starter recipes') && llms.includes('## Guides') && llms.includes('## Optional'));
  assert(!/\bWebGL\b/i.test(llms), 'llms.txt must not mention WebGL');

  // M1: engineering records live under ## Optional, not ## Guides, and descriptions are clean sentences.
  const guidesSection = llms.split('## Guides')[1].split('## Optional')[0];
  const optionalSection = llms.split('## Optional')[1];
  assert(!guidesSection.includes('Production roadmap') && !guidesSection.includes('Test log'), 'Records must be under ## Optional');
  assert(optionalSection.includes('Production roadmap') && optionalSection.includes('Test log'), 'Records missing from ## Optional');
  assert(!llms.includes('[Developer commands](docs/dev/index.md): make start'), 'Command snippet leaked into description');
  assert(!llms.includes('[Light meter](docs/meter/index.md): Follow '), 'Truncated instruction leaked into description');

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
  // I8 + m-c: verify single-line and multi-line links (e.g. docs/upscale/index.md "[forward\npass](...)") are rewritten.
  const agentsCopy = readFileSync(join(out, 'docs/agents/index.md'), 'utf8');
  assert(agentsCopy.includes('../../docs/errors/index.md'), 'guide-to-guide link should resolve to sibling index.md');
  assert(agentsCopy.includes('https://github.com/'), 'source-file link should rewrite to GitHub blob URL at built rev');
  const upscaleCopy = readFileSync(join(out, 'docs/upscale/index.md'), 'utf8');
  assert(!upscaleCopy.includes('](../README.md)'), 'm-c: multi-line link in docs/upscale/index.md must be rewritten');
  assert(upscaleCopy.includes('../../docs/d3d12/index.md'), 'm-c: docs/upscale/index.md multi-line link should point to d3d12/index.md');

  // Negative control 1: broken single-line AND multi-line links in a copied guide MUST be caught by validateLlmsSite() (I8/m-c).
  writeFileSync(join(out, 'docs/agents/index.md'), agentsCopy + '\nSee [Missing](../not-a-real-guide/index.md).\n');
  const copyErrs = validateLlmsSite(out);
  assert(copyErrs.some((e) => e.includes('docs/agents/index.md') && e.includes('../not-a-real-guide/index.md')),
    `expected broken guide-copy link error, got ${copyErrs}`);
  writeFileSync(join(out, 'docs/agents/index.md'), agentsCopy + '\nSee [multi\nline](../broken-multiline/index.md).\n');
  const multiErrs = validateLlmsSite(out);
  assert(multiErrs.some((e) => e.includes('docs/agents/index.md') && e.includes('../broken-multiline/index.md')),
    `expected broken multi-line link error, got ${multiErrs}`);
  writeFileSync(join(out, 'docs/agents/index.md'), agentsCopy);

  // Negative control 2: adding a broken link to llms.txt MUST be caught by validateLlmsSite().
  writeFileSync(join(out, 'llms.txt'), llms + '\n- [Broken](docs/does-not-exist/index.md): missing\n');
  const errs = validateLlmsSite(out);
  assert(errs.some((e) => e.includes('docs/does-not-exist/index.md')), `expected broken link error, got ${errs}`);
});
