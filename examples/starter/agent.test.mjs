// SPDX-License-Identifier: MIT
// Agent tooling tests: JSON output schemas, exit codes, compare, input scripts,
// game.schema.json vs validator agreement, error code registry, AGENTS.md upgrade and dist cleanliness.
import assert from 'node:assert/strict';
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { test } from 'node:test';
import { inflateRawSync } from 'node:zlib';
import { comparePngFiles, decodePng, encodePng } from './compare.mjs';
import { createProject } from './create.mjs';
import { CODES, parseBuildProblems, renderErrorsDoc } from './errors.mjs';
import { buildGameSchema } from './game-schema.mjs';
import { readGame } from './import.mjs';
import { packageWeb, packageWindows } from './package.mjs';
import { parse } from './run.mjs';
import { validateSchema } from './schema-validate.mjs';
import { KEY_NAMES, compileScript, loadScript } from './script.mjs';

const here = import.meta.dirname;
const root = resolve(here, '../..');
const template = join(here, 'template');
const cliSchema = JSON.parse(readFileSync(join(here, 'cli-output.schema.json'), 'utf8'));
const gameSchema = JSON.parse(readFileSync(join(template, 'game.schema.json'), 'utf8'));

const temporary = (t) => {
  const folder = mkdtempSync(join(tmpdir(), 'agent-test-'));
  t.after(() => rmSync(folder, { recursive: true, force: true, maxRetries: 5 }));
  return folder;
};

const assertCliSchema = (doc, label = '') => {
  const errors = validateSchema(doc, cliSchema);
  assert.deepEqual(errors, [], `${label} failed CLI schema:\n${errors.join('\n')}\n${JSON.stringify(doc, null, 2)}`);
};

function solidPng(width, height, rgba) {
  const buf = new Uint8Array(width * height * 4);
  for (let i = 0; i < width * height; ++i) buf.set(rgba, i * 4);
  return buf;
}

test('compare handles identical, one-pixel, shifted, different-size and invalid PNGs', (t) => {
  const dir = temporary(t);
  const w = 32, h = 24;
  const base = solidPng(w, h, [40, 80, 120, 255]);
  // Put a 4x4 white square at (8, 6).
  for (let y = 6; y < 10; ++y)
    for (let x = 8; x < 12; ++x)
      base.set([255, 255, 255, 255], (y * w + x) * 4);

  const fBase = join(dir, 'base.png');
  const fCopy = join(dir, 'copy.png');
  const fOne = join(dir, 'one.png');
  const fShift = join(dir, 'shift.png');
  const fSmall = join(dir, 'small.png');
  const fCorrupt = join(dir, 'corrupt.png');

  writeFileSync(fBase, encodePng(w, h, base));
  writeFileSync(fCopy, encodePng(w, h, base));

  const one = new Uint8Array(base);
  one.set([240, 80, 120, 255], (2 * w + 3) * 4); // Single pixel at (3, 2), dr=200.
  writeFileSync(fOne, encodePng(w, h, one));

  const shifted = solidPng(w, h, [40, 80, 120, 255]);
  for (let y = 6; y < 10; ++y)
    for (let x = 10; x < 14; ++x) // Shifted +2 in X.
      shifted.set([255, 255, 255, 255], (y * w + x) * 4);
  writeFileSync(fShift, encodePng(w, h, shifted));

  writeFileSync(fSmall, encodePng(16, 16, solidPng(16, 16, [0, 0, 0, 255])));
  writeFileSync(fCorrupt, 'not a png');

  // Identical
  const same = comparePngFiles(fBase, fCopy);
  assertCliSchema(same, 'compare identical');
  assert.equal(same.ok, true);
  assert.equal(same.differingPixels, 0);
  assert.equal(same.percent, 0);
  assert.equal(same.meanDiff, 0);
  assert.equal(same.maxDiff, 0);
  assert.equal(same.bbox, null);

  // One pixel changed: 1 / 768 = 0.1302% (<= 0.5 default)
  const diffOnePath = join(dir, 'diff-one.png');
  const rOne = comparePngFiles(fBase, fOne, { out: diffOnePath });
  assertCliSchema(rOne, 'compare one pixel');
  assert.equal(rOne.ok, true);
  assert.equal(rOne.differingPixels, 1);
  assert.equal(rOne.maxDiff, 200);
  assert.deepEqual(rOne.bbox, { x: 3, y: 2, width: 1, height: 1 });
  assert.equal(rOne.diffImage, resolve(diffOnePath));
  assert(existsSync(diffOnePath));
  const decodedDiff = decodePng(readFileSync(diffOnePath));
  assert.deepEqual([decodedDiff.width, decodedDiff.height], [w, h]);

  // Same one-pixel diff fails when --max-percent 0.1
  const rOneStrict = comparePngFiles(fBase, fOne, { maxPercent: 0.1 });
  assertCliSchema(rOneStrict, 'compare strict');
  assert.equal(rOneStrict.ok, false);
  assert.equal(rOneStrict.problems[0].code, 'RS-COMPARE-DIFF');

  // Shifted: 16 pixels differ (two 2x4 strips at x=8..9 and x=12..13, y=6..9 -> bbox x=8, y=6, w=6, h=4)
  const rShift = comparePngFiles(fBase, fShift);
  assertCliSchema(rShift, 'compare shifted');
  assert.equal(rShift.ok, false);
  assert.equal(rShift.differingPixels, 16);
  assert.deepEqual(rShift.bbox, { x: 8, y: 6, width: 6, height: 4 });
  assert.equal(rShift.problems[0].code, 'RS-COMPARE-DIFF');

  // Different size
  const rSize = comparePngFiles(fBase, fSmall);
  assertCliSchema(rSize, 'compare size mismatch');
  assert.equal(rSize.ok, false);
  assert.equal(rSize.problems[0].code, 'RS-COMPARE-SIZE');

  // Corrupt and missing
  const rCorrupt = comparePngFiles(fBase, fCorrupt);
  assertCliSchema(rCorrupt, 'compare corrupt');
  assert.equal(rCorrupt.ok, false);
  assert.equal(rCorrupt.problems[0].code, 'RS-COMPARE-READ');

  const rMissing = comparePngFiles(join(dir, 'absent.png'), fBase);
  assertCliSchema(rMissing, 'compare missing');
  assert.equal(rMissing.ok, false);
  assert.equal(rMissing.problems[0].code, 'RS-COMPARE-READ');
});

