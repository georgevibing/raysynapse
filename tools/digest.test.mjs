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
    // Nested enums in different structs may share a name (LevelLight::Type, LevelCamera::Type): any one must match.
    const enumRe = new RegExp(`enum(?:\\s+(?:class|struct))?\\s+${m[1]}(?:\\s*:[^{]+)?\\{([^}]*)\\}`, 'g');
    return [...normHeader.matchAll(enumRe)].some((hm) => {
      const hVals = hm[1].split(',').map((v) => v.trim().replace(/\s+/g, '')).filter(Boolean);
      return vals.length === hVals.length && vals.every((v, i) => v === hVals[i]);
    });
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
  // Function / method: exact normalised signature must appear before ';', '{', or ':' / ' :' (ctor initializer).
  const normSig = stripCommentsAndNormalise(item.signature);
  return normHeader.includes(normSig + ';') || normHeader.includes(normSig + '{') ||
    normHeader.includes(normSig + ':') || normHeader.includes(normSig + ' :');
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
  const diffuseMd = res.files.get('diffuse-light.md');
  assert(diffuseMd.includes('ProbeTracing') && diffuseMd.includes('hardwareProbes'), 'document probe request and active traversal');
  const pipelineMd = res.files.get('pipeline.md');
  assert(pipelineMd.includes('setSunCascades'), 'pipeline.md must cover sun cascades');
  assert(pipelineMd.includes('ExposureMode'), 'pipeline.md must cover automatic exposure');
  assert(pipelineMd.includes('setOutput'), 'pipeline.md must cover HDR display output');
  const pictures = pipelineMd.split('\n').find((line) => line.includes('static constexpr int shadedNormals'));
  assert.match(pictures, /shadedNormals = 6.*albedoMip = 7.*layers = 8/);
  assert(!pictures.includes('filmic'), 'keep diagnostic picture numbers separate from colour settings');
  assert(pipelineMd.includes('`bool luminanceShoulder = false`'));
  const renderMd = res.files.get('render.md');
  assert(renderMd.includes('CompressionSupport'), 'render.md must cover compressed textures');
  const animMd = res.files.get('animation.md');
  assert(animMd.includes('raysynapse::animation::Graph'), 'animation.md must cover animation graph');
  assert(animMd.includes('attachment('), 'animation.md must cover joint attachment()');
});

test('adjacent overloads share a row without losing signatures, comments or platform tags', (t) => {
  const scratch = temporary(t);
  copyHeadersAndDigest(scratch);
  const header = join(scratch, 'raysynapse/device/output.hpp');
  writeFileSync(header, readFileSync(header, 'utf8') + `
namespace raysynapse::gpu {
struct DigestOverloads {
    // Copies the values in metres; throws std::invalid_argument before changing state.
    void sample(const std::vector<float>& values, unsigned first = 0) const;
#ifndef __EMSCRIPTEN__
    // Waits for the GPU and borrows values until return.
    void sample(unsigned values) const;
#endif
    // Every call below returns false for a stale handle.
    bool sample(float value);
    void other();
    // Seconds since the previous call; zero holds.
    bool sample(double value);
};
}
`);
  const { files, modules } = renderDigest(scratch);
  const page = files.get('pipeline.md');
  const block = page.slice(page.indexOf('### `raysynapse::gpu::DigestOverloads`')).split('\n');
  const first = block.find((line) => line.includes('sample(const std::vector<float>&'));
  assert(first.includes('`void sample(const std::vector<float>& values, unsigned first = 0) const`'));
  assert(first.includes('metres') && first.includes('std::invalid_argument'));
  assert(first.includes('`void sample(unsigned values) const` *(Windows only)*'));
  assert(first.includes('Waits for the GPU') && first.includes('borrows values until return'));
  assert(!first.includes('bool sample(float value)') && !first.includes('bool sample(double value)'));
  assert(block.includes('*Note: Every call below returns false for a stale handle.*'));
  assert(block.includes('- `bool sample(float value)`'));
  assert(block.includes('- `void other()`'));
  assert(block.some((line) => line.startsWith('- `bool sample(double value)`') && line.includes('Seconds')));
  const symbols = collectSymbols(modules).signatures.filter((item) => item.qualifiedName.startsWith('raysynapse::gpu::DigestOverloads::'));
  assert.equal(symbols.length, 5, 'render grouping must not combine extracted declarations');
  for (const item of symbols) assert(signatureMatchesRawHeader(readFileSync(header, 'utf8'), item));
});

