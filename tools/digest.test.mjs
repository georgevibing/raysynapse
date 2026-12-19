import assert from 'node:assert/strict';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';

import {
  BUDGETS,
  MODULES,
  checkDigest,
  collectSymbols,
  renderDigest,
  verifyDocSymbols,
  writeDigest,
} from './digest.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');

function temporary(t) {
  const dir = mkdtempSync(join(tmpdir(), 'digest-test-'));
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  return dir;
}

function copyHeadersAndDigest(dest) {
  for (const mod of MODULES) {
    for (const rel of mod.headers) {
      const target = join(dest, rel);
      mkdirSync(dirname(target), { recursive: true });
      cpSync(join(root, rel), target);
    }
  }
  cpSync(join(root, 'docs/api'), join(dest, 'docs/api'), { recursive: true });
}

test('API digest is up to date and within every line budget', () => {
  const res = checkDigest(root);
  assert.deepEqual(res.diffs, [], `Digest out of date: ${res.diffs.join(', ')}`);
  assert.deepEqual(res.stats.violations, [], `Digest budget violations: ${res.stats.violations.join(', ')}`);
  assert(res.stats.indexLines <= BUDGETS.indexMaxLines, `index.md ${res.stats.indexLines} > ${BUDGETS.indexMaxLines}`);
  for (const [name, lines] of Object.entries(res.stats.moduleLines)) {
    assert(lines <= BUDGETS.moduleMaxLines, `${name} ${lines} > ${BUDGETS.moduleMaxLines}`);
  }
  assert(res.stats.totalLines <= BUDGETS.totalMaxLines, `total ${res.stats.totalLines} > ${BUDGETS.totalMaxLines}`);
  // Merged programme features must be present in the generated digest.
  const pipelineMd = res.files.get('pipeline.md');
  assert(pipelineMd.includes('setSunCascades'), 'pipeline.md must cover sun cascades');
  assert(pipelineMd.includes('ExposureMode'), 'pipeline.md must cover automatic exposure');
  assert(pipelineMd.includes('setOutput'), 'pipeline.md must cover HDR display output');
  const renderMd = res.files.get('render.md');
  assert(renderMd.includes('CompressionSupport'), 'render.md must cover compressed textures');
  const animMd = res.files.get('animation.md');
  assert(animMd.includes('engine::animation::Graph'), 'animation.md must cover animation graph');
  assert(animMd.includes('attachment('), 'animation.md must cover joint attachment()');
});

test('negative control: renaming a public function or adding a new declaration fails staleness until regenerated', (t) => {
  // 1. Rename an existing public method without regenerating -> checkDigest MUST fail.
  const scratch1 = temporary(t);
  copyHeadersAndDigest(scratch1);
  assert.equal(checkDigest(scratch1).ok, true, 'unchanged scratch copy must pass first');

  const pipePath1 = join(scratch1, 'engine/device/pipeline.hpp');
  const orig = readFileSync(pipePath1, 'utf8');
  assert(orig.includes('void setSunCascades(unsigned cascades, float distance);'));
  writeFileSync(pipePath1, orig.replace('void setSunCascades(unsigned cascades, float distance);', 'void setSunCascadesRenamed(unsigned cascades, float distance);'));

  const stale1 = checkDigest(scratch1);
  assert.equal(stale1.ok, false, 'renaming a public function must fail staleness check');
  assert(stale1.diffs.some((d) => d.includes('pipeline.md')), `expected pipeline.md stale, got ${stale1.diffs}`);

  // Regenerating picks up the new name and passes again.
  writeDigest(scratch1);
  assert.equal(checkDigest(scratch1).ok, true);
  assert(readFileSync(join(scratch1, 'docs/api/pipeline.md'), 'utf8').includes('setSunCascadesRenamed'));

  // 2. Adding a brand-new public declaration (simulating a future merged feature like AO/fog)
  //    changes the digest automatically and fails staleness until regenerated.
  const scratch2 = temporary(t);
  copyHeadersAndDigest(scratch2);
  const pipePath2 = join(scratch2, 'engine/device/pipeline.hpp');
  const orig2 = readFileSync(pipePath2, 'utf8');
  writeFileSync(
    pipePath2,
    orig2.replace(
      'void setSunCascades(unsigned cascades, float distance);',
      'void setSunCascades(unsigned cascades, float distance);\n    // Future branch feature test.\n    void setAmbientOcclusion(float strength);'
    ),
  );
  const stale2 = checkDigest(scratch2);
  assert.equal(stale2.ok, false, 'adding a new public method must fail staleness check');
  assert(stale2.files.get('pipeline.md').includes('void setAmbientOcclusion(float strength)'), 'digest must auto-discover added declaration');
  writeDigest(scratch2);
  assert.equal(checkDigest(scratch2).ok, true);
});