test('input script parser matches host::Key order and rejects every invalid form with a stable code', (t) => {
  // Exact match with enum class Key in host/game.hpp
  const hpp = readFileSync(join(template, 'host/game.hpp'), 'utf8');
  const match = /enum class Key : unsigned \{([^}]+)\}/.exec(hpp);
  assert(match, 'Key enum found in game.hpp');
  const hppKeys = match[1].split(',').map((s) => s.trim()).filter(Boolean);
  assert.deepEqual(KEY_NAMES, hppKeys);

  // Valid object script with all step kinds
  const full = compileScript({
    fps: 60,
    size: [640, 360],
    quality: 'medium',
    steps: [
      { shot: 'start' },
      { hold: ['w', 'shift'], seconds: 0.5 },
      { press: 'space' },
      { stick: [0.8, 0.9], frames: 10 },
      { look: [0.2, -0.1], frames: 2 },
      { pointer: [0.1, 0.0] },
      { wait: 0.25 },
      { shot: 'end' },
    ],
  });
  assert.equal(full.fps, 60);
  assert.equal(full.width, 640);
  assert.equal(full.height, 360);
  assert.equal(full.quality, 'medium');
  assert.deepEqual(full.shotNames, ['start', 'end']);
  // 1 (first shot) + 30 (hold) + 1 (press) + 10 (stick) + 2 (look) + 1 (pointer) + 15 (wait) = 60 frames
  assert.equal(full.frames.length, 60);
  assert.deepEqual(full.frames[0].shots, ['start']);
  assert.deepEqual(full.frames[59].shots, ['end']);
  assert.equal(full.frames[1].edges, (1 << 0) | (1 << 12)); // w + shift edge on first frame of hold
  assert.equal(full.frames[2].edges, 0);
  assert.equal(full.frames[2].held, (1 << 0) | (1 << 12));
  assert.equal(full.frames[31].edges, 1 << 10); // space
  assert.match(full.scheduleText, /^script 1 60 640 360\n/);

  // Valid inline and file loading
  const dir = temporary(t);
  const scriptFile = join(dir, 'walk.json');
  writeFileSync(scriptFile, JSON.stringify([{ hold: 'w', seconds: 2 }, { shot: 'walked' }]));
  assert.equal(compileScript(loadScript(scriptFile).data).frames.length, 120);
  assert.equal(compileScript(loadScript('[{"press":"digit2"},{"shot":"toon"}]').data).frames.length, 1);

  // Invalid read cases -> RS-SHOT-SCRIPT-READ
  for (const bad of ['', '   ', join(dir, 'missing.json'), '{bad json']) {
    assert.throws(() => loadScript(bad, dir), (err) => err.code === 'RS-SHOT-SCRIPT-READ', JSON.stringify(bad));
  }

  // Invalid script forms -> RS-SHOT-SCRIPT-INVALID
  const badScripts = [
    null,
    42,
    [],
    { steps: [] },
    { unknownKey: 1, steps: [{ wait: 1 }] },
    { fps: 0, steps: [{ wait: 1 }] },
    { fps: 500, steps: [{ wait: 1 }] },
    { size: [8, 720], steps: [{ wait: 1 }] },
    { quality: 'ultra', steps: [{ wait: 1 }] },
    ['not-an-object'],
    [{}],
    [{ hold: 'w', press: 'space', seconds: 1 }],
    [{ hold: 'w', seconds: 1, extra: true }],
    [{ hold: 'W', seconds: 1 }], // case-sensitive
    [{ hold: 'jump', seconds: 1 }],
    [{ hold: [], seconds: 1 }],
    [{ hold: 'w' }], // missing duration
    [{ hold: 'w', seconds: -1 }],
    [{ hold: 'w', seconds: 1, frames: 60 }],
    [{ hold: 'w', frames: 0 }],
    [{ press: 'unknown' }],
    [{ wait: 0 }],
    [{ wait: -0.5 }],
    [{ wait: 1, frames: 10 }],
    [{ stick: [2, 0], seconds: 1 }],
    [{ stick: [0], seconds: 1 }],
    [{ look: [NaN, 0] }],
    [{ pointer: [1, 2, 3] }],
    [{ shot: '../escape' }],
    [{ shot: '' }],
    [{ shot: 'dup' }, { wait: 0.1 }, { shot: 'dup' }],
  ];
  for (const bad of badScripts) {
    assert.throws(() => compileScript(bad), (err) => err.code === 'RS-SHOT-SCRIPT-INVALID', JSON.stringify(bad));
  }
});

