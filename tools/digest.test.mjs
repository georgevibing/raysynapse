import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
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

// Independent raw-header normaliser (shares no parser code with tools/digest.mjs) for I2.
function stripCommentsAndNormalise(raw) {
  let out = '';
  let inStr = false;
  let inChar = false;
  let esc = false;
  for (let i = 0; i < raw.length; ++i) {
    const c = raw[i];
    if (esc) { out += c; esc = false; continue; }
    if (c === '\\' && (inStr || inChar)) { out += c; esc = true; continue; }
    if (!inChar && c === '"') { inStr = !inStr; out += c; continue; }
    if (!inStr && c === "'" && !(i > 0 && i + 1 < raw.length && /[0-9a-fA-F]/.test(raw[i - 1]) && /[0-9a-fA-F]/.test(raw[i + 1]))) {
      inChar = !inChar; out += c; continue;
    }
    if (!inStr && !inChar && c === '/' && raw[i + 1] === '/') {
      while (i < raw.length && raw[i] !== '\n') ++i;
      out += ' ';
      continue;
    }
    out += c;
  }
  return out
    .replace(/\[\[[^\]]*\]\]/g, ' ')
    .replace(/\r?\n/g, ' ')
    .replace(/\s+/g, ' ')
    .replace(/\s*([(),;{}])\s*/g, '$1')
    .replace(/\s*=\s*/g, '=');
}

// Independently verify a digest signature appears verbatim (including parameter types, qualifiers
// and default arguments) in the raw C++ header text.
function signatureMatchesRawHeader(rawHeader, item) {
  const normHeader = stripCommentsAndNormalise(rawHeader);
  if (item.kind === 'enum') {
    const m = /^enum(?:\s+(?:class|struct))?\s+([A-Za-z_]\w*)(?:\s*:\s*([^{]+))?\s*\{([^}]+)\}/.exec(item.signature);
    if (!m) return false;
    const vals = m[3].split(',').map((v) => v.trim().replace(/\s+/g, '')).filter(Boolean);
    const enumRe = new RegExp(`enum(?:\\s+(?:class|struct))?\\s+${m[1]}(?:\\s*:[^{]+)?\\{([^}]*)\\}`);
    const hm = enumRe.exec(normHeader);
    if (!hm) return false;
    const hVals = hm[1].split(',').map((v) => v.trim().replace(/\s+/g, '')).filter(Boolean);
    return vals.length === hVals.length && vals.every((v, i) => v === hVals[i]);
  }
  if (item.kind === 'var') {
    // Handle multi-declarator fields (e.g. "float minimum = -6, maximum = 18;" where digest splits to "float maximum = 18").
    const normSig = stripCommentsAndNormalise(item.signature);
    if (normHeader.includes(normSig + ';') || normHeader.includes(normSig + ',')) return true;
    // Second+ declarator of a multi-declarator line: strip leading type and match ",<name>=<init>" or ",<name>{...}"
    const tailMatch = /[A-Za-z_]\w*(?:\[[^\]]*\])?(?:=.*|\{.*\})?$/.exec(normSig);
    if (!tailMatch) return false;
    const tail = tailMatch[0];
    return normHeader.includes(',' + tail + ';') || normHeader.includes(',' + tail + ',');
  }
  // Function / method: exact normalised signature must appear before ';', '{', or ':' (ctor initializer).
  const normSig = stripCommentsAndNormalise(item.signature);
  return normHeader.includes(normSig + ';') || normHeader.includes(normSig + '{') || normHeader.includes(normSig + ':');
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