test('30 seeded public symbols across modules appear in docs/api/ with their exact header signatures', () => {
  const { files, modules } = renderDigest(root);
  const { signatures } = collectSymbols(modules);
  // Filter to non-empty function/method/enum/field signatures across all modules.
  const candidates = signatures.filter((s) => (s.kind === 'func' || s.kind === 'enum' || s.kind === 'var') && s.signature.length >= 8);
  assert(candidates.length >= 60, `expected >= 60 candidates, got ${candidates.length}`);

  // Fixed-seed LCG PRNG for deterministic reproducible selection across all modules.
  let seed = 0x52415953; // "RAYS"
  const nextRand = () => {
    seed = (Math.imul(1664525, seed) + 1013904223) >>> 0;
    return seed / 0x100000000;
  };

  // Pick at least 2 from each module first, then fill up to 30 across the whole pool.
  const picked = [];
  const used = new Set();
  for (const mod of MODULES) {
    const inMod = candidates.filter((c) => c.module === mod.id);
    assert(inMod.length >= 2, `module ${mod.id} should have >= 2 symbols`);
    for (let k = 0; k < 2; ++k) {
      const idx = Math.floor(nextRand() * inMod.length);
      const item = inMod[(idx + k) % inMod.length];
      const key = `${item.module}:${item.signature}`;
      if (!used.has(key)) {
        used.add(key);
        picked.push(item);
      }
    }
  }
  while (picked.length < 30) {
    const item = candidates[Math.floor(nextRand() * candidates.length)];
    const key = `${item.module}:${item.signature}`;
    if (!used.has(key)) {
      used.add(key);
      picked.push(item);
    }
  }

  assert.equal(picked.length, 30);
  for (const item of picked) {
    const checkedIn = readFileSync(join(root, 'docs/api', `${item.module}.md`), 'utf8');
    // Verify the exact signature from the header appears verbatim inside backticks in the module digest.
    const needle = item.kind === 'enum' ? item.name : `\`${item.signature}\``;
    assert(
      checkedIn.includes(needle),
      `Symbol ${item.qualifiedName} (${needle}) missing from docs/api/${item.module}.md`,
    );
    // Also verify the raw header actually contains the symbol name so digest didn't invent it.
    const rawHeader = readFileSync(join(root, item.file), 'utf8');
    assert(rawHeader.includes(item.name), `Header ${item.file} does not contain ${item.name}`);
  }
});

test('guides and recipes only reference real digest symbols (with negative control)', () => {
  const { modules } = renderDigest(root);
  const symbols = collectSymbols(modules);

  // Negative control: fabricated engine::/host:: symbols MUST be caught!
  const fakeMissing = verifyDocSymbols(
    'Call `engine::stage::Stage::teleportToMoon()` and `engine::gpu::Pipeline::enableMagic()` and `host::World::winGame()`.',
    symbols,
  );
  assert.equal(fakeMissing.length, 3, `expected 3 missing fake symbols, got ${JSON.stringify(fakeMissing)}`);
  assert(fakeMissing.includes('engine::stage::Stage::teleportToMoon'));
  assert(fakeMissing.includes('engine::gpu::Pipeline::enableMagic'));
  assert(fakeMissing.includes('host::World::winGame'));

  // Positive control: docs/agents.md and any docs/recipes/*.md must have zero unknown symbols.
  const filesToCheck = ['docs/agents.md'];
  const recipesDir = join(root, 'docs/recipes');
  if (existsSync(recipesDir)) {
    for (const f of readdirSync(recipesDir).sort()) {
      if (f.endsWith('.md')) filesToCheck.push(join('docs/recipes', f));
    }
  }
  for (const rel of filesToCheck) {
    const text = readFileSync(join(root, rel), 'utf8');
    const bad = verifyDocSymbols(text, symbols);
    assert.deepEqual(bad, [], `${rel} references symbols not in API digest: ${bad.join(', ')}`);
  }
});