test('I1: digest preserves units, throws, limits and lifetimes for five named declarations (with negative controls)', (t) => {
  const readMod = (name) => readFileSync(join(root, 'docs/api', `${name}.md`), 'utf8');

  // 1. lights::Light — units (metres, candela, radians) + zero-range rule + MAX_LIGHTS limit constant
  const lightsMd = readMod('lights');
  assert(lightsMd.includes('MAX_LIGHTS = 4096'), 'lights.md must emit MAX_LIGHTS limit constant');
  const lightLine = lightsMd.split('\n').find((l) => l.includes('### `raysynapse::render::lights::Light`')) ?? '';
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
  const graphLine = animMd.split('\n').find((l) => l.includes('### `raysynapse::animation::Graph`')) ?? '';
  for (const fact of ['std::invalid_argument', 'borrows the rig', 'stable address', 'unique_ptr']) {
    assert(graphLine.includes(fact), `Graph digest missing "${fact}": ${graphLine}`);
  }

  // 5. Animator — allocation contract and graph outlive lifetime
  const animLine = animMd.split('\n').find((l) => l.includes('### `raysynapse::animation::Animator`')) ?? '';
  for (const fact of ['never allocate', 'must outlive the animator', 'same address']) {
    assert(animLine.includes(fact), `Animator digest missing "${fact}": ${animLine}`);
  }

  // 6. Contract-carrying second sentences: Source::memory(shared_ptr) lifetime/immutability and Stage::skinning null case
  const assetsMd = readMod('assets');
  const sharedMemLine = assetsMd.split('\n').find((l) => l.includes('memory(std::shared_ptr<const std::vector<std::byte>>')) ?? '';
  assert(sharedMemLine.includes('must not change while queued'), `Source::memory(shared_ptr) missing contract: ${sharedMemLine}`);
  const skinningLine = stageMd.split('\n').find((l) => l.includes('const render::Skinning* skinning()')) ?? '';
  assert(skinningLine.includes('Null with Skin::cpu'), `Stage::skinning missing null contract: ${skinningLine}`);

  // Negative controls: changing units ("candela"->"lumens", "radians"->"degrees"), limit (4096->8192)
  // or contract second sentences in scratch header copies must fail checkDigest().
  for (const [label, relHeader, modFile, from, to] of [
    ['unit candela->lumens', 'raysynapse/render/lights.hpp', 'lights.md', 'candela', 'lumens'],
    ['unit radians->degrees', 'raysynapse/render/lights.hpp', 'lights.md', 'radians from the emission axis', 'degrees from the emission axis'],
    ['limit MAX_LIGHTS 4096->8192', 'raysynapse/render/lights.hpp', 'lights.md', 'MAX_LIGHTS = 4096', 'MAX_LIGHTS = 8192'],
    ['Source::memory contract', 'raysynapse/assets/stream.hpp', 'assets.md', 'The buffer must not change while queued.', 'The buffer may change while queued.'],
    ['Stage::skinning null contract', 'raysynapse/stage/stage.hpp', 'stage.md', 'Null with Skin::cpu.', 'Non-null with Skin::cpu.'],
  ]) {
    const scratch = temporary(t);
    copyHeadersAndDigest(scratch);
    const p = join(scratch, relHeader);
    const orig = readFileSync(p, 'utf8');
    assert(orig.includes(from), `expected "${from}" in ${relHeader}`);
    writeFileSync(p, orig.replace(from, to));
    const check = checkDigest(scratch);
    assert.equal(check.ok, false, `Negative control (${label}) failed: checkDigest unexpectedly passed!`);
    assert(check.diffs.some((d) => d.includes(modFile)));
  }
});