test('I1: digest preserves units, throws, limits and lifetimes for five named declarations (with negative controls)', (t) => {
  const readMod = (name) => readFileSync(join(root, 'docs/api', `${name}.md`), 'utf8');

  // 1. lights::Light — units (metres, candela, radians) + zero-range rule + MAX_LIGHTS limit constant
  const lightsMd = readMod('lights');
  assert(lightsMd.includes('MAX_LIGHTS = 4096'), 'lights.md must emit MAX_LIGHTS limit constant');
  const lightLine = lightsMd.split('\n').find((l) => l.includes('### `engine::render::lights::Light`')) ?? '';
  for (const fact of ['metres', 'candela', 'zero range', 'radians']) {
    assert(lightLine.includes(fact), `lights::Light digest missing "${fact}": ${lightLine}`);
  }

  // 2. Stage::retexture — colour-space unit, throw types and lifetime
  const stageMd = readMod('stage');
  const retexLine = stageMd.split('\n').find((l) => l.includes('bool retexture(')) ?? '';
  for (const fact of ['sRGB', 'std::invalid_argument', 'Full', 'unloaded']) {
    assert(retexLine.includes(fact), `Stage::retexture digest missing "${fact}": ${retexLine}`);
  }

  // 3. Pipeline::edit — between-frames rule and all three throw conditions
  const pipeMd = readMod('pipeline');
  const editLine = pipeMd.split('\n').find((l) => l.includes('SceneStorage edit(')) ?? '';
  for (const fact of ['between frames', 'std::invalid_argument', 'std::length_error', 'std::runtime_error']) {
    assert(editLine.includes(fact), `Pipeline::edit digest missing "${fact}": ${editLine}`);
  }

  // 4. Graph — throw condition and rig/graph borrow lifetime
  const animMd = readMod('animation');
  const graphLine = animMd.split('\n').find((l) => l.includes('### `engine::animation::Graph`')) ?? '';
  for (const fact of ['std::invalid_argument', 'borrows the rig', 'stable address', 'unique_ptr']) {
    assert(graphLine.includes(fact), `Graph digest missing "${fact}": ${graphLine}`);
  }

  // 5. Animator — allocation contract and graph outlive lifetime
  const animLine = animMd.split('\n').find((l) => l.includes('### `engine::animation::Animator`')) ?? '';
  for (const fact of ['never allocate', 'must outlive the animator', 'same address']) {
    assert(animLine.includes(fact), `Animator digest missing "${fact}": ${animLine}`);
  }

  // Negative controls: changing units ("candela"->"lumens", "radians"->"degrees") or limit (4096->8192)
  // in scratch header copies MUST fail checkDigest()!
  for (const [label, from, to] of [
    ['unit candela->lumens', 'candela', 'lumens'],
    ['unit radians->degrees', 'radians from the emission axis', 'degrees from the emission axis'],
    ['limit MAX_LIGHTS 4096->8192', 'MAX_LIGHTS = 4096', 'MAX_LIGHTS = 8192'],
  ]) {
    const scratch = temporary(t);
    copyHeadersAndDigest(scratch);
    const p = join(scratch, 'engine/render/lights.hpp');
    const orig = readFileSync(p, 'utf8');
    assert(orig.includes(from), `expected "${from}" in lights.hpp`);
    writeFileSync(p, orig.replace(from, to));
    const check = checkDigest(scratch);
    assert.equal(check.ok, false, `Negative control (${label}) failed: checkDigest unexpectedly passed!`);
    assert(check.diffs.some((d) => d.includes('lights.md')));
  }
});

test('negative control: renaming a public function or adding a new declaration fails staleness until regenerated', (t) => {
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

  writeDigest(scratch1);
  assert.equal(checkDigest(scratch1).ok, true);
  assert(readFileSync(join(scratch1, 'docs/api/pipeline.md'), 'utf8').includes('setSunCascadesRenamed'));

  const scratch2 = temporary(t);
  copyHeadersAndDigest(scratch2);
  const pipePath2 = join(scratch2, 'engine/device/pipeline.hpp');
  const orig2 = readFileSync(pipePath2, 'utf8');
  writeFileSync(
    pipePath2,
    orig2.replace(
      'void setSunCascades(unsigned cascades, float distance);',
      'void setSunCascades(unsigned cascades, float distance);\n    // Future branch feature test.\n    void setAmbientOcclusion(float strength);',
    ),
  );
  const stale2 = checkDigest(scratch2);
  assert.equal(stale2.ok, false, 'adding a new public method must fail staleness check');
  assert(stale2.files.get('pipeline.md').includes('void setAmbientOcclusion(float strength)'), 'digest must auto-discover added declaration');
  writeDigest(scratch2);
  assert.equal(checkDigest(scratch2).ok, true);
});