test('game.schema.json matches buildGameSchema() and agrees with readGame() on 50+ generated documents', (t) => {
  assert.deepEqual(gameSchema, buildGameSchema(), 'template/game.schema.json drifted from buildGameSchema()');
  const templateGame = JSON.parse(readFileSync(join(template, 'game.json'), 'utf8'));
  assert.equal(templateGame.$schema, './game.schema.json');
  assert.deepEqual(validateSchema(templateGame, gameSchema), []);

  const dir = temporary(t);
  const checkBoth = (doc, expectedValid, label) => {
    const schemaErrors = validateSchema(doc, gameSchema);
    const schemaOk = schemaErrors.length === 0;
    writeFileSync(join(dir, 'game.json'), JSON.stringify(doc));
    let validatorOk = true;
    try {
      readGame(dir);
    } catch {
      validatorOk = false;
    }
    assert.equal(schemaOk, expectedValid, `Schema disagreed on "${label}": ${schemaErrors.join('; ')}`);
    assert.equal(validatorOk, expectedValid, `Validator disagreed on "${label}"`);
    assert.equal(schemaOk, validatorOk, `Schema vs validator mismatch on "${label}"`);
  };

  // 22 valid generated documents
  const validDocs = [
    ['minimal player only', { player: { model: 'robot.glb' } }],
    ['with $schema', { $schema: './game.schema.json', player: { model: 'robot.glb' } }],
    ['uppercase GLB extension', { player: { model: 'Hero.GLB', size: 2.2 } }],
    ['empty actions', { player: { model: 'a.glb', actions: {} } }],
    ['multiple actions with dash/underscore', { player: { model: 'a.glb', actions: { idle_1: 'Idle', 'run-fast': 'Run' } } }],
    ['min size', { player: { model: 'a.glb', size: 0.01 } }],
    ['max size', { player: { model: 'a.glb', size: 1000 } }],
    ['custom sky black', { player: { model: 'a.glb' }, scene: { sky: [0, 0, 0] } }],
    ['custom sky white', { player: { model: 'a.glb' }, scene: { sky: [1, 1, 1] } }],
    ['sun straight up', { player: { model: 'a.glb' }, scene: { sun: { toward: [0, 1, 0], light: [0, 0, 0] } } }],
    ['sun bright', { player: { model: 'a.glb' }, scene: { sun: { toward: [-1, 0.5, -2], light: [1000, 500, 250] } } }],
    ['empty objects', { player: { model: 'a.glb' }, scene: { objects: [] } }],
    ['placed object defaults', { player: { model: 'a.glb' }, scene: { objects: [{ model: 'crate.glb' }] } }],
    ['placed object full', { player: { model: 'a.glb' }, scene: { objects: [{ model: 'crate.glb', at: [-10000, 0, 10000], turn: -36000, size: 5 }] } }],
    ['multiple placed objects', { player: { model: 'a.glb' }, scene: { objects: [{ model: 'a.glb', at: [1, 2, 3], turn: 45 }, { model: 'b.glb', turn: 36000 }] } }],
    ['material rgb colour', { player: { model: 'a.glb' }, materials: { 'a.glb': { Shell: { colour: [0.1, 0.2, 0.3] } } } }],
    ['material rgba colour', { player: { model: 'a.glb' }, materials: { 'a.glb': { Shell: { colour: [0.1, 0.2, 0.3, 0.8] } } } }],
    ['material all fields', { player: { model: 'a.glb' }, materials: { 'a.glb': { Shell: { colour: [1, 1, 1], roughness: 0, metallic: 1, glow: [0, 10, 65504] } } } }],
    ['empty materials', { player: { model: 'a.glb' }, materials: {} }],
    ['text minimal', { player: { model: 'a.glb' }, text: [{ words: 'Hi', at: [0, 0] }] }],
    ['text wide and narrow', { player: { model: 'a.glb' }, text: [{ words: 'Wide', at: [10, 20], size: 4, when: 'wide' }, { words: 'Narrow', at: [10000, 10000], size: 400, when: 'narrow' }] }],
    ['full template document', templateGame],
  ];

  // 32 invalid generated documents
  const invalidDocs = [
    ['empty object', {}],
    ['array root', []],
    ['unknown top key', { player: { model: 'a.glb' }, extra: 1 }],
    ['non-string $schema', { $schema: 123, player: { model: 'a.glb' } }],
    ['missing player.model', { player: {} }],
    ['player.model with slash', { player: { model: 'models/robot.glb' } }],
    ['player.model wrong ext', { player: { model: 'robot.gltf' } }],
    ['player unknown key', { player: { model: 'a.glb', speed: 4 } }],
    ['player actions array', { player: { model: 'a.glb', actions: ['Walk'] } }],
    ['player action invalid name', { player: { model: 'a.glb', actions: { 'bad name': 'Walk' } } }],
    ['player action empty clip', { player: { model: 'a.glb', actions: { walk: '' } } }],
    ['player action non-string clip', { player: { model: 'a.glb', actions: { walk: 2 } } }],
    ['player size too small', { player: { model: 'a.glb', size: 0 } }],
    ['player size too large', { player: { model: 'a.glb', size: 1001 } }],
    ['scene unknown key', { player: { model: 'a.glb' }, scene: { fog: 1 } }],
    ['sky wrong length', { player: { model: 'a.glb' }, scene: { sky: [0.2, 0.3] } }],
    ['sky out of range', { player: { model: 'a.glb' }, scene: { sky: [0.2, 1.5, 0.3] } }],
    ['sun unknown key', { player: { model: 'a.glb' }, scene: { sun: { color: [1, 1, 1] } } }],
    ['sun toward y <= 0', { player: { model: 'a.glb' }, scene: { sun: { toward: [0, 0, 1] } } }],
    ['sun toward negative y', { player: { model: 'a.glb' }, scene: { sun: { toward: [1, -0.5, 0] } } }],
    ['sun light negative', { player: { model: 'a.glb' }, scene: { sun: { light: [-1, 1, 1] } } }],
    ['sun light > 1000', { player: { model: 'a.glb' }, scene: { sun: { light: [1001, 1, 1] } } }],
    ['object unknown key', { player: { model: 'a.glb' }, scene: { objects: [{ model: 'b.glb', pos: [0, 0, 0] }] } }],
    ['object at out of range', { player: { model: 'a.glb' }, scene: { objects: [{ model: 'b.glb', at: [20000, 0, 0] }] } }],
    ['object turn out of range', { player: { model: 'a.glb' }, scene: { objects: [{ model: 'b.glb', turn: 40000 }] } }],
    ['materials bad model key', { player: { model: 'a.glb' }, materials: { robot: {} } }],
    ['material bad key spelling', { player: { model: 'a.glb' }, materials: { 'a.glb': { Shell: { color: [1, 0, 0] } } } }],
    ['material roughness > 1', { player: { model: 'a.glb' }, materials: { 'a.glb': { Shell: { roughness: 1.1 } } } }],
    ['material metallic < 0', { player: { model: 'a.glb' }, materials: { 'a.glb': { Shell: { metallic: -0.1 } } } }],
    ['material glow > 65504', { player: { model: 'a.glb' }, materials: { 'a.glb': { Shell: { glow: [70000, 0, 0] } } } }],
    ['text newline in words', { player: { model: 'a.glb' }, text: [{ words: 'a\nb', at: [10, 10] }] }],
    ['text bad when', { player: { model: 'a.glb' }, text: [{ words: 'Hi', at: [10, 10], when: 'mobile' }] }],
  ];

  assert(validDocs.length + invalidDocs.length >= 50, 'At least 50 generated documents');
  for (const [label, doc] of validDocs) checkBoth(doc, true, label);
  for (const [label, doc] of invalidDocs) checkBoth(doc, false, label);
});