test('negative control: renaming a public function or adding a new declaration fails staleness until regenerated', (t) => {
  const scratch1 = temporary(t);
  copyHeadersAndDigest(scratch1);
  assert.equal(checkDigest(scratch1).ok, true, 'unchanged scratch copy must pass first');

  const pipePath1 = join(scratch1, 'raysynapse/device/pipeline.hpp');
  const orig = readFileSync(pipePath1, 'utf8');
  assert(orig.includes('void setSunCascades(unsigned cascades, float distance, float reach = 0);'));
  writeFileSync(pipePath1, orig.replace('void setSunCascades(unsigned cascades, float distance, float reach = 0);', 'void setSunCascadesRenamed(unsigned cascades, float distance, float reach = 0);'));

  const stale1 = checkDigest(scratch1);
  assert.equal(stale1.ok, false, 'renaming a public function must fail staleness check');
  assert(stale1.diffs.some((d) => d.includes('pipeline.md')), `expected pipeline.md stale, got ${stale1.diffs}`);

  writeDigest(scratch1);
  assert.equal(checkDigest(scratch1).ok, true);
  assert(readFileSync(join(scratch1, 'docs/api/pipeline.md'), 'utf8').includes('setSunCascadesRenamed'));

  const scratch2 = temporary(t);
  copyHeadersAndDigest(scratch2);
  const pipePath2 = join(scratch2, 'raysynapse/device/pipeline.hpp');
  const orig2 = readFileSync(pipePath2, 'utf8');
  writeFileSync(
    pipePath2,
    orig2.replace(
      'void setSunCascades(unsigned cascades, float distance, float reach = 0);',
      'void setSunCascades(unsigned cascades, float distance, float reach = 0);\n    // Future branch feature test.\n    void setAmbientOcclusion(float strength);',
    ),
  );
  const stale2 = checkDigest(scratch2);
  assert.equal(stale2.ok, false, 'adding a new public method must fail staleness check');
  assert(stale2.files.get('pipeline.md').includes('void setAmbientOcclusion(float strength)'), 'digest must auto-discover added declaration');
  writeDigest(scratch2);
  const regenerated = checkDigest(scratch2);
  assert.deepEqual(regenerated.diffs, [], 'regeneration fixes staleness even when a new API exceeds its page budget');
  const expectedLines = checkDigest(root).stats.moduleLines['pipeline.md'] + 1;
  assert.equal(regenerated.stats.moduleLines['pipeline.md'], expectedLines);
  assert.equal(regenerated.ok, expectedLines <= BUDGETS.moduleMaxLines);
  if (expectedLines > BUDGETS.moduleMaxLines)
    assert(regenerated.stats.violations.some((message) => message.includes('pipeline.md')),
      'adding a method to a full page must still fail the unchanged budget');
});

test('I2 + m-a: ALL extracted digest signatures match raw header declarations verbatim (with dropped-default and ref-to-value negative controls)', () => {
  const { modules } = renderDigest(root);
  const { signatures } = collectSymbols(modules);
  const candidates = signatures.filter((s) => (s.kind === 'func' || s.kind === 'enum' || s.kind === 'var') && s.signature.length >= 4);
  assert(candidates.length >= 200, `Expected >= 200 extracted signatures, got ${candidates.length}`);

  const headerCache = new Map();
  const readHeader = (rel) => {
    if (!headerCache.has(rel)) headerCache.set(rel, readFileSync(join(root, rel), 'utf8'));
    return headerCache.get(rel);
  };
  const checkedInCache = new Map();
  const readDoc = (mod) => {
    if (!checkedInCache.has(mod)) checkedInCache.set(mod, readFileSync(join(root, 'docs/api', `${mod}.md`), 'utf8'));
    return checkedInCache.get(mod);
  };

  for (const item of candidates) {
    const checkedIn = readDoc(item.module);
    assert(checkedIn.includes(item.name), `Symbol ${item.qualifiedName} missing from docs/api/${item.module}.md`);
    // Non-circular check against the raw header text itself (independent of parseHeader):
    const rawHeader = readHeader(item.file);
    assert(
      signatureMatchesRawHeader(rawHeader, item),
      `Digest signature for ${item.qualifiedName} does not match raw header ${item.file}: ${item.signature}`,
    );
  }

  // Negative control 1: dropping a default argument from a parsed signature must be caught.
  const withDefault = candidates.find((p) => p.kind === 'func' && p.signature.includes('='));
  assert(withDefault, 'digest must contain at least one function with a default argument');
  const droppedDefault = { ...withDefault, signature: withDefault.signature.replace(/\s*=\s*[^,)]+/, '') };
  assert.notEqual(droppedDefault.signature, withDefault.signature);
  assert.equal(
    signatureMatchesRawHeader(readHeader(withDefault.file), droppedDefault),
    false,
    `Negative control failed: dropped-default signature "${droppedDefault.signature}" unexpectedly matched ${withDefault.file}`,
  );

  // Negative control 2: mangling const std::filesystem::path& -> std::filesystem::path must be caught.
  const withPathRef = candidates.find((p) => p.kind === 'func' && p.signature.includes('const std::filesystem::path&'));
  assert(withPathRef, 'digest must contain a function taking const std::filesystem::path&');
  const mangledRef = { ...withPathRef, signature: withPathRef.signature.replace('const std::filesystem::path&', 'std::filesystem::path') };
  assert.equal(
    signatureMatchesRawHeader(readHeader(withPathRef.file), mangledRef),
    false,
    `Negative control failed: by-value mangled signature "${mangledRef.signature}" unexpectedly matched ${withPathRef.file}`,
  );
});

