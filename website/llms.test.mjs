import assert from 'node:assert/strict';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';

import { collectMarkdownLinks, docs, rewriteMarkdownLinks, validateLlmsSite } from './docs.mjs';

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
  assert(!guidesSection.includes('[Acceptance tests]') && !guidesSection.includes('[Test log]'), 'Records must be under ## Optional');
  assert(optionalSection.includes('[Acceptance tests]') && optionalSection.includes('[Test log]'), 'Records missing from ## Optional');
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
  assert(readFileSync(join(out, 'docs/agent-json/index.md'), 'utf8').includes('https://github.com/'), 'source-file link should rewrite to GitHub blob URL at built rev');
  const one = readFileSync(join(out, 'llms-typescript.txt'), 'utf8');
  assert(one.length < 60000 && one.includes('createRenderer') && one.includes('# TypeScript recipes') && one.includes('# Make it look good'));
  for (const link of collectMarkdownLinks(one)) assert.match(link, /^(https:|#)/, 'llms-typescript.txt is read without its neighbours');
  const upscaleCopy = readFileSync(join(out, 'docs/upscale/index.md'), 'utf8');
  assert(!upscaleCopy.includes('](../README.md)'), 'm-c: multi-line link in docs/upscale/index.md must be rewritten');
  assert(upscaleCopy.includes('../../docs/d3d12/index.md'), 'm-c: docs/upscale/index.md multi-line link should point to d3d12/index.md');

  // m-g: lone backtick in District key table (`**`**`) must NOT hide the 5 guide links below it!
  const districtCopy = readFileSync(join(out, 'docs/district/index.md'), 'utf8');
  assert(districtCopy.includes('| **`** |'), 'Expected District free-flight backtick row');
  for (const stale of ['../../docs/stage.md', '../../docs/loading.md', '../../docs/display.md']) {
    assert(!districtCopy.includes(`(${stale}`), `m-g: unrewritten link ${stale} leaked in docs/district/index.md`);
  }
  assert(districtCopy.includes('../../docs/stage/index.md'), 'm-g: District Stage link must be rewritten');
  assert(districtCopy.includes('../../docs/loading/index.md'), 'm-g: District loading link must be rewritten');
  assert(districtCopy.includes('../../docs/display/index.md'), 'm-g: District display link must be rewritten');

  // m-g unit checks: CommonMark code spans require matching backtick runs in the same paragraph/cell.
  const districtRowSample = [
    '| Key | What happens |',
    '|---|---|',
    '| **`** | Fly the camera with WASD, Q, E and the mouse. Press it again to return |',
    '',
    'See `assets::Stream` in [Stage](../../docs/stage.md) and ``code ` [ignored](fake.md)`` and `[also ignored](fake2.md)`.',
  ].join('\n');
  assert.deepEqual(collectMarkdownLinks(districtRowSample), ['../../docs/stage.md']);
  const rewrittenSample = rewriteMarkdownLinks(districtRowSample, (h) => h.replace('.md', '/index.md'));
  assert(rewrittenSample.includes('[Stage](../../docs/stage/index.md)'), rewrittenSample);
  assert(rewrittenSample.includes('[ignored](fake.md)') && rewrittenSample.includes('[also ignored](fake2.md)'), rewrittenSample);

  // G3-m1: same-paragraph and same-table-row cases that specifically fail if the code-span defence
  // OR the GFM table-cell split defence is removed (no blank line separates the lone backtick from the link).
  // In CommonMark 6.1 an unmatched single backtick cannot close on a double-backtick span or swallow the paragraph.
  const sameParagraphSample = 'Press ` to fly, then read [Stage](../../docs/stage.md) and ``double`` or [Loading](../../docs/loading.md).';
  assert.deepEqual(collectMarkdownLinks(sameParagraphSample), ['../../docs/stage.md', '../../docs/loading.md']);
  assert(rewriteMarkdownLinks(sameParagraphSample, (h) => h.replace('.md', '/index.md')).includes('[Stage](../../docs/stage/index.md)'));

  const sameTableRowSample = '| **`** | Read [Stage](../../docs/stage.md) and `assets::Stream` |';
  assert.deepEqual(collectMarkdownLinks(sameTableRowSample), ['../../docs/stage.md']);
  assert(rewriteMarkdownLinks(sameTableRowSample, (h) => h.replace('.md', '/index.md')).includes('[Stage](../../docs/stage/index.md)'));

  // Negative control 1: broken single-line, multi-line, post-District-row, same-paragraph AND same-table-row
  // links in a copied guide MUST be caught by validateLlmsSite() (I8/m-c/m-g/G3-m1).
  writeFileSync(join(out, 'docs/agents/index.md'), agentsCopy + '\nSee [Missing](../not-a-real-guide/index.md).\n');
  const copyErrs = validateLlmsSite(out);
  assert(copyErrs.some((e) => e.includes('docs/agents/index.md') && e.includes('../not-a-real-guide/index.md')),
    `expected broken guide-copy link error, got ${copyErrs}`);
  writeFileSync(join(out, 'docs/agents/index.md'), agentsCopy + '\nSee [multi\nline](../broken-multiline/index.md).\n');
  const multiErrs = validateLlmsSite(out);
  assert(multiErrs.some((e) => e.includes('docs/agents/index.md') && e.includes('../broken-multiline/index.md')),
    `expected broken multi-line link error, got ${multiErrs}`);
  writeFileSync(
    join(out, 'docs/agents/index.md'),
    agentsCopy + '\n| **`** | Fly the camera |\n\nUses `assets::Stream` and [BrokenAfterBacktick](../../docs/stage.md).\n',
  );
  const backtickErrs = validateLlmsSite(out);
  assert(backtickErrs.some((e) => e.includes('docs/agents/index.md') && e.includes('../../docs/stage.md')),
    `m-g negative control failed: broken link after District backtick row was hidden! Got ${backtickErrs}`);
  writeFileSync(
    join(out, 'docs/agents/index.md'),
    agentsCopy + '\nPress ` to fly, then see [BrokenSamePara](../missing-same-para/index.md) and ``double``.\n',
  );
  const sameParaErrs = validateLlmsSite(out);
  assert(sameParaErrs.some((e) => e.includes('docs/agents/index.md') && e.includes('../missing-same-para/index.md')),
    `G3-m1 same-paragraph negative control failed: got ${sameParaErrs}`);
  writeFileSync(
    join(out, 'docs/agents/index.md'),
    agentsCopy + '\n| **`** | Read [BrokenSameRow](../missing-same-row/index.md) and `assets::Stream` |\n',
  );
  const sameRowErrs = validateLlmsSite(out);
  assert(sameRowErrs.some((e) => e.includes('docs/agents/index.md') && e.includes('../missing-same-row/index.md')),
    `G3-m1 same-table-row negative control failed: got ${sameRowErrs}`);
  writeFileSync(join(out, 'docs/agents/index.md'), agentsCopy);

  // Negative control 2: adding a broken link to llms.txt MUST be caught by validateLlmsSite().
  writeFileSync(join(out, 'llms.txt'), llms + '\n- [Broken](docs/does-not-exist/index.md): missing\n');
  const errs = validateLlmsSite(out);
  assert(errs.some((e) => e.includes('docs/does-not-exist/index.md')), `expected broken link error, got ${errs}`);
});