test('problem codes are unique, every code in source is registered, and docs/errors.md matches', () => {
  const keys = Object.keys(CODES);
  assert.equal(new Set(keys).size, keys.length);
  for (const code of keys) {
    assert.match(code, /^RS-[A-Z0-9]+-[A-Z0-9-]+$/);
    assert(CODES[code].cause && CODES[code].fix && CODES[code].category, code);
  }
  // Scan all starter & create-raysynapse JS/MJS sources for RS-* codes.
  const scanDirs = [join(root, 'examples/starter'), join(root, 'packages/create-raysynapse'), join(root, 'tools/dev.mjs')];
  const used = new Set();
  const visit = (p) => {
    if (!existsSync(p)) return;
    if (!statSync(p).isDirectory()) {
      if ((p.endsWith('.mjs') || p.endsWith('.js')) && !p.endsWith('.test.mjs')) {
        const text = readFileSync(p, 'utf8');
        for (const [, code] of text.matchAll(/\b(RS-[A-Z0-9]+-[A-Z0-9-]+)\b/g)) used.add(code);
      }
      return;
    }
    for (const entry of readdirSync(p, { withFileTypes: true })) {
      if (entry.name === 'node_modules' || entry.name === 'out') continue;
      visit(join(p, entry.name));
    }
  };
  for (const p of scanDirs) visit(p);
  assert(used.size >= 20, `Expected at least 20 RS-* codes used in source, found ${used.size}`);
  for (const code of used) {
    assert(Object.hasOwn(CODES, code), `Code ${code} used in source is missing from CODES in errors.mjs`);
  }
  const doc = readFileSync(join(root, 'docs/errors.md'), 'utf8');
  assert.equal(doc.replaceAll('\r\n', '\n'), renderErrorsDoc().replaceAll('\r\n', '\n'), 'docs/errors.md drifted from renderErrorsDoc()');
  for (const code of keys) assert(doc.includes(`\`${code}\``), `docs/errors.md missing ${code}`);
});