test('M2 + m-f: comments are attributed to the right declarations and MAX_BYTES is namespace-qualified', () => {
  const readMod = (name) => readFileSync(join(root, 'docs/api', `${name}.md`), 'utf8');

  // 1. OutputSwitch.seconds must not get the note comment; OutputSwitch.note gets it.
  const hostMd = readMod('host');
  const secLine = hostMd.split('\n').find((l) => l.includes('`float seconds = 0`')) ?? '';
  const noteLine = hostMd.split('\n').find((l) => l.includes('`float note = 0`')) ?? '';
  assert(!secLine.includes('note:'), `OutputSwitch.seconds got note comment: ${secLine}`);
  assert(noteLine.includes('remaining seconds'), `OutputSwitch.note missing comment: ${noteLine}`);

  // 2. Stage::remove must not carry the "Every call below" section banner as its own comment.
  const stageMd = readMod('stage');
  const removeLine = stageMd.split('\n').find((l) => l.includes('`bool remove(Object object)`')) ?? '';
  assert(!removeLine.includes('Every call below'), `Stage::remove got section banner: ${removeLine}`);
  assert(stageMd.includes('*Note: Every call below returns false'), 'Stage section note should still be preserved');

  // 3. Effects heading must not carry the directional shadow-bounds comment; Effects::extent carries it.
  const pipeMd = readMod('pipeline');
  const effectsHeading = pipeMd.split('\n').find((l) => l.startsWith('### `raysynapse::gpu::Effects`')) ?? '';
  const extentLine = pipeMd.split('\n').find((l) => l.includes('`float extent = 6`')) ?? '';
  assert(!effectsHeading.includes('2*extent/resolution'), `Effects heading got extent comment: ${effectsHeading}`);
  assert(extentLine.includes('2*extent/resolution'), `Effects::extent missing texel formula: ${extentLine}`);

  // 4. Format comment must not start mid-sentence ("cross-platform texture support.").
  const renderMd = readMod('render');
  const formatLine = renderMd.split('\n').find((l) => l.includes('enum class raysynapse::render::Format')) ?? '';
  assert(!formatLine.includes('— cross-platform'), `Format comment starts mid-sentence: ${formatLine}`);
  assert(formatLine.includes('Values 5..10'), `Format comment missing block-format note: ${formatLine}`);

  // 5. lights::Stats.lights must not carry the "references and maxOverlap" comment; references carries it.
  const lightsMd = readMod('lights');
  const statsIdx = lightsMd.indexOf('### `raysynapse::render::lights::Stats`');
  const statsBlock = lightsMd.slice(statsIdx, lightsMd.indexOf('\n\n', statsIdx));
  const statsLightsLine = statsBlock.split('\n').find((l) => l.includes('`uint32_t lights{}`')) ?? '';
  const statsRefsLine = statsBlock.split('\n').find((l) => l.includes('`uint32_t references{}`')) ?? '';
  assert(!statsLightsLine.includes('references and maxOverlap'), `lights::Stats.lights got references comment: ${statsLightsLine}`);
  assert(statsRefsLine.includes('references and maxOverlap'), `lights::Stats.references missing comment: ${statsRefsLine}`);

  // Both MAX_BYTES constants carry their owning namespace.
  assert(lightsMd.includes('raysynapse::render::lights::MAX_BYTES = 4 * 1024 * 1024'), 'lights::MAX_BYTES must be qualified');
  assert(lightsMd.includes('raysynapse::render::shadows::MAX_BYTES = 262144'), 'shadows::MAX_BYTES must be qualified');
});

test('guides and recipes only reference real digest symbols (with negative control)', () => {
  const { modules } = renderDigest(root);
  const symbols = collectSymbols(modules);

  const fakeMissing = verifyDocSymbols(
    'Call `raysynapse::stage::Stage::teleportToMoon()` and `raysynapse::gpu::Pipeline::enableMagic()` and `host::World::winGame()`.',
    symbols,
  );
  assert.equal(fakeMissing.length, 3, `expected 3 missing fake symbols, got ${JSON.stringify(fakeMissing)}`);
  assert(fakeMissing.includes('raysynapse::stage::Stage::teleportToMoon'));
  assert(fakeMissing.includes('raysynapse::gpu::Pipeline::enableMagic'));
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