test('I2: 30 seeded symbols match raw header declarations verbatim (including defaults), with dropped-default negative control', () => {
  const { modules } = renderDigest(root);
  const { signatures } = collectSymbols(modules);
  const candidates = signatures.filter((s) => (s.kind === 'func' || s.kind === 'enum' || s.kind === 'var') && s.signature.length >= 8);
  assert(candidates.length >= 60);

  let seed = 0x52415953;
  const nextRand = () => {
    seed = (Math.imul(1664525, seed) + 1013904223) >>> 0;
    return seed / 0x100000000;
  };

  const picked = [];
  const used = new Set();
  for (const mod of MODULES) {
    const inMod = candidates.filter((c) => c.module === mod.id);
    assert(inMod.length >= 2, `module ${mod.id} should have >= 2 symbols`);
    for (let k = 0; k < 2; ++k) {
      const idx = Math.floor(nextRand() * inMod.length);
      const item = inMod[(idx + k) % inMod.length];
      const key = `${item.module}:${item.signature}`;
      if (!used.has(key)) { used.add(key); picked.push(item); }
    }
  }
  // Ensure at least 4 functions with default arguments are also checked.
  for (const withDefault of candidates.filter((c) => c.kind === 'func' && c.signature.includes('='))) {
    if (picked.length >= 24) break;
    const key = `${withDefault.module}:${withDefault.signature}`;
    if (!used.has(key)) { used.add(key); picked.push(withDefault); }
  }
  while (picked.length < 30) {
    const item = candidates[Math.floor(nextRand() * candidates.length)];
    const key = `${item.module}:${item.signature}`;
    if (!used.has(key)) { used.add(key); picked.push(item); }
  }

  assert.equal(picked.length, 30);
  for (const item of picked) {
    const checkedIn = readFileSync(join(root, 'docs/api', `${item.module}.md`), 'utf8');
    const needle = item.kind === 'enum' ? item.name : `\`${item.signature}\``;
    assert(checkedIn.includes(needle), `Symbol ${item.qualifiedName} (${needle}) missing from docs/api/${item.module}.md`);
    // Non-circular check against the raw header text itself (independent of parseHeader):
    const rawHeader = readFileSync(join(root, item.file), 'utf8');
    assert(
      signatureMatchesRawHeader(rawHeader, item),
      `Digest signature for ${item.qualifiedName} does not match raw header ${item.file}: ${item.signature}`,
    );
  }

  // Negative control (I2): dropping a default argument from a parsed signature MUST be caught!
  const withDefault = picked.find((p) => p.kind === 'func' && p.signature.includes('='));
  assert(withDefault, 'picked set must contain at least one function with a default argument');
  const rawHeader = readFileSync(join(root, withDefault.file), 'utf8');
  const droppedDefault = { ...withDefault, signature: withDefault.signature.replace(/\s*=\s*[^,)]+/, '') };
  assert.notEqual(droppedDefault.signature, withDefault.signature);
  assert.equal(
    signatureMatchesRawHeader(rawHeader, droppedDefault),
    false,
    `Negative control failed: dropped-default signature "${droppedDefault.signature}" unexpectedly matched ${withDefault.file}`,
  );
});

test('guides and recipes only reference real digest symbols (with negative control)', () => {
  const { modules } = renderDigest(root);
  const symbols = collectSymbols(modules);

  const fakeMissing = verifyDocSymbols(
    'Call `engine::stage::Stage::teleportToMoon()` and `engine::gpu::Pipeline::enableMagic()` and `host::World::winGame()`.',
    symbols,
  );
  assert.equal(fakeMissing.length, 3, `expected 3 missing fake symbols, got ${JSON.stringify(fakeMissing)}`);
  assert(fakeMissing.includes('engine::stage::Stage::teleportToMoon'));
  assert(fakeMissing.includes('engine::gpu::Pipeline::enableMagic'));
  assert(fakeMissing.includes('host::World::winGame'));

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

test('M11: tools/digest.mjs --help prints usage without modifying files and rejects unknown flags', () => {
  const help = spawnSync(process.execPath, [join(root, 'tools/digest.mjs'), '--help'], { encoding: 'utf8' });
  assert.equal(help.status, 0, help.stderr);
  assert(help.stdout.includes('Usage: node tools/digest.mjs'));
  const bad = spawnSync(process.execPath, [join(root, 'tools/digest.mjs'), '--unknown-flag'], { encoding: 'utf8' });
  assert.equal(bad.status, 1);
  assert(bad.stderr.includes('Unknown option'));
});