test('parseBuildProblems extracts file, line and stable code from compiler, shader and import failures', () => {
  const project = 'D:/game';
  const msvc = parseBuildProblems('D:\\game\\main.cpp(70,12): error C2065: \'oops\': undeclared identifier\n', project);
  assert.equal(msvc.stage, 'build');
  assert.equal(msvc.problems[0].code, 'RS-BUILD-CPP');
  assert.equal(msvc.problems[0].line, 70);
  assert.equal(msvc.problems[0].column, 12);

  const clang = parseBuildProblems('D:/game/main.cpp:42:5: error: use of undeclared identifier \'oops\'\n', project);
  assert.equal(clang.stage, 'build');
  assert.equal(clang.problems[0].code, 'RS-BUILD-CPP');
  assert.equal(clang.problems[0].line, 42);

  const slang = parseBuildProblems('error[E20001]: unexpected token\n  --> D:/game/shaders/toon.slang:20:9\n', project);
  assert.equal(slang.stage, 'build');
  assert.equal(slang.problems[0].code, 'RS-BUILD-SHADER');
  assert.equal(slang.problems[0].line, 20);
  assert.match(slang.problems[0].file, /toon\.slang$/);

  const clip = parseBuildProblems('models/robot.glb was not imported. models/robot.glb has no clip named "Walk" for the action "walk".\nIts clips are "Idle".\n', project);
  assert.equal(clip.stage, 'import');
  assert.equal(clip.problems[0].code, 'RS-IMPORT-CLIP-MISSING');
  assert.match(clip.problems[0].file, /robot\.glb$/);

  const badGlb = parseBuildProblems('models/fake.glb could not be imported. Invalid glTF.\nThe file is damaged or is not a GLB.\n', project);
  assert.equal(badGlb.stage, 'import');
  assert.equal(badGlb.problems[0].code, 'RS-IMPORT-MODEL-INVALID');

  const keyErr = parseBuildProblems('game.json cannot be used. In game.json "scene" has no setting named "objekts".\n', project);
  assert.equal(keyErr.stage, 'import');
  assert.equal(keyErr.problems[0].code, 'RS-IMPORT-GAME-KEY');
});

test('AGENTS.md stays under 120 lines, CLAUDE.md points to it, and dist/ excludes agent files', (t) => {
  const agents = readFileSync(join(template, 'AGENTS.md'), 'utf8').replaceAll('\r\n', '\n');
  const lines = agents.trimEnd().split('\n').length;
  assert(lines <= 120, `template/AGENTS.md has ${lines} lines (limit 120)`);
  assert(agents.includes('<!-- raysynapse:managed:start -->') && agents.includes('<!-- raysynapse:managed:end -->'));
  assert(agents.includes('<!-- raysynapse:digest:start -->') && agents.includes('<!-- raysynapse:digest:end -->'));

  const claude = readFileSync(join(template, 'CLAUDE.md'), 'utf8').trim();
  assert.equal(claude.split('\n').length, 1);
  assert(claude.includes('AGENTS.md'));

  // Packaging must never include AGENTS.md, CLAUDE.md or game.schema.json in dist/ or zips.
  const project = join(temporary(t), 'clean-game');
  createProject(project, { renderer: { repository: 'https://github.com/example/r.git', revision: 'a'.repeat(40) } });
  assert(existsSync(join(project, 'AGENTS.md')));
  assert(existsSync(join(project, 'CLAUDE.md')));
  assert(existsSync(join(project, 'game.schema.json')));

  const webPlayer = join(project, 'out/web/player');
  mkdirSync(webPlayer, { recursive: true });
  cpSync(join(template, 'host/web'), webPlayer, { recursive: true });
  for (const name of ['game.js', 'game.wasm', 'game.data']) writeFileSync(join(webPlayer, name), name);
  const webPkg = packageWeb(project, 'Clean Game');
  const webFiles = readdirSync(webPkg.folder, { recursive: true }).map((f) => String(f).replaceAll('\\', '/'));
  for (const forbidden of ['AGENTS.md', 'CLAUDE.md', 'game.schema.json']) {
    assert(!webFiles.some((f) => f.includes(forbidden)), `dist/web leaked ${forbidden}`);
  }
  const zipBytes = readFileSync(webPkg.archive);
  const end = zipBytes.lastIndexOf(Buffer.from([0x50, 0x4b, 5, 6]));
  const names = [];
  for (let i = 0, at = zipBytes.readUInt32LE(end + 16); i < zipBytes.readUInt16LE(end + 10); ++i) {
    const len = zipBytes.readUInt16LE(at + 28);
    names.push(zipBytes.toString('utf8', at + 46, at + 46 + len));
    at += 46 + len + zipBytes.readUInt16LE(at + 30) + zipBytes.readUInt16LE(at + 32);
  }
  for (const forbidden of ['AGENTS.md', 'CLAUDE.md', 'game.schema.json']) {
    assert(!names.some((f) => f.includes(forbidden)), `web zip leaked ${forbidden}`);
  }
  void packageWindows;
  void inflateRawSync;
});

test('every CLI command emits valid JSON matching cli-output.schema.json with proper exit codes', async (t) => {
  const work = temporary(t);
  const project = join(work, 'my-agent-game');

  // 1. ./dev new --json (success and refusal)
  const created = spawnSync(process.execPath, [join(root, 'tools/dev.mjs'), 'new', project, '--json'], { encoding: 'utf8' });
  assert.equal(created.status, 0, created.stderr);
  const newJson = JSON.parse(created.stdout);
  assertCliSchema(newJson, 'new --json');
  assert.equal(newJson.ok, true);
  assert.equal(newJson.project, resolve(project));

  const refused = spawnSync(process.execPath, [join(root, 'tools/dev.mjs'), 'new', project, '--json'], { encoding: 'utf8' });
  assert.equal(refused.status, 1);
  const refusedJson = JSON.parse(refused.stdout);
  assertCliSchema(refusedJson, 'new refused --json');
  assert.equal(refusedJson.ok, false);
  assert.equal(refusedJson.problems[0].code, 'RS-SETUP-PROJECT-DIR');

  const dev = (...args) => spawnSync(process.execPath, [join(project, 'dev.mjs'), ...args], { cwd: project, encoding: 'utf8' });

  // 2. ./dev list --json
  const listed = dev('list', '--json');
  assert.equal(listed.status, 0, listed.stderr);
  const listJson = JSON.parse(listed.stdout);
  assertCliSchema(listJson, 'list --json');
  assert(listJson.commands.some((c) => c.name === 'check'));

  // 3. ./dev doctor --json
  const doc = dev('doctor', '--json');
  const docJson = JSON.parse(doc.stdout);
  assertCliSchema(docJson, 'doctor --json');
  assert.equal(doc.status, docJson.ok ? 0 : 1);

  // 4. ./dev compare --json (pass + fail)
  const a = join(work, 'a.png'), b = join(work, 'b.png'), c = join(work, 'c.png');
  writeFileSync(a, encodePng(4, 4, solidPng(4, 4, [10, 20, 30, 255])));
  writeFileSync(b, encodePng(4, 4, solidPng(4, 4, [10, 20, 30, 255])));
  writeFileSync(c, encodePng(4, 4, solidPng(4, 4, [200, 20, 30, 255])));
  const cmpOk = dev('compare', a, b, '--json');
  assert.equal(cmpOk.status, 0, cmpOk.stderr);
  assertCliSchema(JSON.parse(cmpOk.stdout), 'compare ok --json');
  const cmpDiff = dev('compare', a, c, '--json');
  assert.equal(cmpDiff.status, 1);
  assertCliSchema(JSON.parse(cmpDiff.stdout), 'compare diff --json');

  // 5. ./dev shot --json (invalid script rejected with RS-SHOT-SCRIPT-INVALID)
  const badShot = dev('shot', '--input', '[{"hold":"invalidKey","seconds":1}]', '--json');
  assert.equal(badShot.status, 1);
  const badShotJson = JSON.parse(badShot.stdout);
  assertCliSchema(badShotJson, 'shot invalid --json');
  assert.equal(badShotJson.problems[0].code, 'RS-SHOT-SCRIPT-INVALID');

  // 6. ./dev build --json & ./dev check --json with bad game.json -> stage='import'
  const origGame = readFileSync(join(project, 'game.json'), 'utf8');
  writeFileSync(join(project, 'game.json'), JSON.stringify({ player: { model: 'robot.glb' }, badKey: 1 }));
  const badBuild = dev('build', '--json');
  assert.equal(badBuild.status, 1);
  const badBuildJson = JSON.parse(badBuild.stdout);
  assertCliSchema(badBuildJson, 'build bad game.json --json');
  assert.equal(badBuildJson.stage, 'import');
  assert.equal(badBuildJson.problems[0].code, 'RS-IMPORT-GAME-KEY');
  writeFileSync(join(project, 'game.json'), origGame);

  // 7. ./dev serve --json (missing dist/web -> error JSON; then valid dist/web -> ready NDJSON line)
  const serveMissing = dev('serve', '--port', '0', '--json');
  assert.equal(serveMissing.status, 1);
  const serveMissingJson = JSON.parse(serveMissing.stdout);
  assertCliSchema(serveMissingJson, 'serve missing --json');
  assert.equal(serveMissingJson.problems[0].code, 'RS-PACKAGE-MISSING');

  mkdirSync(join(project, 'dist/web'), { recursive: true });
  writeFileSync(join(project, 'dist/web/index.html'), '<!doctype html><title>ok</title>');
  const ready = await new Promise((resolveReady, rejectReady) => {
    const child = spawn(process.execPath, [join(project, 'dev.mjs'), 'serve', '--port', '0', '--json'], {
      cwd: project, stdio: ['ignore', 'pipe', 'pipe'],
    });
    let buf = '';
    const timer = setTimeout(() => { child.kill(); rejectReady(Error('serve --json timed out')); }, 10000);
    child.stdout.on('data', (chunk) => {
      buf += chunk.toString('utf8');
      const nl = buf.indexOf('\n');
      if (nl >= 0) {
        clearTimeout(timer);
        const line = buf.slice(0, nl);
        child.kill('SIGTERM');
        resolveReady(JSON.parse(line));
      }
    });
    child.once('error', (err) => { clearTimeout(timer); rejectReady(err); });
  });
  assertCliSchema(ready, 'serve ready --json');
  assert.equal(ready.event, 'ready');
  assert.match(ready.url, /^http:\/\/127\.0\.0\.1:\d+\/games\//);

  // 8. Unknown option -> exit 1 + RS-CLI-OPTION
  const badOpt = dev('--not-a-flag', '--json');
  assert.equal(badOpt.status, 1);
  const badOptJson = JSON.parse(badOpt.stdout);
  assertCliSchema(badOptJson, 'unknown option --json');
  assert.equal(badOptJson.problems[0].code, 'RS-CLI-OPTION');

  // 9. Parser options check
  assert.equal(parse(['check', '--all', '--frames', '30', '--json'], 'win32').frames, 30);
  assert.deepEqual(parse(['compare', 'a.png', 'b.png', '--threshold', '2', '--max-percent', '1.5'], 'win32').positionals, ['a.png', 'b.png']);
});

const hasGit = spawnSync('git', ['--version']).status === 0;

test('upgrade --json updates managed AGENTS.md block without clobbering developer additions', hasGit ? {} : { skip: 'git required' }, (t) => {
  const origin = temporary(t);
  const git = (...args) => execFileSync('git', ['-C', origin, '-c', 'user.name=Test', '-c', 'user.email=test@example.org', '-c', 'core.autocrlf=false', ...args], { encoding: 'utf8' }).trim();
  const commit = (label, files) => {
    for (const [name, text] of Object.entries(files)) {
      mkdirSync(join(origin, name, '..'), { recursive: true });
      writeFileSync(join(origin, name), text);
    }
    git('add', '-A');
    git('commit', '-q', '-m', label);
    return git('rev-parse', 'HEAD');
  };
  git('init', '-q', '-b', 'main');
  git('config', 'uploadpack.allowAnySHA1InWant', 'true');
  const tool = 'export const main = () => 0;\n';
  const agentsV1 = '<!-- raysynapse:managed:start -->\n# v1 instructions\n<!-- raysynapse:managed:end -->\n\n## Project notes\n';
  const agentsV2 = '<!-- raysynapse:managed:start -->\n# v2 instructions\n<!-- raysynapse:managed:end -->\n\n## Project notes\n';
  const first = commit('v1', {
    'examples/starter/run.mjs': tool,
    'examples/starter/template/AGENTS.md': agentsV1,
    'examples/starter/template/CLAUDE.md': 'Read AGENTS.md\n',
    'examples/starter/template/game.schema.json': '{"v":1}\n',
  });
  const second = commit('v2', {
    'examples/starter/run.mjs': tool,
    'examples/starter/template/AGENTS.md': agentsV2,
    'examples/starter/template/CLAUDE.md': 'Read [AGENTS.md](AGENTS.md)\n',
    'examples/starter/template/game.schema.json': '{"v":2}\n',
  });

  const { folder } = createProject(join(temporary(t), 'up-game'), { renderer: { repository: origin, revision: first }, local: false });
  // Simulate initial v1 files + developer's custom notes in AGENTS.md + custom edit in CLAUDE.md
  writeFileSync(join(folder, 'AGENTS.md'), agentsV1 + 'My custom boss fight rule.\n');
  writeFileSync(join(folder, 'CLAUDE.md'), 'Custom CLAUDE note\n');
  writeFileSync(join(folder, 'game.schema.json'), '{"v":1}\n');

  const dev = (...args) => spawnSync(process.execPath, [join(folder, 'dev.mjs'), ...args], { cwd: folder, encoding: 'utf8' });
  assert.equal(dev('--json').status, 0); // Restores first revision into .raysynapse.

  const upgraded = dev('upgrade', 'main', '--json');
  assert.equal(upgraded.status, 0, upgraded.stderr);
  const upJson = JSON.parse(upgraded.stdout);
  assertCliSchema(upJson, 'upgrade --json');
  assert.equal(upJson.changed, true);
  assert.equal(upJson.to, second);

  // AGENTS.md updated managed block AND preserved custom notes!
  const newAgents = readFileSync(join(folder, 'AGENTS.md'), 'utf8');
  assert(newAgents.includes('# v2 instructions'), 'managed section updated');
  assert(newAgents.includes('My custom boss fight rule.'), 'developer notes preserved');
  // Unmodified game.schema.json updated automatically!
  assert.equal(readFileSync(join(folder, 'game.schema.json'), 'utf8'), '{"v":2}\n');
  // Developer-modified CLAUDE.md was NOT clobbered!
  assert.equal(readFileSync(join(folder, 'CLAUDE.md'), 'utf8'), 'Custom CLAUDE note\n');
  assert.equal(upJson.agentFiles.find((f) => f.file === 'CLAUDE.md')?.updated, false);
});
