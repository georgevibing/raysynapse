// SPDX-License-Identifier: MIT
// Agent tooling tests: JSON output schemas, exit codes, timeouts, bounded output,
// unexpected exceptions, project lock, schema/validator fuzz + drift detection,
// compare edge cases, relative paths, doctor/hints, RS_PROBLEM & Slang,
// WebGPU-only wording, checkout upgrade, AGENTS.md and dist cleanliness.
import assert from 'node:assert/strict';
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { test } from 'node:test';
import { pathToFileURL } from 'node:url';
import { deflateSync } from 'node:zlib';
import { AUTO_RUN_SENTINEL, MAX_TIMEOUT, TIME_LIMIT, absoluteBasisMessage, acquireProjectLock, buildPlayer, defaultShotTarget, fitJsonBudget, pruneRunDirs, runBuild, selectPreferredWindowsAdapter } from './agent.mjs';
import { classifyWebFailure, detectSoftwareAdapter, launchArgs, runWebScript, runWebSmoke } from './browser.mjs';
import { check as checkWebSupport } from './template/host/web/support.js';
import { comparePngFiles, decodePng, encodePng } from './compare.mjs';
import { createProject } from './create.mjs';
import { CODES, MAX_MESSAGE_CHARS, MAX_PROBLEMS, boundProblems, emscriptenInstallFix, parseBuildProblems, playwrightInstallFix, renderErrorsDoc } from './errors.mjs';
import { GAME_RULES, buildGameSchema } from './game-schema.mjs';
import { readGame } from './import.mjs';
import { packageWeb } from './package.mjs';
import { parse, usage } from './run.mjs';
import { diffStateKeys, stateExample, validateSchema } from './schema-validate.mjs';
import { DEFAULT_FPS, KEY_NAMES, MAX_FRAMES, compileScript, filmReport, loadScript, prepareFilms } from './script.mjs';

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

// Helper to craft custom PNGs (palette colorType=3 and 16-bit RGBA bitDepth=16) for the tests.
const CRC = new Uint32Array(256);
for (let i = 0; i < 256; ++i) {
  let c = i;
  for (let k = 0; k < 8; ++k) c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
  CRC[i] = c >>> 0;
}
function pngChunk(type, data) {
  const out = Buffer.alloc(12 + data.length);
  out.writeUInt32BE(data.length, 0);
  out.write(type, 4, 4, 'ascii');
  data.copy(out, 8);
  let crc = 0xffffffff;
  for (let i = 4; i < 8 + data.length; ++i) crc = CRC[(crc ^ out[i]) & 0xff] ^ (crc >>> 8);
  out.writeUInt32BE((crc ^ 0xffffffff) >>> 0, 8 + data.length);
  return out;
}
function buildCustomPng(ihdr, extraChunks, rawScanlines) {
  const sig = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);
  return Buffer.concat([sig, pngChunk('IHDR', ihdr), ...extraChunks, pngChunk('IDAT', deflateSync(rawScanlines)), pngChunk('IEND', Buffer.alloc(0))]);
}

// ---------- Compare & PNG decoding ----------

test('compare handles identical, one-pixel, shifted, palette, 16-bit, transparent, large-image max-percent 0 and size mismatch (M7)', (t) => {
  const dir = temporary(t);
  const w = 32, h = 24;
  const base = solidPng(w, h, [40, 80, 120, 255]);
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
    for (let x = 10; x < 14; ++x)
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

  // One pixel changed
  const diffOnePath = join(dir, 'diff-one.png');
  const rOne = comparePngFiles(fBase, fOne, { out: diffOnePath });
  assertCliSchema(rOne, 'compare one pixel');
  assert.equal(rOne.ok, true);
  assert.equal(rOne.differingPixels, 1);
  assert.equal(rOne.maxDiff, 200);
  assert.deepEqual(rOne.bbox, { x: 3, y: 2, width: 1, height: 1 });
  assert.equal(rOne.diffImage, resolve(diffOnePath));
  assert.deepEqual([decodePng(readFileSync(diffOnePath)).width, decodePng(readFileSync(diffOnePath)).height], [w, h]);

  // Strict max-percent 0.1 fails
  const rOneStrict = comparePngFiles(fBase, fOne, { maxPercent: 0.1 });
  assertCliSchema(rOneStrict, 'compare strict');
  assert.equal(rOneStrict.ok, false);
  assert.equal(rOneStrict.problems[0].code, 'RS-COMPARE-DIFF');

  // Shifted: 16 pixels differ
  const rShift = comparePngFiles(fBase, fShift);
  assertCliSchema(rShift, 'compare shifted');
  assert.equal(rShift.ok, false);
  assert.equal(rShift.differingPixels, 16);
  assert.deepEqual(rShift.bbox, { x: 8, y: 6, width: 6, height: 4 });

  // Size mismatch: percent, meanDiff and maxDiff must be null (no invented 100/255).
  const rSize = comparePngFiles(fBase, fSmall);
  assertCliSchema(rSize, 'compare size mismatch');
  assert.equal(rSize.ok, false);
  assert.equal(rSize.problems[0].code, 'RS-COMPARE-SIZE');
  assert.equal(rSize.percent, null);
  assert.equal(rSize.meanDiff, null);
  assert.equal(rSize.maxDiff, null);

  // Corrupt and missing
  const rCorrupt = comparePngFiles(fBase, fCorrupt);
  assertCliSchema(rCorrupt, 'compare corrupt');
  assert.equal(rCorrupt.ok, false);
  assert.equal(rCorrupt.percent, null);
  assert.equal(rCorrupt.problems[0].code, 'RS-COMPARE-READ');

  const rMissing = comparePngFiles(join(dir, 'absent.png'), fBase);
  assertCliSchema(rMissing, 'compare missing');
  assert.equal(rMissing.ok, false);
  assert.equal(rMissing.problems[0].code, 'RS-COMPARE-READ');

  // Fully transparent pixels with different RGB must not count as differing.
  const tA = join(dir, 'ta.png'), tB = join(dir, 'tb.png');
  writeFileSync(tA, encodePng(4, 4, solidPng(4, 4, [255, 0, 0, 0])));
  writeFileSync(tB, encodePng(4, 4, solidPng(4, 4, [0, 255, 128, 0])));
  const rTrans = comparePngFiles(tA, tB, { threshold: 0, maxPercent: 0 });
  assert.equal(rTrans.ok, true);
  assert.equal(rTrans.differingPixels, 0);
  assert.equal(rTrans.maxDiff, 0);

  // >1M pixels with 1 differing pixel must fail when maxPercent=0 (exact count check).
  const lw = 1024, lh = 1024;
  const bigA = solidPng(lw, lh, [10, 20, 30, 255]);
  const bigB = new Uint8Array(bigA);
  bigB[0] = 250;
  const fBigA = join(dir, 'bigA.png'), fBigB = join(dir, 'bigB.png');
  writeFileSync(fBigA, encodePng(lw, lh, bigA));
  writeFileSync(fBigB, encodePng(lw, lh, bigB));
  const rBig = comparePngFiles(fBigA, fBigB, { threshold: 0, maxPercent: 0 });
  assert.equal(rBig.differingPixels, 1);
  assert.equal(rBig.ok, false, '1 differing pixel on 1M-pixel image must fail with maxPercent=0');

  // Palette PNG (colorType 3, 8-bit) with tRNS chunk decodes accurately.
  const ihdrPal = Buffer.alloc(13);
  ihdrPal.writeUInt32BE(2, 0); ihdrPal.writeUInt32BE(1, 4);
  ihdrPal[8] = 8; ihdrPal[9] = 3; // 8-bit indexed
  const plte = Buffer.from([10, 20, 30, 200, 150, 100]);
  const trns = Buffer.from([255, 128]);
  const palPng = buildCustomPng(ihdrPal, [pngChunk('PLTE', plte), pngChunk('tRNS', trns)], Buffer.from([0, 0, 1]));
  const palDec = decodePng(palPng);
  assert.deepEqual([...palDec.data], [10, 20, 30, 255, 200, 150, 100, 128]);

  // 16-bit RGBA PNG decodes accurately (high byte per channel).
  const ihdr16 = Buffer.alloc(13);
  ihdr16.writeUInt32BE(1, 0); ihdr16.writeUInt32BE(1, 4);
  ihdr16[8] = 16; ihdr16[9] = 6; // 16-bit RGBA
  const raw16 = Buffer.from([0, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xff, 0xff]);
  const dec16 = decodePng(buildCustomPng(ihdr16, [], raw16));
  assert.deepEqual([...dec16.data], [0x12, 0x56, 0x9a, 0xff]);
});

// ---------- Browser watchdog timeout with fake stalled page ----------

test('runWebSmoke and runWebScript time out cleanly on a stalled page, kill browser and free port (C1)', async (t) => {
  const dir = temporary(t);
  writeFileSync(join(dir, 'index.html'), '<!doctype html><title>stalled</title>');

  let closeCalls = 0;
  let observedPort = 0;
  const mockBrowserModule = {
    chromium: {
      async launch() {
        let closed = false;
        let rejectPending = [];
        return {
          process: () => ({ pid: 0 }),
          async close() {
            closeCalls += 1;
            closed = true;
            for (const fn of rejectPending) fn(new Error('Target closed'));
            rejectPending = [];
          },
          async newPage() {
            let progressCb = null;
            return {
              on() {},
              async exposeFunction(name, fn) {
                if (name === '__rsProgress') progressCb = fn;
              },
              async goto(url) {
                const parsed = new URL(url);
                observedPort = Number(parsed.port);
                // Verify static server is actually serving index.html.
                const res = await fetch(url);
                assert.equal(res.status, 200);
                // Mark page as running once loaded so slow startup under heavy host load does not misreport stage='start'.
                if (progressCb) progressCb(1);
              },
              async waitForFunction(_fn, _arg, opts) {
                // Simulate smoke stalling after frame 17.
                if (progressCb) {
                  progressCb(17);
                  return new Promise((_res, rej) => {
                    rejectPending.push(rej);
                    setTimeout(() => rej(new Error(`Timeout ${opts?.timeout ?? 0}ms exceeded`)), (opts?.timeout ?? 500) + 5000);
                  });
                }
                // Script mode ready immediately, then step() stalls.
                return true;
              },
              async evaluate(fn) {
                const src = String(fn);
                if (src.includes('window.game.step')) {
                  // Never resolves until browser closes.
                  return new Promise((_res, rej) => {
                    if (closed) rej(new Error('Target closed'));
                    else rejectPending.push(rej);
                  });
                }
                return { state: 'script', frames: 0, error: '', failurePhase: '', support: null, adapter: null };
              },
              locator: () => ({ async screenshot() { return Buffer.alloc(0); } }),
            };
          },
        };
      },
    },
  };

  // 1. Stalled smoke run (also verifies limitSeconds is reported instead of remaining timeoutMs)
  const t0 = Date.now();
  const smokeRes = await runWebSmoke({
    player: dir,
    frames: 60,
    outPng: join(dir, 'out.png'),
    outState: join(dir, 'out.json'),
    timeoutMs: 800,
    limitSeconds: 15,
    browserInfo: { ok: true, module: mockBrowserModule },
  });
  const smokeElapsed = Date.now() - t0;
  assert(smokeElapsed < 5000, `runWebSmoke hung (${smokeElapsed} ms)`);
  assert.equal(smokeRes.ok, false);
  assert.equal(smokeRes.stage, 'run');
  assert.equal(smokeRes.frames, 17);
  assert.equal(smokeRes.problems[0].code, 'RS-RUN-TIMEOUT');
  assert(smokeRes.problems[0].message.includes('15 s timeout limit'), `expected limitSeconds 15 s in message: ${smokeRes.problems[0].message}`);
  assert(!smokeRes.problems[0].message.includes('800 ms'), `must not report remaining ms when limitSeconds given: ${smokeRes.problems[0].message}`);
  assert(smokeRes.problems[0].fix, 'RS-RUN-TIMEOUT must include a fix hint');
  assert(closeCalls >= 1, 'browser.close() must be called');
  assert(observedPort > 0);
  // Prove the static server port was freed.
  await new Promise((res, rej) => {
    const probe = createServer().once('error', rej).listen(observedPort, '127.0.0.1', () => probe.close(res));
  });

  // 2. Stalled script run (negative control for limitSeconds omitted -> reports raw ms)
  const t1 = Date.now();
  const compiled = compileScript([{ wait: 1 }, { shot: 'a' }]);
  const scriptRes = await runWebScript({
    player: dir,
    compiled,
    outDir: join(dir, 'shots'),
    timeoutMs: 800,
    browserInfo: { ok: true, module: mockBrowserModule },
  });
  const scriptElapsed = Date.now() - t1;
  assert(scriptElapsed < 5000, `runWebScript hung (${scriptElapsed} ms)`);
  assert.equal(scriptRes.ok, false);
  assert.equal(scriptRes.stage, 'run');
  assert.equal(scriptRes.frames, 0);
  assert(scriptRes.problems[0].message.includes('800 ms'), scriptRes.problems[0].message);
  // 3. Watchdog firing mid-launch must still close the browser when launch() resolves late.
  let lateCloseCalls = 0;
  const lateLaunchModule = {
    chromium: {
      launch() {
        return new Promise((res) => setTimeout(() => res({
          process: () => ({ pid: 0 }),
          async close() { lateCloseCalls += 1; },
          async newPage() { throw new Error('should not be reached'); },
        }), 250));
      },
    },
  };
  const lateRes = await runWebSmoke({
    player: dir,
    frames: 10,
    timeoutMs: 80,
    browserInfo: { ok: true, module: lateLaunchModule },
  });
  assert.equal(lateRes.ok, false);
  assert.equal(lateRes.problems[0].code, 'RS-RUN-TIMEOUT');
  await new Promise((r) => setTimeout(r, 350));
  assert(lateCloseCalls >= 1, 'Late-resolving browser after watchdog timeout must still be closed');
});

// ---------- Bounded problem output (< 16 KB, <= 20 problems, <= 400 chars, dedup, dropped) ----------

test('parseBuildProblems and boundProblems cap at 20 deduplicated problems, <= 400 chars, and < 16 KB JSON (I1)', () => {
  const lines = [];
  for (let i = 1; i <= 200; ++i) {
    // Also emit a duplicate on the same line to verify deduplication.
    const filler = 'x'.repeat(500);
    lines.push(`D:\\game\\main.cpp(${i},5): error C2065: 'missing_${i}_${filler}': undeclared identifier`);
    lines.push(`D:\\game\\main.cpp(${i},9): error C2065: 'duplicate_same_line_${i}': undeclared identifier`);
  }
  const parsed = parseBuildProblems(lines.join('\n'), 'D:/game');
  assert.equal(parsed.stage, 'build');
  assert.equal(parsed.problems.length, MAX_PROBLEMS);
  assert.equal(parsed.dropped, 200 - MAX_PROBLEMS);
  const seen = new Set();
  for (const p of parsed.problems) {
    assert(p.message.length <= MAX_MESSAGE_CHARS, `message exceeded 400 chars: ${p.message.length}`);
    assert(!p.fix || p.fix.length <= MAX_MESSAGE_CHARS, `fix exceeded 400 chars`);
    const key = `${p.code}|${p.file}|${p.line}`;
    assert(!seen.has(key), `duplicate key leaked: ${key}`);
    seen.add(key);
  }
  // Verify boundProblems directly as well.
  const b = boundProblems(Array.from({ length: 50 }, (_, i) => ({ code: 'RS-BUILD-CPP', file: 'a.cpp', line: i + 1, message: 'm'.repeat(600) })));
  assert.equal(b.problems.length, 20);
  assert.equal(b.dropped, 30);
  assert(b.problems.every((p) => p.message.length <= 400));
});

// ---------- Input script parser ----------

test('input script parser matches host::Key order and rejects every invalid form with a stable code', (t) => {
  const hpp = readFileSync(join(template, 'host/game.hpp'), 'utf8');
  const match = /enum class Key : unsigned \{([^}]+)\}/.exec(hpp);
  assert(match, 'Key enum found in game.hpp');
  const hppKeys = match[1].split(',').map((s) => s.trim()).filter(Boolean);
  assert.deepEqual(KEY_NAMES, hppKeys);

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
  assert.equal(full.frames.length, 60);
  assert.equal(full.frames[1].edges, (1 << 0) | (1 << 12));
  assert.equal(full.frames[2].edges, 0);
  assert.equal(full.frames[2].held, (1 << 0) | (1 << 12));
  assert.equal(full.frames[31].edges, 1 << 10);
  assert.match(full.scheduleText, /^script 1 60 640 360\n/);

  const dir = temporary(t);
  const scriptFile = join(dir, 'walk.json');
  writeFileSync(scriptFile, JSON.stringify([{ hold: 'w', seconds: 2 }, { shot: 'walked' }]));
  assert.equal(compileScript(loadScript(scriptFile).data).frames.length, 120);
  assert.equal(compileScript(loadScript('[{"press":"digit2"},{"shot":"toon"}]').data).frames.length, 1);

  for (const bad of ['', '   ', join(dir, 'missing.json'), '{bad json']) {
    assert.throws(() => loadScript(bad, dir), (err) => err.code === 'RS-SHOT-SCRIPT-READ', JSON.stringify(bad));
  }

  const badScripts = [
    null, 42, [], { steps: [] },
    { unknownKey: 1, steps: [{ wait: 1 }] },
    { fps: 0, steps: [{ wait: 1 }] },
    { fps: 500, steps: [{ wait: 1 }] },
    { size: [8, 720], steps: [{ wait: 1 }] },
    { quality: 'ultra', steps: [{ wait: 1 }] },
    ['not-an-object'], [{}],
    [{ hold: 'w', press: 'space', seconds: 1 }],
    [{ hold: 'w', seconds: 1, extra: true }],
    [{ hold: 'W', seconds: 1 }],
    [{ hold: 'jump', seconds: 1 }],
    [{ hold: [], seconds: 1 }],
    [{ hold: 'w' }],
    [{ hold: 'w', seconds: -1 }],
    [{ hold: 'w', seconds: 1, frames: 60 }],
    [{ hold: 'w', frames: 0 }],
    [{ hold: 'w', frames: MAX_FRAMES + 1 }], [{ hold: 'w', seconds: MAX_FRAMES }], [{ wait: MAX_FRAMES }], [{ wait: Infinity }],
    [{ press: 'unknown' }],
    [{ wait: 0 }], [{ wait: -0.5 }], [{ wait: 1, frames: 10 }],
    [{ stick: [2, 0], seconds: 1 }], [{ stick: [0], seconds: 1 }],
    [{ look: [NaN, 0] }], [{ pointer: [1, 2, 3] }],
    [{ shot: '../escape' }], [{ shot: '' }],
    [{ shot: 'dup' }, { wait: 0.1 }, { shot: 'dup' }],
    [{ record: 'film' }], [{ record: '../film', seconds: 1 }], [{ record: 'film', seconds: 0 }],
    [{ record: 'film', steps: [] }], [{ record: 'film', steps: [{ wait: 1 }], seconds: 1 }], [{ record: 'film', steps: 'wait' }],
    [{ record: 'film', steps: [{ record: 'inner', seconds: 1 }] }],
    [{ record: 'dup', seconds: 1 }, { record: 'dup', seconds: 1 }], [{ shot: 'dup' }, { record: 'dup', seconds: 1 }],
  ];
  for (const bad of badScripts) {
    assert.throws(() => compileScript(bad), (err) => err.code === 'RS-SHOT-SCRIPT-INVALID', JSON.stringify(bad));
  }

  // A script of an hour. Only --timeout limits how long it plays.
  assert.equal(compileScript([{ hold: 'w', seconds: 2400 }, { wait: 1200 }]).frames.length, 3600 * DEFAULT_FPS);

  // {"wait": true, "frames": n} and every documented input-script example in AGENTS.md and docs/agent-json.md must parse.
  const waitTrue = compileScript([{ wait: true, frames: 30 }, { shot: 'a' }]);
  assert.equal(waitTrue.frames.length, 30);
  const waitZero = compileScript([{ wait: 0, frames: 15 }, { shot: 'a' }]);
  assert.equal(waitZero.frames.length, 15);

  const docPaths = [join(template, 'AGENTS.md'), join(root, 'docs/agent-json.md')];
  let parsedExamples = 0;
  for (const docPath of docPaths) {
    const text = readFileSync(docPath, 'utf8');
    // 1. Inline --input '...' CLI examples
    for (const m of text.matchAll(/--input\s+'([^']+)'/g)) {
      compileScript(JSON.parse(m[1]));
      ++parsedExamples;
    }
    // 2. Fenced ```json input script blocks containing "steps"
    for (const m of text.matchAll(/```json\r?\n([\s\S]*?)```/g)) {
      const obj = JSON.parse(m[1]);
      if (obj && Array.isArray(obj.steps)) {
        compileScript(obj);
        ++parsedExamples;
      }
    }
    // 3. Individual documented step objects like `{"wait":true,"frames":n}` or `{"hold":"key","seconds":s}`
    for (const m of text.matchAll(/`(\{(?:"(?:shot|record|wait|hold|press|stick|look|pointer)":[^`]+)\})`/g)) {
      const concrete = m[1]
        .replace(/"key"/g, '"w"')
        .replace(/:\s*s\b/g, ':1')
        .replace(/:\s*n\b/g, ':30')
        .replace(/\[x,\s*y\]/g, '[1,0]')
        .replace(/\[dx,\s*dy\]/g, '[0.2,0]');
      const step = JSON.parse(concrete);
      compileScript([step]);
      ++parsedExamples;
    }
  }
  assert(parsedExamples >= 8, `Expected >= 8 parsed doc input-script examples, got ${parsedExamples}`);
});

test('a recording names a picture for every frame and leaves other files alone', (t) => {
  const compiled = compileScript({ fps: 24, steps: [
    { wait: 1 }, { record: 'intro', steps: [{ press: 'enter' }, { wait: 2 }, { shot: 'title' }] }, { press: 'space' }, { record: 'end', frames: 3 },
  ] });
  assert.deepEqual(compiled.films, [{ name: 'intro', pictures: 49 }, { name: 'end', pictures: 3 }]);
  assert.deepEqual(compiled.shotNames, ['title']);
  const pictures = compiled.frames.map((f) => f.picture);
  assert.deepEqual(pictures.slice(0, 26), [...Array(24).fill(null), 'intro/00001', 'intro/00002']);
  assert.deepEqual(pictures.slice(-5), ['intro/00049', null, 'end/00001', 'end/00002', 'end/00003']);
  // host/script.hpp reads version 2, a + before the picture of a film and the names of shots before it.
  const lines = compiled.scheduleText.trimEnd().split('\n');
  assert.equal(lines[0], 'script 2 24 1280 720');
  assert.equal(lines[1], '0 0 0 0');
  assert.equal(lines[25], `${1 << KEY_NAMES.indexOf('enter')} ${1 << KEY_NAMES.indexOf('enter')} 0 0 +intro/00001`);
  assert.equal(lines[73], '0 0 0 0 title +intro/00049');

  const dir = temporary(t);
  prepareFilms(compiled.films, dir);
  for (const file of ['00001.png', '00050.png', 'notes.txt', 'cover.png', '1.png']) writeFileSync(join(dir, 'intro', file), 'x');
  prepareFilms(compiled.films, dir);
  assert.deepEqual(readdirSync(join(dir, 'intro')).sort(), ['1.png', 'cover.png', 'notes.txt'], 'Only pictures of an earlier run go');
  const [intro, end] = filmReport(compiled, dir);
  assert.deepEqual([intro.name, intro.folder, intro.pictures, intro.fps, intro.seconds], ['intro', join(dir, 'intro'), 49, 24, 2.042]);
  assert.equal(end.seconds, 0.125);

  // The command of the report makes a video, where ffmpeg is installed.
  if (spawnSync('ffmpeg', ['-version']).status !== 0) return t.diagnostic('ffmpeg is not installed: the command was not run');
  const picture = encodePng(64, 36, Buffer.alloc(64 * 36 * 4, 128));
  for (let i = 1; i <= end.pictures; ++i) writeFileSync(join(end.folder, `${String(i).padStart(5, '0')}.png`), picture);
  const made = spawnSync(end.video, { shell: true, encoding: 'utf8' });
  assert.equal(made.status, 0, made.stderr);
  assert(statSync(`${end.folder}.mp4`).size > 500);
  t.diagnostic('ffmpeg made a video with the command');
});

// ---------- I6: Exhaustive key enumeration, seeded mutation generator & drift meta-test ----------

function generateGameMutations() {
  const cases = [];
  const base = () => ({
    $schema: './game.schema.json',
    player: { model: 'robot.glb', actions: { idle: 'Idle', walk: 'Walk' }, size: 1.6 },
    scene: {
      sky: [0.3, 0.45, 0.7],
      sun: { toward: [0.5, 1, 0.45], light: [3.4, 3.1, 2.7] },
      objects: [{ model: 'crate.glb', at: [1, 0, -2], turn: 45, size: 1.2 }],
    },
    materials: {
      'robot.glb': {
        Shell: { colour: [0.8, 0.2, 0.1], roughness: 0.4, metallic: 0.2, glow: [0, 0.5, 1], wetting: 'porous' },
      },
    },
    text: [{ words: 'Hello', at: [16, 16], size: 24, when: 'always' }],
  });

  // Deterministic PRNG for seeded mutations.
  let seed = 0x5eed1234;
  const rand = () => {
    seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
    return seed / 0x100000000;
  };
  const pick = (arr) => arr[Math.floor(rand() * arr.length)];
  const wrongValues = [null, true, false, 42, 'wrong', [], {}];

  cases.push(['full valid baseline', base()]);
  cases.push(['minimal valid', { player: { model: 'robot.glb' } }]);

  // Enumerate EVERY key table in GAME_RULES and mutate each key with wrong types, null, out-of-range, and unknown sibling!
  const addSibling = (label, mutator) => {
    const d = base();
    mutator(d);
    cases.push([label, d]);
  };

  // Top-level keys
  for (const key of GAME_RULES.topKeys) {
    for (const val of [null, 123, true, []]) {
      if (key === 'text' && Array.isArray(val)) continue;
      addSibling(`top.${key} = ${JSON.stringify(val)}`, (d) => { d[key] = val; });
    }
    addSibling(`top omit ${key}`, (d) => { delete d[key]; });
  }
  addSibling('top unknown sibling', (d) => { d.__unknown_top = 1; });
  addSibling('scene unknown fog key (m-b)', (d) => { d.scene.fog = 1; });
  addSibling('player unknown key (m-b)', (d) => { d.player.extraKey = 1; });
  addSibling('sun unknown key (m-b)', (d) => { d.scene.sun.extraKey = 1; });

  // player keys
  for (const key of GAME_RULES.playerKeys) {
    for (const val of [null, 123, true, [], {}]) {
      if (key === 'actions' && typeof val === 'object' && val !== null && !Array.isArray(val)) continue;
      if (key === 'size' && typeof val === 'number') continue;
      addSibling(`player.${key} = ${JSON.stringify(val)}`, (d) => { d.player[key] = val; });
    }
    addSibling(`player omit ${key}`, (d) => { delete d.player[key]; });
  }
  addSibling('player unknown sibling', (d) => { d.player.__unknown = 1; });
  for (const s of [GAME_RULES.size.min, GAME_RULES.size.max, GAME_RULES.size.min - 0.001, GAME_RULES.size.max + 1, -1, 0]) {
    addSibling(`player.size = ${s}`, (d) => { d.player.size = s; });
  }
  for (const m of ['Hero.GLB', 'models/robot.glb', 'robot.gltf', '', 'bad:name.glb']) {
    addSibling(`player.model = ${JSON.stringify(m)}`, (d) => { d.player.model = m; });
  }
  for (const [ak, av] of [['ok_1', 'Clip'], ['bad space', 'Clip'], ['a'.repeat(33), 'Clip'], ['ok', ''], ['ok', 5], ['ok', null]]) {
    addSibling(`player.actions[${ak}] = ${JSON.stringify(av)}`, (d) => { d.player.actions = { [ak]: av }; });
  }

  // scene keys
  for (const key of GAME_RULES.sceneKeys) {
    for (const val of [null, 123, 'str', true]) {
      addSibling(`scene.${key} = ${JSON.stringify(val)}`, (d) => { d.scene[key] = val; });
    }
    addSibling(`scene omit ${key}`, (d) => { delete d.scene[key]; });
  }
  addSibling('scene unknown sibling', (d) => { d.scene.__unknown = 1; });
  for (const sky of [[0, 0, 0], [1, 1, 1], [-0.01, 0, 0], [0, 1.01, 0], [0, 0], [0, 0, 0, 0]]) {
    addSibling(`scene.sky = ${JSON.stringify(sky)}`, (d) => { d.scene.sky = sky; });
  }

  // sun keys
  for (const key of GAME_RULES.sunKeys) {
    for (const val of [null, 123, 'str', {}]) {
      addSibling(`sun.${key} = ${JSON.stringify(val)}`, (d) => { d.scene.sun[key] = val; });
    }
    addSibling(`sun omit ${key}`, (d) => { delete d.scene.sun[key]; });
  }
  addSibling('sun unknown sibling', (d) => { d.scene.sun.__unknown = 1; });
  for (const toward of [[0, 1, 0], [-5, 0.2, 3], [0, 0, 1], [1, -0.5, 0], [1, 1], [1, 1, 1, 1]]) {
    addSibling(`sun.toward = ${JSON.stringify(toward)}`, (d) => { d.scene.sun.toward = toward; });
  }
  for (const light of [[0, 0, 0], [1000, 1000, 1000], [-0.1, 1, 1], [1000.1, 1, 1], [1, 1]]) {
    addSibling(`sun.light = ${JSON.stringify(light)}`, (d) => { d.scene.sun.light = light; });
  }

  // object keys
  for (const key of GAME_RULES.objectKeys) {
    for (const val of [null, true, {}]) {
      addSibling(`object.${key} = ${JSON.stringify(val)}`, (d) => { d.scene.objects[0][key] = val; });
    }
    addSibling(`object omit ${key}`, (d) => { delete d.scene.objects[0][key]; });
  }
  addSibling('object unknown sibling', (d) => { d.scene.objects[0].__unknown = 1; });
  for (const at of [[-10000, 0, 10000], [-10001, 0, 0], [0, 10001, 0], [0, 0]]) {
    addSibling(`object.at = ${JSON.stringify(at)}`, (d) => { d.scene.objects[0].at = at; });
  }
  for (const turn of [-36000, 36000, -36001, 36001, '90']) {
    addSibling(`object.turn = ${JSON.stringify(turn)}`, (d) => { d.scene.objects[0].turn = turn; });
  }

  // material keys
  for (const key of GAME_RULES.materialKeys) {
    for (const val of [null, true, 'str', {}]) {
      addSibling(`material.${key} = ${JSON.stringify(val)}`, (d) => { d.materials['robot.glb'].Shell[key] = val; });
    }
    addSibling(`material omit ${key}`, (d) => { delete d.materials['robot.glb'].Shell[key]; });
  }
  addSibling('material unknown sibling', (d) => { d.materials['robot.glb'].Shell.__unknown = 1; });
  addSibling('material bad model key', (d) => { d.materials['bad.txt'] = {}; });
  addSibling('material null model group', (d) => { d.materials['robot.glb'] = null; });
  addSibling('material bad mat name newline', (d) => { d.materials['robot.glb']['bad\nname'] = {}; });
  for (const c of [[0, 0, 0], [1, 1, 1, 1], [1, 1], [1, 1, 1, 1, 1], [-0.1, 0, 0], [0, 1.1, 0]]) {
    addSibling(`material.colour = ${JSON.stringify(c)}`, (d) => { d.materials['robot.glb'].Shell.colour = c; });
  }
  for (const r of [0, 1, -0.01, 1.01]) addSibling(`material.roughness = ${r}`, (d) => { d.materials['robot.glb'].Shell.roughness = r; });
  for (const m of [0, 1, -0.01, 1.01]) addSibling(`material.metallic = ${m}`, (d) => { d.materials['robot.glb'].Shell.metallic = m; });
  for (const g of [[0, 0, 0], [65504, 0, 0], [-1, 0, 0], [65505, 0, 0]]) addSibling(`material.glow = ${JSON.stringify(g)}`, (d) => { d.materials['robot.glb'].Shell.glow = g; });
  for (const w of ['automatic', 'sealed', 'porous', 'foliage', 'wet', '', 1]) addSibling(`material.wetting = ${JSON.stringify(w)}`, (d) => { d.materials['robot.glb'].Shell.wetting = w; });

  // text keys
  for (const key of GAME_RULES.textKeys) {
    for (const val of [null, true, {}]) {
      addSibling(`text.${key} = ${JSON.stringify(val)}`, (d) => { d.text[0][key] = val; });
    }
    addSibling(`text omit ${key}`, (d) => { delete d.text[0][key]; });
  }
  addSibling('text unknown sibling', (d) => { d.text[0].__unknown = 1; });
  for (const w of ['ok', '', 'a\nb', 'a\tb']) addSibling(`text.words = ${JSON.stringify(w)}`, (d) => { d.text[0].words = w; });
  for (const a of [[0, 0], [10000, 10000], [-1, 0], [0, 10001], [1]]) addSibling(`text.at = ${JSON.stringify(a)}`, (d) => { d.text[0].at = a; });
  for (const s of [4, 400, 3.9, 401]) addSibling(`text.size = ${s}`, (d) => { d.text[0].size = s; });
  for (const wh of ['always', 'wide', 'narrow', 'mobile', '']) addSibling(`text.when = ${JSON.stringify(wh)}`, (d) => { d.text[0].when = wh; });

  // 100 additional seeded random mutations across nested paths
  for (let i = 0; i < 100; ++i) {
    const d = base();
    const target = pick(['root', 'player', 'scene', 'sun', 'object', 'material', 'text']);
    const val = pick(wrongValues);
    if (target === 'root') d[pick([...GAME_RULES.topKeys, 'rogue'])] = val;
    else if (target === 'player') d.player[pick([...GAME_RULES.playerKeys, 'rogue'])] = val;
    else if (target === 'scene') d.scene[pick([...GAME_RULES.sceneKeys, 'rogue'])] = val;
    else if (target === 'sun') d.scene.sun[pick([...GAME_RULES.sunKeys, 'rogue'])] = val;
    else if (target === 'object') d.scene.objects[0][pick([...GAME_RULES.objectKeys, 'rogue'])] = val;
    else if (target === 'material') d.materials['robot.glb'].Shell[pick([...GAME_RULES.materialKeys, 'rogue'])] = val;
    else d.text[0][pick([...GAME_RULES.textKeys, 'rogue'])] = val;
    cases.push([`seeded#${i} (${target})`, d]);
  }
  return cases;
}

function checkSchemaValidatorAgreement(dir, schema, cases, rules = GAME_RULES) {
  const mismatches = [];
  for (const [label, doc] of cases) {
    const schemaOk = validateSchema(doc, schema).length === 0;
    writeFileSync(join(dir, 'game.json'), JSON.stringify(doc));
    let validatorOk = true;
    try { readGame(dir, rules); } catch { validatorOk = false; }
    if (schemaOk !== validatorOk) {
      mismatches.push(`${label}: schema=${schemaOk}, validator=${validatorOk}`);
    }
  }
  return mismatches;
}

test('game.schema.json and readGame() agree on 250+ generated mutations, and drift is caught in both directions (I5/I6/m-b)', async (t) => {
  assert.deepEqual(gameSchema, buildGameSchema(), 'template/game.schema.json drifted from buildGameSchema()');
  const templateGame = JSON.parse(readFileSync(join(template, 'game.json'), 'utf8'));
  assert.equal(templateGame.$schema, './game.schema.json');
  assert.deepEqual(validateSchema(templateGame, gameSchema), []);

  // Verify import.mjs draws every key allow-list directly from GAME_RULES (no duplicated literal lists).
  const importSrc = readFileSync(join(here, 'import.mjs'), 'utf8');
  for (const listName of ['topKeys', 'playerKeys', 'sceneKeys', 'sunKeys', 'objectKeys', 'materialKeys', 'textKeys']) {
    assert(importSrc.includes(`R.${listName}`), `import.mjs must read ${listName} from GAME_RULES`);
  }
  assert(!/only\([^,]+,\s*[^,]+,\s*\[/.test(importSrc), 'import.mjs must not hardcode literal key arrays in only()');

  const dir = temporary(t);
  const cases = generateGameMutations();
  assert(cases.length >= 250, `Expected >= 250 generated mutations, got ${cases.length}`);
  const mismatches = checkSchemaValidatorAgreement(dir, gameSchema, cases);
  assert.deepEqual(mismatches, [], `Schema vs validator drift:\n${mismatches.join('\n')}`);

  // Negative meta-test direction 1: adding a key to only the schema MUST make the agreement check fail.
  const driftedSchema = structuredClone(gameSchema);
  driftedSchema.properties.driftOnly = { type: 'number' };
  const driftCases = [...cases, ['drift-only key', { player: { model: 'robot.glb' }, driftOnly: 1 }]];
  const driftMismatches = checkSchemaValidatorAgreement(dir, driftedSchema, driftCases);
  assert(driftMismatches.length > 0, 'Agreement test must FAIL when a key is added to only the schema');

  // Negative meta-test direction 2 (I5 + m-b): patch a real copy of import.mjs using
  // `R.sceneKeys.concat('fog')` (bypassing any regex!) and run the REAL validator against `cases`!
  const driftedDir = temporary(t);
  const patchedImport = importSrc
    .replaceAll("'../../raysynapse/animation/model.mjs'", JSON.stringify(pathToFileURL(join(root, 'raysynapse/animation/model.mjs')).href))
    .replaceAll("'../../raysynapse/animation/level.mjs'", JSON.stringify(pathToFileURL(join(root, 'raysynapse/animation/level.mjs')).href))
    .replaceAll("'../../raysynapse/assets/cluster-pack.mjs'", JSON.stringify(pathToFileURL(join(root, 'raysynapse/assets/cluster-pack.mjs')).href))
    .replaceAll("'./errors.mjs'", JSON.stringify(pathToFileURL(join(here, 'errors.mjs')).href))
    .replaceAll("'./game-schema.mjs'", JSON.stringify(pathToFileURL(join(here, 'game-schema.mjs')).href))
    .replace('R.sceneKeys', "R.sceneKeys.concat('fog')");
  assert(patchedImport.includes("R.sceneKeys.concat('fog')"));
  const patchedPath = join(driftedDir, 'import-drifted.mjs');
  writeFileSync(patchedPath, patchedImport, 'utf8');
  const { readGame: driftedReadGame } = await import(pathToFileURL(patchedPath).href);
  const realDriftMismatches = [];
  for (const [label, doc] of cases) {
    const schemaOk = validateSchema(doc, gameSchema).length === 0;
    writeFileSync(join(dir, 'game.json'), JSON.stringify(doc));
    let validatorOk = true;
    try { driftedReadGame(dir); } catch { validatorOk = false; }
    if (schemaOk !== validatorOk) realDriftMismatches.push(`${label}: schema=${schemaOk}, validator=${validatorOk}`);
  }
  assert(
    realDriftMismatches.some((m) => m.includes('fog') && m.includes('schema=false, validator=true')),
    `Real drifted import.mjs (R.sceneKeys.concat('fog')) MUST fail agreement check: ${realDriftMismatches}`,
  );
});

// ---------- Problem codes, M5 (RS_PROBLEM), M6 (Slang caret identifier) ----------

test('problem codes are unique, every code in source is registered, and docs/errors.md matches', () => {
  const keys = Object.keys(CODES);
  assert.equal(new Set(keys).size, keys.length);
  for (const code of keys) {
    assert.match(code, /^RS-[A-Z0-9]+(?:-[A-Z0-9]+)*$/);
    assert(CODES[code].cause && CODES[code].fix && CODES[code].category, code);
  }
  const scanDirs = [join(root, 'examples/starter'), join(root, 'packages/create-raysynapse'), join(root, 'tools/dev.mjs')];
  const used = new Set();
  const visit = (p) => {
    if (!existsSync(p)) return;
    if (!statSync(p).isDirectory()) {
      if ((p.endsWith('.mjs') || p.endsWith('.js')) && !p.endsWith('.test.mjs')) {
        const text = readFileSync(p, 'utf8');
        for (const [, code] of text.matchAll(/\b(RS-[A-Z0-9]+(?:-[A-Z0-9]+)*)\b/g)) used.add(code);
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

test('parseBuildProblems parses structured RS_PROBLEM (M5), Slang caret identifier (M6) and compiler errors', () => {
  const project = 'D:/game';

  // Structured RS_PROBLEM from import.mjs/publish.mjs
  const structured = parseBuildProblems(
    'models/junk.glb could not be imported.\n' +
    'RS_PROBLEM ' + JSON.stringify({
      code: 'RS-IMPORT-MODEL-INVALID',
      stage: 'import',
      file: 'models/junk.glb',
      message: 'models/junk.glb is damaged or is not a valid glTF Binary (.glb) file.',
      fix: 'Export it again as glTF Binary (.glb), or move the file out of models/ to build without it.',
    }) + '\n',
    project,
  );
  assert.equal(structured.stage, 'import');
  assert.equal(structured.problems[0].code, 'RS-IMPORT-MODEL-INVALID');
  assert(!structured.problems[0].message.includes('Unexpected token'));
  assert(structured.problems[0].fix.includes('Export it again'));

  // Slang caret line identifier is preserved in message.
  const slang = parseBuildProblems(
    'error[E30015]: undefined identifier\n' +
    '  --> D:/game/shaders/toon.slang:13:22\n' +
    '   |\n' +
    '13 |     float x = flor(a);\n' +
    '   |               ^^^^ undefined identifier \'flor\'\n',
    project,
  );
  assert.equal(slang.stage, 'build');
  assert.equal(slang.problems[0].code, 'RS-BUILD-SHADER');
  assert.equal(slang.problems[0].line, 13);
  assert.equal(slang.problems[0].column, 22);
  assert.equal(slang.problems[0].message, "error[E30015]: undefined identifier 'flor'", `Slang message should not repeat phrase: ${slang.problems[0].message}`);

  const msvc = parseBuildProblems('D:\\game\\main.cpp(70,12): error C2065: \'oops\': undeclared identifier\n', project);
  assert.equal(msvc.problems[0].code, 'RS-BUILD-CPP');
  assert.equal(msvc.problems[0].line, 70);

  const clang = parseBuildProblems('D:/game/main.cpp:42:5: error: use of undeclared identifier \'oops\'\n', project);
  assert.equal(clang.problems[0].code, 'RS-BUILD-CPP');
  assert.equal(clang.problems[0].line, 42);
});

test('parseBuildProblems ignores GCC/Slang warning arrows, reports Ninja FAILED assertion as primary with safe path, and preserves real Slang errors', () => {
  const project = 'D:/game';

  // 1. Regression: unrelated GCC + Slang warning arrows before a Ninja FAILED subcommand assertion.
  const ninjaAbort = parseBuildProblems(
    '[1/3] Compiling shader shaders/toon.slang\n' +
    'warning[E30081]: implicit conversion may hide error value\n' +
    '  --> D:/game/shaders/toon.slang:8:12\n' +
    '   |\n' +
    ' 8 |     int x = a;\n' +
    '   |             ^ implicit conversion\n' +
    '[2/3] Compiling CXX object main.cpp.obj\n' +
    'D:/game/main.cpp:12:5: warning: unused variable \'error\' [-Wunused-variable]\n' +
    '   12 |     int error = 0;\n' +
    '      |         ^~~~~\n' +
    '[3/3] Importing models/prop.glb\n' +
    'FAILED: [code=3221226505] imports/prop.pack\n' +
    'C:\\WINDOWS\\system32\\cmd.exe /C "cd /D D:\\game\\out\\windows && C:\\Program Files\\nodejs\\node.exe import.mjs"\n' +
    'models/prop.glb imported, 1 draw\n' +
    'Assertion failed: !(handle->flags & UV_HANDLE_CLOSING), file src\\win\\async.c, line 94\n' +
    'ninja: build stopped: subcommand failed.\n',
    project,
  );
  assert.equal(ninjaAbort.stage, 'build');
  assert.equal(ninjaAbort.problems.length, 1);
  assert.equal(ninjaAbort.problems[0].code, 'RS-BUILD-FAILED');
  assert.equal(ninjaAbort.problems[0].file, 'imports/prop.pack');
  assert.equal(ninjaAbort.problems[0].line, undefined);
  assert(ninjaAbort.problems[0].message.includes('3221226505'), ninjaAbort.problems[0].message);
  assert(
    ninjaAbort.problems[0].message.includes('Assertion failed: !(handle->flags & UV_HANDLE_CLOSING), file src\\win\\async.c, line 94'),
    ninjaAbort.problems[0].message,
  );
  assert(!ninjaAbort.problems[0].message.includes('toon.slang'), ninjaAbort.problems[0].message);
  assert(ninjaAbort.problems[0].message.length <= MAX_MESSAGE_CHARS);
  assert(ninjaAbort.problems[0].fix && ninjaAbort.problems[0].fix.length <= MAX_MESSAGE_CHARS);
  assertCliSchema({
    ok: false, command: 'build', target: 'windows', stage: ninjaAbort.stage,
    folder: 'D:/game/out/windows', player: 'D:/game/out/windows/player', durationMs: 500,
    dropped: ninjaAbort.dropped, problems: ninjaAbort.problems,
  }, 'ninja FAILED assertion build output');

  // 2. Direct FAILED: [code=3221226505] artifact immediately followed by Assertion failed (no echoed command line).
  const directAbort = parseBuildProblems(
    'warning 30081: unused binding\n' +
    '  --> shaders/toon.slang:4:5\n' +
    '   |\n' +
    ' 4 | Texture2D unused;\n' +
    '   |           ^^^^^^\n' +
    'FAILED: [code=3221226505] artifact\n' +
    'Assertion failed: !(handle->flags & UV_HANDLE_CLOSING), file src\\win\\async.c, line 94\n' +
    'ninja: build stopped: subcommand failed.\n',
    project,
  );
  assert.equal(directAbort.problems[0].code, 'RS-BUILD-FAILED');
  assert.equal(directAbort.problems[0].file, 'artifact');
  assert(directAbort.problems[0].message.includes('3221226505'));
  assert(directAbort.problems[0].message.includes('UV_HANDLE_CLOSING'));

  // 3. Real Slang error and caret span are preserved even after Slang/GCC warnings and before a note arrow.
  const mixedSlang = parseBuildProblems(
    'D:/game/main.cpp:5:1: warning: unused parameter\n' +
    'warning[E30081]: implicit conversion\n' +
    '  --> D:/game/shaders/toon.slang:4:5\n' +
    '   |\n' +
    ' 4 |     int w = a;\n' +
    '   |             ^ implicit conversion\n' +
    'error[E30015]: undefined identifier\n' +
    '  --> D:/game/shaders/toon.slang:13:22\n' +
    '   |\n' +
    '13 |     float x = flor(a);\n' +
    '   |               ^^^^ undefined identifier \'flor\'\n' +
    'note: see previous declaration\n' +
    '  --> D:/game/shaders/toon.slang:2:1\n',
    project,
  );
  assert.equal(mixedSlang.stage, 'build');
  assert.equal(mixedSlang.problems.length, 1);
  assert.equal(mixedSlang.problems[0].code, 'RS-BUILD-SHADER');
  assert.equal(mixedSlang.problems[0].line, 13);
  assert.equal(mixedSlang.problems[0].column, 22);
  assert.equal(mixedSlang.problems[0].message, "error[E30015]: undefined identifier 'flor'");

  // 4. Standalone Slang and GCC warnings (even containing the word "error") never mislabel as RS-BUILD-SHADER/CPP.
  const warningsOnly = parseBuildProblems(
    'warning[E30081]: potential error in unused branch\n' +
    '  --> D:/game/shaders/toon.slang:8:12\n' +
    '   |\n' +
    ' 8 |     int x = a;\n' +
    '   |             ^ potential error\n' +
    'D:/game/main.cpp:12:5: warning: unused variable \'error\' [-Wunused-variable]\n' +
    '   12 |     int error = 0;\n' +
    '      |         ^~~~~\n',
    project,
  );
  assert.equal(warningsOnly.stage, 'build');
  assert.equal(warningsOnly.problems.length, 1);
  assert.equal(warningsOnly.problems[0].code, 'RS-BUILD-FAILED');
  assert.equal(warningsOnly.problems[0].file, undefined);
  assert.equal(warningsOnly.problems[0].message, 'The build failed. Read the build log for details.');

  // 5. Unsafe traversal, external absolute, and unbounded artifact paths are never emitted in file or unbounded payload.
  for (const unsafeTarget of ['../../outside.pack', 'C:/Windows/System32/tool.exe', '\\\\server\\share\\x.pack', 'a/'.repeat(200) + 'x.pack']) {
    const res = parseBuildProblems(
      `FAILED: [code=3221226505] ${unsafeTarget}\n` +
      `Assertion failed: ${'x'.repeat(600)}\n` +
      'ninja: build stopped: subcommand failed.\n',
      project,
    );
    assert.equal(res.problems[0].code, 'RS-BUILD-FAILED');
    assert.equal(res.problems[0].file, undefined, `unsafe target leaked: ${unsafeTarget}`);
    assert(res.problems[0].message.includes('3221226505'));
    assert(res.problems[0].message.length <= MAX_MESSAGE_CHARS);
  }
});

// ---------- AGENTS.md, CLAUDE.md, gitignore & dist cleanliness ----------

test('AGENTS.md <= 120 lines, zero WebGL mentions (M10), runnable hints (M4), gitignore & clean dist/', (t) => {
  const agents = readFileSync(join(template, 'AGENTS.md'), 'utf8').replaceAll('\r\n', '\n');
  const docsAgents = readFileSync(join(root, 'docs/agent-json.md'), 'utf8');
  const lines = agents.trimEnd().split('\n').length;
  assert(lines <= 120, `template/AGENTS.md has ${lines} lines (limit 120)`);
  assert(agents.includes('<!-- raysynapse:managed:start -->') && agents.includes('<!-- raysynapse:managed:end -->'));
  assert(agents.includes('<!-- raysynapse:digest:start -->') && agents.includes('<!-- raysynapse:digest:end -->'));
  // Coordinate conventions and stick quantisation documented in both
  assert(agents.includes('foot point') && agents.includes('-Z'), 'AGENTS.md missing coordinate notes');
  assert(docsAgents.includes('foot point') && docsAgents.includes('0.25'), 'docs/agent-json.md missing coordinate/stick notes');
  // No WebGL mentions anywhere in AGENTS.md, docs/agent-json.md or docs/agents.md
  assert(!/webgl/i.test(agents), 'template/AGENTS.md must not mention WebGL (M10)');
  for (const guide of [docsAgents, readFileSync(join(root, 'docs/agents.md'), 'utf8')]) assert(!/webgl/i.test(guide), 'The agent guides must not mention WebGL (M10)');

  // gitignore includes node_modules/, fix hints work across PowerShell/Bash/cmd and pin Playwright
  const gitignore = readFileSync(join(template, 'gitignore'), 'utf8');
  assert(gitignore.includes('node_modules/'), 'template/gitignore missing node_modules/');
  const emWin = emscriptenInstallFix('win32');
  assert(emWin.includes('cd emsdk;') && emWin.includes('./emsdk.bat') && emWin.includes('$env:EMSDK'), emWin);
  assert(emscriptenInstallFix('linux').includes('cd emsdk;') && emscriptenInstallFix('linux').includes('./emsdk'));
  const pwFix = playwrightInstallFix('chromium-1259');
  assert(pwFix.includes('out/tools/playwright') && pwFix.includes('playwright-core@1.66.0') && !pwFix.includes('&&'), pwFix);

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
});

// ---------- Validate every success shape and gameState against cli-output.schema.json ----------

test('cli-output.schema.json validates complete success shapes for every command and gameState', () => {
  const successFixtures = [
    ['check --all success', {
      ok: true, command: 'check', project: 'D:/g', targets: ['windows', 'web'],
      players: {
        windows: { ok: true, stage: null, frames: 60, medianMs: 1.2, worstMs: 5.5, adapter: 'RTX 4090', screenshot: 'D:/g/out/check/windows.png', state: 'D:/g/out/check/windows.state.json', durationMs: 2500, dropped: 0, problems: [] },
        web: { ok: true, stage: null, frames: 60, medianMs: 2.1, worstMs: 7.4, adapter: 'nvidia ada', screenshot: 'D:/g/out/check/web.png', state: 'D:/g/out/check/web.state.json', durationMs: 3500, dropped: 0, problems: [] },
      },
      comparison: { ok: true, size: { width: 1280, height: 720 }, threshold: 2, maxPercent: 0.5, differingPixels: 0, percent: 0, meanDiff: 0, maxDiff: 0, bbox: null, diffImage: 'D:/g/out/check/diff.png' },
      dropped: 0, problems: [],
    }],
    ['shot success', {
      ok: true, command: 'shot', project: 'D:/g', target: 'windows', stage: null, outDir: 'D:/g/out/shots/run1',
      deletedRuns: ['D:/g/out/shots/windows-1000000001-123'], frames: 122, medianMs: 1.3, worstMs: 6.1, adapter: 'RTX 4090',
      shots: [{ name: 'start', frame: 1, screenshot: 'D:/g/out/shots/run1/start.png', state: 'D:/g/out/shots/run1/start.json' }],
      dropped: 0, problems: [],
    }],
    ['build success', {
      ok: true, command: 'build', target: 'windows', folder: 'D:/g/out/windows', player: 'D:/g/out/windows/player',
      program: 'D:/g/out/windows/player/playtest.exe', durationMs: 1800, dropped: 0, problems: [],
    }],
    ['package success', {
      ok: true, command: 'package', title: 'My Game',
      outputs: {
        windows: { folder: 'D:/g/dist/windows', program: 'D:/g/dist/windows/MyGame.exe', archive: 'D:/g/dist/MyGame-windows.zip', bytes: 12345, unlistedNotices: [] },
        web: { folder: 'D:/g/dist/web', archive: 'D:/g/dist/MyGame-web.zip', bytes: 23456, unlistedNotices: [] },
      },
      problems: [],
    }],
    ['run ready', {
      ok: true, command: 'run', event: 'ready', target: 'web', url: 'http://127.0.0.1:8080/', port: 8080,
      player: 'D:/g/out/web/player', pid: 1234, stop: 'Send SIGINT', problems: [],
    }],
    ['help json', { ok: true, command: 'help', usage: './dev ...', problems: [] }],
    ['internal error', {
      ok: false, command: 'shot', stage: 'run', log: 'D:/g/out/err.log',
      problems: [{ code: 'RS-INTERNAL', stage: 'run', message: 'EEXIST: file already exists' }],
    }],
  ];
  for (const [label, doc] of successFixtures) assertCliSchema(doc, label);

  // For every command, ok:false must include a non-empty top-level problems array with a valid RS-* code.
  // Negative control: ok:false with empty top-level problems must be rejected by cli-output.schema.json.
  const emptyProblemFailures = [
    ['check ok:false empty problems', {
      ok: false, command: 'check', project: 'D:/g', targets: ['windows'],
      players: {
        windows: { ok: false, stage: 'build', frames: 0, medianMs: 0, worstMs: 0, adapter: '', screenshot: null, state: null, durationMs: 100, problems: [{ code: 'RS-BUILD-CPP', stage: 'build', message: 'err' }] },
      },
      problems: [],
    }],
    ['shot ok:false empty problems', {
      ok: false, command: 'shot', project: 'D:/g', target: 'windows', stage: 'run', outDir: 'D:/g/out',
      frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [], problems: [],
    }],
    ['build ok:false empty problems', {
      ok: false, command: 'build', target: 'windows', folder: 'D:/g/out', player: 'D:/g/out/player',
      durationMs: 100, problems: [],
    }],
    ['compare ok:false empty problems', {
      ok: false, command: 'compare', a: 'a.png', b: 'b.png', size: null, threshold: 2, maxPercent: 0.5,
      totalPixels: 0, differingPixels: 0, percent: null, meanDiff: null, maxDiff: null, bbox: null, diffImage: null,
      problems: [],
    }],
  ];
  for (const [label, badDoc] of emptyProblemFailures) {
    const errs = validateSchema(badDoc, cliSchema);
    assert(errs.length > 0, `N1 negative control failed: ${label} must be rejected by cli-output.schema.json`);
  }

  // Validate gameState definition directly
  const stateSchema = { $defs: cliSchema.$defs, $ref: '#/$defs/gameState' };
  const sampleState = {
    frame: 121, elapsedSeconds: 2.01666667, quality: 'high', locale: 'en-US',
    rendering: { cascades: 4, autoExposure: true, ambientOcclusion: true, contactShadows: true, contactLamps: 0, rayShadows: false, rayShadowsReason: '', screenReflections: true, reflectionTechnique: 'screen', reflectionPlane: null, reflectionProbe: false, roughFallback: false, movingMirror: false, glassFallback: false, plainLobes: false, scatterMode: 'none', focusBlur: 'none', bounceLight: 'probes', geometry: 'off', geometryReason: '', culling: 'occlusion', cullingReason: '', receiverHistory: false, splitCoverage: false, solidFallback: false, radialCoverage: false, recovering: false, historyFrames: 120, fog: true, openSky: 'off', openSkyReason: '', cloudsComing: false, weather: { drops: 0, sheltered: false, reason: '' }, textureFormats: 'srgb8', images: { streaming: 0, waiting: 0, failed: 0, error: '' }, temporal: 'stock', temporalCoverage: 'none', internalSize: { width: 1280, height: 720 }, imageBytes: 224395264 },
    renderSize: { width: 1280, height: 720 },
    camera: { eye: [0, 2.1, -3.8], direction: [0, -0.285227, -0.95846], fovY: 0.75, aspect: 1.77777778, near: 0.05, far: 120 },
    stats: { draws: 7, triangles: 4216, opaqueCalls: 7, opaqueTriangles: 4216, transparentCalls: 0, transparentTriangles: 0, instances: 7 },
    lights: { sky: [0.3, 0.45, 0.7], sun: { direction: [0.415, 0.83, 0.373], radiance: [3.4, 3.1, 2.7] }, localCount: 0 },
    level: null,
    objects: [
      { handle: '0:0', name: 'ground', model: 'ground', position: [0, 0, 0], yaw: 0, scale: [1, 1, 1], visible: true, clip: null, graphState: null },
      { handle: '1:0', name: 'player', model: 'robot.pack', position: [0, 0, -8], yaw: 3.14159265, scale: [0.7619, 0.7619, 0.7619], visible: true, clip: null, graphState: 'move' },
    ],
    hud: { hostOverlay: true, problemChannel: true, lines: ['Hello!', 'WASD move'] },
    game: { score: 3 },
  };
  sampleState.rendering.upscale = { active: 'Off', reason: 'Using the requested technique', detail: '', mode: 'Off', technique: 'Automatic',
    width: 0, height: 0, outputWidth: 0, outputHeight: 0, heldLastPicture: false };
  assert.deepEqual(validateSchema(sampleState, stateSchema), []);
  for (const field of Object.keys(sampleState.rendering.upscale)) {
    const invalid = structuredClone(sampleState);
    delete invalid.rendering.upscale[field];
    assert(validateSchema(invalid, stateSchema).length, 'require rendering.upscale.' + field);
  }
  for (const [field, value] of [['width', -1], ['height', 0.5], ['active', 1], ['heldLastPicture', 'false']]) {
    const invalid = structuredClone(sampleState);
    invalid.rendering.upscale[field] = value;
    assert(validateSchema(invalid, stateSchema).length, 'reject invalid rendering.upscale.' + field);
  }
  sampleState.rendering.temporal = 'single';
  sampleState.rendering.internalSize = { width: 0, height: 0 };
  assert.deepEqual(validateSchema(sampleState, stateSchema), [], 'loading HUD before the first scene draw');
  sampleState.rendering.internalSize.height = 720;
  assert(validateSchema(sampleState, stateSchema).length, 'reject a partially empty scene viewport');
  sampleState.rendering.temporal = 'shared';
  sampleState.rendering.internalSize = { width: 858, height: 483 };
  assert.deepEqual(validateSchema(sampleState, stateSchema), []);
  sampleState.rendering.temporal = 'supersampled';
  sampleState.rendering.temporalCoverage = 'unknown';
  assert(validateSchema(sampleState, stateSchema).length, 'reject an unknown temporal coverage source');
  for (const coverage of ['estimated', 'samples']) {
    sampleState.rendering.temporalCoverage = coverage;
    assert.deepEqual(validateSchema(sampleState, stateSchema), []);
  }
  for (const field of ['screenReflections', 'reflectionProbe', 'roughFallback', 'movingMirror', 'glassFallback', 'plainLobes', 'receiverHistory', 'splitCoverage', 'solidFallback', 'radialCoverage', 'recovering']) {
    const { [field]: flag, ...rest } = sampleState.rendering;
    assert.equal(typeof flag, 'boolean');
    assert(validateSchema({ ...sampleState, rendering: rest }, stateSchema).length, 'require ' + field);
  }
  assert(validateSchema({ ...sampleState, rendering: { ...sampleState.rendering, historyFrames: -1 } }, stateSchema).length, 'reject a negative history age');
  for (const mode of ['edge', 'blur', 'none']) {
    sampleState.rendering.scatterMode = mode;
    assert.deepEqual(validateSchema(sampleState, stateSchema), []);
  }
  assert(validateSchema({ ...sampleState, rendering: { ...sampleState.rendering, scatterMode: 'soft' } }, stateSchema).length, 'reject an unknown way to spread light');
  for (const focusBlur of ['compact', 'layered', 'none']) assert.deepEqual(validateSchema({ ...sampleState, rendering: { ...sampleState.rendering, focusBlur } }, stateSchema), []);
  assert(validateSchema({ ...sampleState, rendering: { ...sampleState.rendering, focusBlur: 'gaussian' } }, stateSchema).length, 'reject an unknown focus blur');
  const { scatterMode, ...noScatter } = sampleState.rendering;
  assert(validateSchema({ ...sampleState, rendering: noScatter }, stateSchema).length, 'require the way skin drew');
  for (const geometry of ['levels', 'clusters']) assert.deepEqual(validateSchema({ ...sampleState, rendering: { ...sampleState.rendering, geometry } }, stateSchema), []);
  assert(validateSchema({ ...sampleState, rendering: { ...sampleState.rendering, geometry: 'nanite' } }, stateSchema).length, 'reject an unknown way to draw static models');
  for (const technique of ['off', 'surface', 'rayTraced', 'probes', 'hardwareProbes']) {
    sampleState.rendering.bounceLight = technique;
    assert.deepEqual(validateSchema(sampleState, stateSchema), []);
  }
  assert(validateSchema({ ...sampleState, rendering: { ...sampleState.rendering, bounceLight: 'shared' } }, stateSchema).length, 'reject a request in the bounce light field');
  const { bounceLight, ...noBounce } = sampleState.rendering;
  assert(validateSchema({ ...sampleState, rendering: noBounce }, stateSchema).length, 'require the bounce light technique');
  for (const technique of ['off', 'screen']) {
    sampleState.rendering.reflectionTechnique = technique;
    assert.deepEqual(validateSchema(sampleState, stateSchema), []);
  }
  sampleState.rendering.reflectionTechnique = 'planar';
  for (const plane of [0, 7]) {
    sampleState.rendering.reflectionPlane = plane;
    assert.deepEqual(validateSchema(sampleState, stateSchema), []);
  }
  for (const plane of [null, -1, 1.5, 4294967295]) {
    sampleState.rendering.reflectionPlane = plane;
    assert(validateSchema(sampleState, stateSchema).length, 'reject a missing or invalid plane index');
  }
  sampleState.rendering.reflectionTechnique = 'screen';
  sampleState.rendering.reflectionPlane = 0;
  assert(validateSchema(sampleState, stateSchema).length, 'screen did not use a plane');
  delete sampleState.rendering.reflectionPlane;
  assert(validateSchema(sampleState, stateSchema).length, 'require the reflection plane field');
  sampleState.rendering.reflectionPlane = null;
  delete sampleState.rendering.reflectionTechnique;
  assert(validateSchema(sampleState, stateSchema).length, 'require the active reflection technique');
  sampleState.rendering.reflectionTechnique = 'automatic';
  assert(validateSchema(sampleState, stateSchema).length, 'reject a request in the active technique field');
  sampleState.rendering.reflectionTechnique = 'screen';
  sampleState.rendering.temporal = 'unknown';
  assert(validateSchema(sampleState, stateSchema).length, 'reject an unknown temporal technique');
  sampleState.rendering.temporal = 'stock';
  delete sampleState.rendering.fog;
  assert(validateSchema(sampleState, stateSchema).length, 'rendering.fog is required even when disabled');
});

// ---------- RS-INTERNAL, project lock, cwd relative paths, doctor & CLI commands ----------

test('CLI commands emit valid JSON on all paths including RS-INTERNAL (I2), RS-CLI-BUSY (I5), cwd paths (M2) and doctor (M3)', async (t) => {
  const work = temporary(t);
  const project = join(work, 'my-agent-game');

  // 1. ./dev new --json
  const created = spawnSync(process.execPath, [join(root, 'tools/dev.mjs'), 'new', project, '--json'], { encoding: 'utf8' });
  assert.equal(created.status, 0, created.stderr);
  const newJson = JSON.parse(created.stdout);
  assertCliSchema(newJson, 'new --json');
  assert.equal(newJson.ok, true);
  assert.equal(newJson.project, resolve(project));

  const refused = spawnSync(process.execPath, [join(root, 'tools/dev.mjs'), 'new', project, '--json'], { encoding: 'utf8' });
  assert.equal(refused.status, 1);
  assertCliSchema(JSON.parse(refused.stdout), 'new refused --json');

  const dev = (args, opts = {}) => spawnSync(process.execPath, [join(project, 'dev.mjs'), ...args], { cwd: project, encoding: 'utf8', ...opts });

  // 2. ./dev list --json
  const listed = dev(['list', '--json']);
  assert.equal(listed.status, 0, listed.stderr);
  assertCliSchema(JSON.parse(listed.stdout), 'list --json');

  // 3. ./dev doctor --json (readyPlayers, defaultPlayer, requiredFor, Slang auto-download ok)
  const doc = dev(['doctor', '--json']);
  const docJson = JSON.parse(doc.stdout);
  assertCliSchema(docJson, 'doctor --json');
  assert.equal(doc.status, docJson.ok ? 0 : 1);
  assert(Array.isArray(docJson.readyPlayers));
  assert.equal(docJson.ok, docJson.readyPlayers.includes(docJson.defaultPlayer));
  assert.equal(docJson.checks.slang.ok, true, 'auto-download Slang should report ok: true');

  // 4. Relative paths resolve against process.cwd() from a subdirectory.
  const sub = join(project, 'shaders');
  const relScript = join(sub, 'local-script.json');
  writeFileSync(relScript, '[{"hold":"invalidKey","seconds":1}]');
  const fromSub = dev(['shot', '--input', 'local-script.json', '--json'], { cwd: sub });
  assert.equal(fromSub.status, 1);
  const fromSubJson = JSON.parse(fromSub.stdout);
  assertCliSchema(fromSubJson, 'shot from subdir --json');
  // Proves local-script.json was found in cwd (shaders/) and parsed (RS-SHOT-SCRIPT-INVALID, not RS-SHOT-SCRIPT-READ).
  assert.equal(fromSubJson.problems[0].code, 'RS-SHOT-SCRIPT-INVALID');

  // 5. Unexpected filesystem exceptions under --json produce one valid JSON with RS-INTERNAL + log.
  const a = join(work, 'a.png'), b = join(work, 'b.png');
  writeFileSync(a, encodePng(4, 4, solidPng(4, 4, [10, 20, 30, 255])));
  writeFileSync(b, encodePng(4, 4, solidPng(4, 4, [200, 20, 30, 255])));
  const badOut = dev(['compare', a, b, '--out', join(project, 'main.cpp', 'diff.png'), '--json']);
  assert.equal(badOut.status, 1);
  const badOutJson = JSON.parse(badOut.stdout);
  assertCliSchema(badOutJson, 'compare unexpected EEXIST --json');
  assert.equal(badOutJson.ok, false);
  assert.equal(badOutJson.problems[0].code, 'RS-INTERNAL');
  assert(badOutJson.log && existsSync(badOutJson.log), 'RS-INTERNAL must write a log file');

  // 6. Project lock blocks concurrent check with RS-CLI-BUSY naming the PID, and recovers stale dead-PID locks.
  const lock = acquireProjectLock(project, 'check');
  try {
    const busy = dev(['check', '--json']);
    assert.equal(busy.status, 1);
    const busyJson = JSON.parse(busy.stdout);
    assertCliSchema(busyJson, 'concurrent check RS-CLI-BUSY --json');
    assert.equal(busyJson.problems[0].code, 'RS-CLI-BUSY');
    assert(busyJson.problems[0].message.includes(String(process.pid)), `Must name holding PID: ${busyJson.problems[0].message}`);
  } finally {
    lock.release();
  }
  // Stale lock recovery: plant a lock with a nonexistent PID and confirm acquireProjectLock succeeds.
  mkdirSync(join(project, 'out'), { recursive: true });
  writeFileSync(join(project, 'out/.dev-check.lock'), JSON.stringify({ pid: 9999999, command: 'check' }));
  const recovered = acquireProjectLock(project, 'check');
  recovered.release();

  // 7. ./dev build --json and single-player ./dev check --json with bad game.json -> stage='import', non-empty top-level pointer problem
  const origGame = readFileSync(join(project, 'game.json'), 'utf8');
  writeFileSync(join(project, 'game.json'), JSON.stringify({ player: { model: 'robot.glb' }, badKey: 1 }));
  const badBuild = dev(['build', '--json']);
  assert.equal(badBuild.status, 1);
  const badBuildJson = JSON.parse(badBuild.stdout);
  assertCliSchema(badBuildJson, 'build bad game.json --json');
  assert.equal(badBuildJson.stage, 'import');
  assert.equal(badBuildJson.problems[0].code, 'RS-IMPORT-GAME-KEY');
  // The single player is this platform's default. Setup is checked before import, so a machine
  // without that player's tools (CI without Emscripten or a browser) stops at setup instead.
  const single = docJson.defaultPlayer;
  const badCheckSingle = dev(['check', `--${single}`, '--json']);
  assert.equal(badCheckSingle.status, 1);
  const badCheckSingleJson = JSON.parse(badCheckSingle.stdout);
  assertCliSchema(badCheckSingleJson, 'single-player check bad game.json --json');
  assert.equal(badCheckSingleJson.ok, false);
  const singlePlayer = badCheckSingleJson.players[single];
  if (singlePlayer.stage === 'setup') assert.equal(docJson.ready[single], false, 'setup failed for a player doctor reports ready');
  else assert.equal(singlePlayer.problems[0].code, 'RS-IMPORT-GAME-KEY');
  assert.equal(badCheckSingleJson.problems.length, 1, 'N1: failed single-player check must have non-empty top-level pointer problem');
  assert.equal(badCheckSingleJson.problems[0].code, singlePlayer.problems[0].code);
  assert(badCheckSingleJson.problems[0].message.includes(`players.${single}.problems`), badCheckSingleJson.problems[0].message);
  writeFileSync(join(project, 'game.json'), origGame);

  // 8. ./dev serve --json (missing dist/web -> error; then ready NDJSON line)
  const serveMissing = dev(['serve', '--port', '0', '--json']);
  assert.equal(serveMissing.status, 1);
  assertCliSchema(JSON.parse(serveMissing.stdout), 'serve missing --json');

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

  // 9. Unknown option -> exit 1 + RS-CLI-OPTION
  const badOpt = dev(['--not-a-flag', '--json']);
  assert.equal(badOpt.status, 1);
  const badOptJson = JSON.parse(badOpt.stdout);
  assertCliSchema(badOptJson, 'unknown option --json');
  assert.equal(badOptJson.problems[0].code, 'RS-CLI-OPTION');

  // 10. buildPlayer with textures='compressed' and hidden/empty Basis cache reports RS-BUILD-BASIS-CACHE with absolute path
  const emptyBasis = join(work, 'empty-basis');
  mkdirSync(emptyBasis, { recursive: true });
  const missingBasis = await buildPlayer(project, { root, pinned: false }, 'windows', {
    capture: true,
    textures: 'compressed',
    env: { ...process.env, RAYSYNAPSE_BASIS_DIR: emptyBasis },
  });
  assert.equal(missingBasis.ok, false);
  assert.equal(missingBasis.stage, 'setup');
  assert.equal(missingBasis.problems[0].code, 'RS-BUILD-BASIS-CACHE');
  assert(missingBasis.problems[0].fix.includes(resolve(root, 'raysynapse/assets/basis.mjs')));
  const absMsg = absoluteBasisMessage('Run "node raysynapse/assets/basis.mjs --fetch" first.', root);
  assert(absMsg.includes(resolve(root, 'raysynapse/assets/basis.mjs')) && !absMsg.includes('node raysynapse/assets/basis.mjs'));

  // 11. ./dev shot --all is refused cleanly with RS-CLI-TARGET (never silently runs Windows only)
  const shotAll = dev(['shot', '--all', '--input', '[{"shot":"a"}]', '--json']);
  assert.equal(shotAll.status, 1);
  const shotAllJson = JSON.parse(shotAll.stdout);
  assertCliSchema(shotAllJson, 'shot --all refused --json');
  assert.equal(shotAllJson.problems[0].code, 'RS-CLI-TARGET');

  // 12. pruneRunDirs keeps newest 5 sentinel-marked auto folders and never touches explicit --out folders even with matching prefix
  const pruneBase = join(work, 'prune-check');
  mkdirSync(join(pruneBase, 'explicit-user-out'), { recursive: true });
  mkdirSync(join(pruneBase, 'run-0001-mine'), { recursive: true }); // Matches prefix 'run-' but has no sentinel.
  for (let i = 1; i <= 8; ++i) {
    const autoDir = join(pruneBase, `run-100000000${i}-123`);
    mkdirSync(autoDir, { recursive: true });
    writeFileSync(join(autoDir, AUTO_RUN_SENTINEL), '');
  }
  const told = [], deleted = pruneRunDirs(pruneBase, 'run-', 5, (line) => told.push(line));
  assert.deepEqual(deleted.sort(), [1, 2, 3].map((i) => join(pruneBase, `run-100000000${i}-123`)), 'The deleted folders are returned');
  assert(deleted.every((folder) => told.some((line) => line.includes(folder))), 'The log names each deleted folder');
  assert.deepEqual(pruneRunDirs(pruneBase, 'run-', 5), []);
  const remaining = readdirSync(pruneBase).sort();
  assert(remaining.includes('explicit-user-out'), 'explicit --out directory must never be pruned');
  assert(remaining.includes('run-0001-mine'), 'M5: explicit --out matching run- prefix without sentinel must never be pruned');
  assert.equal(remaining.filter((n) => n.startsWith('run-10000000')).length, 5);
  assert(remaining.includes('run-1000000008-123') && !remaining.includes('run-1000000001-123'));

  // 13. --locale option parsing & validation
  assert.equal(parse(['check', '--locale', 'fr-FR', '--json'], 'win32').locale, 'fr-FR');
  assert.throws(() => parse(['check', '--locale', 'bad locale!'], 'win32'), (err) => err.code === 'RS-CLI-OPTION');

  assert.equal(parse(['check', '--all', '--frames', '30', '--json'], 'win32').frames, 30);
  assert.equal(parse(['measure', '--frames', '500000'], 'win32').frames, 500000);
  assert.equal(parse(['shot', '--input', 'tour.json', '--timeout', '86400'], 'win32').timeout, 86400);
  assert.throws(() => parse(['check', '--timeout', String(MAX_TIMEOUT + 1)], 'win32'), (err) => err.code === 'RS-CLI-OPTION');
});

// ---------- Upgrade refreshes game.schema.json for checkout-created games too ----------

const hasGit = spawnSync('git', ['--version']).status === 0;

test('upgrade --json updates AGENTS.md and unmodified game.schema.json for both pinned and checkout-created games (M11)', hasGit ? {} : { skip: 'git required' }, (t) => {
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

  // Case A: checkout-created game (has raysynapse.local.json, no .raysynapse/renderer-<old>)
  const { folder: localGame } = createProject(join(temporary(t), 'up-local'), { renderer: { repository: origin, revision: first }, local: origin });
  writeFileSync(join(localGame, 'AGENTS.md'), agentsV1 + 'My custom boss fight rule.\n');
  writeFileSync(join(localGame, 'CLAUDE.md'), 'Custom CLAUDE note\n');
  writeFileSync(join(localGame, 'game.schema.json'), '{"v":1}\n');

  const upLocal = spawnSync(process.execPath, [join(localGame, 'dev.mjs'), 'upgrade', 'main', '--json'], { cwd: localGame, encoding: 'utf8' });
  assert.equal(upLocal.status, 0, `stdout:\n${upLocal.stdout}\nstderr:\n${upLocal.stderr}`);
  const upLocalJson = JSON.parse(upLocal.stdout);
  assertCliSchema(upLocalJson, 'upgrade local checkout --json');
  assert.equal(upLocalJson.changed, true);
  assert.equal(upLocalJson.to, second);
  assert(readFileSync(join(localGame, 'AGENTS.md'), 'utf8').includes('# v2 instructions'));
  assert(readFileSync(join(localGame, 'AGENTS.md'), 'utf8').includes('My custom boss fight rule.'));
  assert.equal(readFileSync(join(localGame, 'game.schema.json'), 'utf8'), '{"v":2}\n', 'M11: unmodified game.schema.json must refresh for checkout-created games');
  assert.equal(upLocalJson.agentFiles.find((f) => f.file === 'game.schema.json')?.updated, true);
  assert.equal(readFileSync(join(localGame, 'CLAUDE.md'), 'utf8'), 'Custom CLAUDE note\n', 'User-edited CLAUDE.md must not be clobbered');
  assert.equal(upLocalJson.agentFiles.find((f) => f.file === 'CLAUDE.md')?.updated, false);
  assert(upLocalJson.templateChanges.length > 0, 'M11: templateChanges should be populated via git show');
});

// ---------- SIGINT under --json prints RS-CLI-INTERRUPTED JSON and exits 130 ----------

test('withSignalCleanup emits valid RS-CLI-INTERRUPTED JSON and exits 130 on SIGINT (N1)', () => {
  const script = `
    import { pathToFileURL } from 'node:url';
    const { withSignalCleanup } = await import(pathToFileURL(${JSON.stringify(join(root, 'examples/starter/run.mjs'))}).href);
    const { registerCleanup } = await import(pathToFileURL(${JSON.stringify(join(root, 'examples/starter/browser.mjs'))}).href);
    let cleaned = false;
    await withSignalCleanup(async () => {
      registerCleanup(() => { cleaned = true; });
      setTimeout(() => process.emit('SIGINT'), 30);
      await new Promise(() => {});
    }, { json: true, command: 'check', exit: (code) => { if (!cleaned) process.exit(99); process.exit(code); } });
  `;
  const r = spawnSync(process.execPath, ['--input-type=module', '-e', script], { encoding: 'utf8' });
  assert.equal(r.status, 130, `expected exit 130, got ${r.status}; stderr=${r.stderr}`);
  const doc = JSON.parse(r.stdout.trim());
  assertCliSchema(doc, 'SIGINT RS-CLI-INTERRUPTED --json');
  assert.equal(doc.ok, false);
  assert.equal(doc.command, 'check');
  assert.equal(doc.problems[0].code, 'RS-CLI-INTERRUPTED');
});

test('offline ./dev docs ranks symbols properly (I3), supports --help (M11), prefers live checkout docs (M12) and AGENTS.md carries the digest rule', (t) => {
  const project = join(temporary(t), 'docs-game');
  createProject(project, { renderer: { repository: 'https://github.com/example/r.git', revision: 'a'.repeat(40) }, local: false });
  assert(existsSync(join(project, '.raysynapse/api/index.md')));
  assert(existsSync(join(project, '.raysynapse/recipes/index.md')));
  const agentsText = readFileSync(join(project, 'AGENTS.md'), 'utf8');
  assert(agentsText.includes('Check the digest before calling a function; if it is not there, it does not exist.'));
  assert(agentsText.split('\n').length <= 120, `AGENTS.md has ${agentsText.split('\n').length} lines (budget <= 120)`);

  const runDocs = (...args) => spawnSync(process.execPath, [join(project, 'dev.mjs'), 'docs', ...args], { cwd: project, encoding: 'utf8' });

  // --help prints usage and exits 0; unknown flag fails with RS-CLI-OPTION
  const helpText = runDocs('--help');
  assert.equal(helpText.status, 0, helpText.stderr);
  assert(helpText.stdout.includes('Usage: ./dev docs'));
  const helpJson = JSON.parse(runDocs('--help', '--json').stdout);
  assertCliSchema(helpJson, 'docs --help --json');
  const badFlag = runDocs('--bogus', '--json');
  assert.equal(badFlag.status, 1);
  assert.equal(JSON.parse(badFlag.stdout).problems[0].code, 'RS-CLI-OPTION');

  const idxText = runDocs();
  assert.equal(idxText.status, 0, idxText.stderr);
  assert(idxText.stdout.includes('# RaySynapse API Digest') && idxText.stdout.includes('# Starter Recipes'));

  const idxJson = JSON.parse(runDocs('--json').stdout);
  assertCliSchema(idxJson, 'docs index --json');
  assert.equal(idxJson.kind, 'index');
  assert(idxJson.modules.length >= 10 && idxJson.recipes.length >= 24);

  const modJson = JSON.parse(runDocs('stage', '--json').stdout);
  assertCliSchema(modJson, 'docs stage --json');
  assert.equal(modJson.kind, 'module');
  assert(modJson.content.includes('raysynapse::stage::Stage'));

  const recJson = JSON.parse(runDocs('sun-shadow-cascades', '--json').stdout);
  assertCliSchema(recJson, 'docs recipe --json');
  assert.equal(recJson.kind, 'recipe');
  assert(recJson.content.includes('setSunCascades'));

  // Single-word and qualified lookups in both text and JSON modes
  const drawText = runDocs('draw');
  assert.equal(drawText.status, 0, drawText.stderr);
  assert(drawText.stdout.includes('Best match: raysynapse::gpu::Pipeline::draw'), drawText.stdout.slice(0, 300));
  assert(drawText.stdout.includes('Other matches ('), 'text mode must list other matches');
  assert(drawText.stdout.includes('host::Game::draw (host) — ./dev docs Game::draw'), drawText.stdout.slice(0, 800));
  assert(drawText.stdout.includes('raysynapse::text::draw (text) — ./dev docs text::draw'), drawText.stdout.slice(0, 800));
  const drawJson = JSON.parse(runDocs('draw', '--json').stdout);
  assertCliSchema(drawJson, 'docs draw --json');
  assert.equal(drawJson.matches[0].module, 'pipeline');
  assert.equal(drawJson.matches[0].qualifiedName, 'raysynapse::gpu::Pipeline::draw');
  assert(drawJson.matches.length >= 3, 'draw must include other matches in JSON');
  assert(drawJson.matches.every((m) => m.name && m.module && m.command));

  const loadJson = JSON.parse(runDocs('load', '--json').stdout);
  assertCliSchema(loadJson, 'docs load --json');
  assert.equal(loadJson.matches[0].module, 'stage');
  assert.equal(loadJson.matches[0].qualifiedName, 'raysynapse::stage::Stage::load');

  const spawnJson = JSON.parse(runDocs('spawn', '--json').stdout);
  assertCliSchema(spawnJson, 'docs spawn --json');
  assert.equal(spawnJson.matches[0].module, 'stage');
  assert.equal(spawnJson.matches[0].qualifiedName, 'raysynapse::stage::Stage::spawn');

  const updateJson = JSON.parse(runDocs('update', '--json').stdout);
  assertCliSchema(updateJson, 'docs update --json');
  assert(['host', 'stage'].includes(updateJson.matches[0].module), `update ranked ${updateJson.matches[0].module}`);
  assert(updateJson.matches.some((m) => m.module === 'stage' && m.qualifiedName === 'raysynapse::stage::Stage::update'));

  const inputJson = JSON.parse(runDocs('input', '--json').stdout); // The module. Its page names the actions.
  assertCliSchema(inputJson, 'docs input --json');
  assert.equal(inputJson.kind, 'module');
  assert(inputJson.content.includes('raysynapse::input::Actions'));
  const hostInput = JSON.parse(runDocs('host::Input', '--json').stdout);
  assert.equal(hostInput.matches[0].module, 'host');
  assert.equal(hostInput.matches[0].qualifiedName, 'host::Input');

  const shotRes = runDocs('shot', '--json');
  assert.equal(shotRes.status, 1, 'CLI command word "shot" must not return an unrelated API module');
  const shotJson = JSON.parse(shotRes.stdout);
  assertCliSchema(shotJson, 'docs shot --json');
  assert.equal(shotJson.problems[0].code, 'RS-DOCS-NOT-FOUND');
  assert(shotJson.problems[0].message.includes('CLI command'), shotJson.problems[0].message);
  // Text-mode ./dev docs errors must include [RS-DOCS-NOT-FOUND] too
  const shotTextRes = runDocs('shot');
  assert.equal(shotTextRes.status, 1);
  assert(shotTextRes.stderr.includes('[RS-DOCS-NOT-FOUND]'), `m-d: expected [RS-DOCS-NOT-FOUND] in stderr: ${shotTextRes.stderr}`);

  // Qualified names work directly
  const qualStage = JSON.parse(runDocs('Stage::spawn', '--json').stdout);
  assertCliSchema(qualStage, 'docs Stage::spawn --json');
  assert.equal(qualStage.matches[0].qualifiedName, 'raysynapse::stage::Stage::spawn');
  const qualPipe = JSON.parse(runDocs('Pipeline::draw', '--json').stdout);
  assertCliSchema(qualPipe, 'docs Pipeline::draw --json');
  // Handles share a line of the digest, and each of them is still found.
  for (const name of ['Obstacle', 'navigation::Platform']) {
    const handle = JSON.parse(runDocs(name, '--json').stdout);
    assert.equal(handle.kind, 'symbol');
    assert.match(handle.content ?? JSON.stringify(handle), /using raysynapse::navigation::Ground, .*raysynapse::navigation::Obstacle.* = Handle</);
  }
  assert.equal(qualPipe.matches[0].qualifiedName, 'raysynapse::gpu::Pipeline::draw');

  const miss = runDocs('notARealRaySynapseSymbol', '--json');
  assert.equal(miss.status, 1);
  const missJson = JSON.parse(miss.stdout);
  assertCliSchema(missJson, 'docs missing --json');
  assert.equal(missJson.problems[0].code, 'RS-DOCS-NOT-FOUND');

  // A checkout-linked game reads live docs from its local checkout unless --pinned is passed
  const fakeCheckout = join(temporary(t), 'fake-checkout');
  mkdirSync(join(fakeCheckout, 'docs/api'), { recursive: true });
  mkdirSync(join(fakeCheckout, 'docs/recipes'), { recursive: true });
  writeFileSync(join(fakeCheckout, 'docs/api/index.md'), '# Live Checkout API\n| [live](live.md) |\n');
  writeFileSync(join(fakeCheckout, 'docs/api/live.md'), '# live\n### `live::FreshMarker`\n');
  writeFileSync(join(fakeCheckout, 'docs/recipes/index.md'), '# Live Recipes\n');
  const localProject = join(temporary(t), 'local-docs-game');
  createProject(localProject, { renderer: { repository: 'https://github.com/example/r.git', revision: 'a'.repeat(40) }, local: fakeCheckout });
  const liveDocs = spawnSync(process.execPath, [join(localProject, 'dev.mjs'), 'docs', 'FreshMarker', '--json'], { cwd: localProject, encoding: 'utf8' });
  assert.equal(liveDocs.status, 0, liveDocs.stderr);
  assert.equal(JSON.parse(liveDocs.stdout).matches[0].module, 'live');
  const pinnedDocs = spawnSync(process.execPath, [join(localProject, 'dev.mjs'), '--pinned', 'docs', 'FreshMarker', '--json'], { cwd: localProject, encoding: 'utf8' });
  assert.equal(pinnedDocs.status, 1, '--pinned must read .raysynapse/api instead of local checkout');
});

test('Linux software WebGPU uses Dawn Vulkan SwiftShader (WebGPU-only), flags softwareAdapter and retries fallback adapter', async () => {
  const swArgs = launchArgs(false, {}, 'en-US', { platform: 'linux', softwareGpu: true });
  assert(swArgs.includes('--enable-unsafe-webgpu'));
  assert(swArgs.includes('--use-vulkan=swiftshader'));
  assert(swArgs.includes('--enable-unsafe-swiftshader'));
  assert(!swArgs.some((a) => /webgl/i.test(a)), 'Software WebGPU args must never use WebGL');

  assert.equal(detectSoftwareAdapter({ support: { slow: true }, adapter: {} }), true);
  assert.equal(detectSoftwareAdapter({ adapter: { vendor: 'google', architecture: 'swiftshader', isFallbackAdapter: true } }), true);
  assert.equal(detectSoftwareAdapter({ adapter: { vendor: 'nvidia', architecture: 'ada', description: 'RTX 4090', isFallbackAdapter: false } }), false);

  // support.js check() retries forceFallbackAdapter: true when high-performance returns null.
  let calls = [];
  const fakeDevice = { destroy() {} };
  const fakeFallback = { info: { vendor: 'google', architecture: 'swiftshader', isFallbackAdapter: true }, features: new Set(), requestDevice: async () => fakeDevice };
  const res = await checkWebSupport({
    secure: true,
    agent: 'Chrome/153 Linux',
    gpu: {
      requestAdapter: async (opts) => {
        calls.push(opts);
        return opts?.forceFallbackAdapter ? fakeFallback : null;
      },
    },
  });
  assert.equal(res.ok, true);
  assert.equal(res.slow, true);
  assert.equal(calls.length, 2);
  assert.equal(calls[1].forceFallbackAdapter, true);

  // Software adapter device loss reports RS-RUN-SOFTWARE-ADAPTER with device.lost reason/message and parked-issue fix
  const swLost = classifyWebFailure(
    { frames: 4, error: 'The graphics device was lost (reason: destroyed).', deviceLost: { reason: 'destroyed', message: 'Device was destroyed.' } },
    [],
    [],
    { softwareAdapter: true },
  );
  assert.equal(swLost.stage, 'run');
  assert.equal(swLost.problems[0].code, 'RS-RUN-SOFTWARE-ADAPTER');
  assert(swLost.problems[0].message.includes('destroyed') && swLost.problems[0].message.includes('Device was destroyed.'), swLost.problems[0].message);
  assert(swLost.problems[0].fix.includes('docs/roadmap.md#parked-issues'), swLost.problems[0].fix);

  // Hardware WebGPU device loss still reports RS-RUN-WEBGPU-ERROR (negative control)
  const hwLost = classifyWebFailure(
    { frames: 4, error: 'The graphics device was lost (reason: unknown).', deviceLost: { reason: 'unknown', message: 'GPU reset' } },
    [],
    [],
    { softwareAdapter: false },
  );
  assert.equal(hwLost.problems[0].code, 'RS-RUN-WEBGPU-ERROR');
});

// ---------- Every new statement in AGENTS.md / docs / recipes stays synced with code (one negative control each) ----------

// Recursive key-equality check across every nested object of a state snapshot.
function assertMatchingStateKeys(expected, actual, path = '$') {
  const diffs = diffStateKeys(expected, actual, path);
  assert.deepEqual(diffs, [], `State JSON keys drifted:\n${diffs.join('\n')}`);
}

function checkAgentsCodeSync({
  agentsText,
  mainCpp,
  hudHpp,
  stateHpp,
  textRecipe,
  placeRecipe,
  usageText,
  recipeIds,
  defaultFps,
  winShotTarget,
  linuxShotTarget,
}) {
  // 1. Compare the documented state with host/state.hpp and cli-output.schema.json recursively.
  const docState = stateExample(agentsText);
  const stateSchema = { $defs: cliSchema.$defs, $ref: '#/$defs/gameState' };
  const schemaErrs = validateSchema(docState, stateSchema);
  assert.deepEqual(schemaErrs, [], `docs/agent-json.md state example failed schema: ${schemaErrs.join('; ')}`);
  // Build canonical nested key tree directly from cli-output.schema.json's gameState $def and compare recursively.
  const schemaShape = (node) => {
    if (node.$ref) {
      const refName = node.$ref.replace('#/$defs/', '');
      return schemaShape(cliSchema.$defs[refName]);
    }
    if (node.anyOf) {
      const objBranch = node.anyOf.find((b) => b.type === 'object' || b.$ref);
      return objBranch ? schemaShape(objBranch) : null;
    }
    if (node.type === 'object' && node.properties) {
      const out = {};
      for (const [k, v] of Object.entries(node.properties)) out[k] = schemaShape(v);
      return out;
    }
    if (node.type === 'array' && node.items) return [schemaShape(node.items)];
    return 0;
  };
  assertMatchingStateKeys(docState, schemaShape(cliSchema.$defs.gameState));
  // Verify state.hpp assigns "player" for i==0 and model name for spawned copies, matching AGENTS.md
  assert(stateHpp.includes('entry.name = entry.model;') && stateHpp.includes('entry.name = "player";'), 'host/state.hpp naming drifted');
  assert(agentsText.includes('"name":"player"') && agentsText.includes('"robot.pack"') && agentsText.includes('hud.lines'), 'AGENTS.md missing objects/hud.lines notes');

  // 2. Fixed step rate of ./dev shot from DEFAULT_FPS
  assert(agentsText.includes(`fixed \`${defaultFps}\` Hz`), `AGENTS.md must state fixed ${defaultFps} Hz step`);
  assert(usageText.includes(`${defaultFps} Hz`), `usage must state ${defaultFps} Hz step`);

  // 3. Starter walking speed and arena limits from named constants in main.cpp
  const walkM = /walkSpeed\s*=\s*([0-9.]+)f?\b/.exec(mainCpp);
  const arenaM = /arenaLimit\s*=\s*([0-9.]+)f?\b/.exec(mainCpp);
  assert(walkM && arenaM, 'main.cpp must define named walkSpeed and arenaLimit constants');
  assert(mainCpp.includes('walkSpeed * seconds') && mainCpp.includes('-arenaLimit') && mainCpp.includes('arenaLimit'), 'main.cpp must use walkSpeed and arenaLimit');
  const walkVal = Number(walkM[1]);
  const arenaVal = Number(arenaM[1]);
  assert(agentsText.includes(`\`walkSpeed\` = \`${walkVal}\` m/s`), `AGENTS.md walkSpeed drifted from main.cpp (${walkVal})`);
  assert(agentsText.includes(`\`arenaLimit\` = \`±${arenaVal}\` m`), `AGENTS.md arenaLimit drifted from main.cpp (${arenaVal})`);

  // 4. Default player for ./dev shot
  assert.equal(winShotTarget, 'windows', 'Windows default shot target drifted');
  assert.equal(linuxShotTarget, 'web', 'Non-Windows default shot target drifted');
  assert(agentsText.includes('defaults to `--windows` on Windows, `--web` elsewhere'), 'AGENTS.md missing default shot player');
  assert(usageText.includes('defaults to Windows on Windows, web elsewhere'), 'usage missing default shot player');

  // 5. HUD safe band from named constants in host/hud.hpp (Overlay::append uses errorY/problemY derived from safeBottom + safeMaxSize)
  const topM = /safeTop\s*=\s*([0-9.]+)f?\b/.exec(hudHpp);
  const botM = /safeBottom\s*=\s*([0-9.]+)f?\b/.exec(hudHpp);
  const maxSzM = /safeMaxSize\s*=\s*([0-9.]+)f?\b/.exec(hudHpp);
  const errM = /errorY\s*=\s*safeBottom\s*\+\s*safeMaxSize\s*\+\s*([0-9.]+)f?\b/.exec(hudHpp);
  const probM = /problemY\s*=\s*errorY\s*\+\s*([0-9.]+)f?\b/.exec(hudHpp);
  assert(topM && botM && maxSzM && errM && probM, 'host/hud.hpp must derive errorY and problemY from safeBottom and safeMaxSize');
  assert(hudHpp.includes('{34, errorY}') && hudHpp.includes('{34, problemY}'), 'Overlay::append must draw error and problem lines using errorY and problemY (not literals)');
  const safeTop = Number(topM[1]);
  const safeBottom = Number(botM[1]);
  const safeMaxSize = Number(maxSzM[1]);
  const errorY = safeBottom + safeMaxSize + Number(errM[1]);
  const problemY = errorY + Number(probM[1]);
  assert(errorY - safeBottom >= safeMaxSize + 8, `errorY (${errorY}) overlaps safeBottom (${safeBottom}) + safeMaxSize (${safeMaxSize})`);
  assert(agentsText.includes(`\`y=${safeTop}..${safeBottom}\` for text up to ${safeMaxSize} px`), `AGENTS.md HUD safe band/max size drifted (${safeTop}..${safeBottom}, ${safeMaxSize} px)`);
  assert(agentsText.includes(`y=${errorY}`) && agentsText.includes(`y=${problemY}`), `AGENTS.md errorY (${errorY}) or problemY (${problemY}) drifted`);
  assert(textRecipe.includes(`y = ${safeTop}..${safeBottom}`) && textRecipe.includes(`up to ${safeMaxSize} px`), `text-and-counter safe band/size drifted`);
  assert(textRecipe.includes(`y < ${safeTop}`) && textRecipe.includes(`y > ${safeBottom}`), `text-and-counter mistake bounds drifted (${safeTop}..${safeBottom})`);
  assert(!textRecipe.includes('490'), 'text-and-counter must not contain stale 490 bound');

  // 6. State files are UTF-8
  assert(agentsText.includes('UTF-8'), 'AGENTS.md must state that state files are UTF-8');
  assert(stateHpp.includes('Escape a UTF-8 string'), 'host/state.hpp UTF-8 comment missing');

  // 7. ./dev shot --json includes shots[*].game
  assert(agentsText.includes('shots[*].game'), 'AGENTS.md must document shots[*].game in shot --json');

  // 8. Every recipe including pickup is listed in AGENTS.md, and place-a-model documents constructor spawn safety
  assert(recipeIds.includes('pickup'), 'pickup recipe must exist');
  for (const id of recipeIds) {
    assert(agentsText.includes(`\`${id}\``), `AGENTS.md missing compiled recipe "${id}"`);
  }
  assert(/Spawning in `MyGame`'s constructor before the first `sync\(\)` is safe/i.test(placeRecipe), 'place-a-model must state constructor spawning safety');
}

test('G3: every new AGENTS.md & recipe statement matches code constants with one negative control per statement', async (t) => {
  const recipesDir = join(root, 'docs/recipes');
  const recipeIds = readdirSync(recipesDir).filter((f) => f.endsWith('.md') && f !== 'index.md').map((f) => f.slice(0, -3)).sort();
  const base = {
    // The notes of a game hold the facts and the command reference the shapes. Both have to stay true.
    agentsText: readFileSync(join(template, 'AGENTS.md'), 'utf8') + readFileSync(join(root, 'docs/agent-json.md'), 'utf8').replaceAll('\r\n', '\n'),
    mainCpp: readFileSync(join(template, 'main.cpp'), 'utf8'),
    hudHpp: readFileSync(join(template, 'host/hud.hpp'), 'utf8'),
    stateHpp: readFileSync(join(template, 'host/state.hpp'), 'utf8'),
    textRecipe: readFileSync(join(recipesDir, 'text-and-counter.md'), 'utf8'),
    placeRecipe: readFileSync(join(recipesDir, 'place-a-model.md'), 'utf8'),
    usageText: usage,
    recipeIds,
    defaultFps: DEFAULT_FPS,
    winShotTarget: defaultShotTarget('win32'),
    linuxShotTarget: defaultShotTarget('linux'),
  };
  // Positive control: real files pass every check and parse() agrees with defaultShotTarget().
  assert.deepEqual(parse(['shot', '--input', '[{"shot":"a"}]'], 'win32').targets, [base.winShotTarget]);
  assert.deepEqual(parse(['shot', '--input', '[{"shot":"a"}]'], 'linux').targets, [base.linuxShotTarget]);
  checkAgentsCodeSync(base);

  // One negative control per statement: mutating the underlying code or doc must make checkAgentsCodeSync throw.
  const mutations = [
    ['1a. state JSON top-level key drift', { ...base, agentsText: base.agentsText.replace('"game": {}\n}', '"customGame": {}\n}') }],
    ['1b. state JSON nested key drift (G3-m4: drop rendering.fog)', { ...base, agentsText: base.agentsText.replace('"fog": false, ', '') }],
    ['2. shot DEFAULT_FPS drift', { ...base, defaultFps: 30 }],
    ['3a. walkSpeed drift in main.cpp', { ...base, mainCpp: base.mainCpp.replace('walkSpeed = 4.f', 'walkSpeed = 6.f') }],
    ['3b. arenaLimit drift in main.cpp', { ...base, mainCpp: base.mainCpp.replace('arenaLimit = 14.f', 'arenaLimit = 20.f') }],
    ['4. default shot target drift', { ...base, winShotTarget: 'web' }],
    ['5a. HUD safeBottom drift in host/hud.hpp', { ...base, hudHpp: base.hudHpp.replace('safeBottom = 460.f', 'safeBottom = 490.f') }],
    ['5b. stale 490 in text-and-counter.md', { ...base, textRecipe: base.textRecipe.replace('y > 460', 'y >= 490') }],
    ['5c. moving error line in Overlay::append (G3-m2)', { ...base, hudHpp: base.hudHpp.replace('{34, errorY}', '{34, 480}') }],
    ['5d. changing errorY offset in host/hud.hpp (G3-m2)', { ...base, hudHpp: base.hudHpp.replace('safeMaxSize + 8.f', 'safeMaxSize + 2.f') }],
    ['6. missing UTF-8 note', { ...base, agentsText: base.agentsText.replaceAll('UTF-8', 'ASCII') }],
    ['7. missing shots[*].game note', { ...base, agentsText: base.agentsText.replaceAll('shots[*].game', 'shots') }],
    ['8a. missing pickup in AGENTS.md', { ...base, agentsText: base.agentsText.replace('`pickup`, ', '') }],
    ['8b. missing constructor spawn note in place-a-model', { ...base, placeRecipe: base.placeRecipe.replace(/Spawning in .*syncs\./, '') }],
  ];
  for (const [label, mutated] of mutations) {
    assert.throws(() => checkAgentsCodeSync(mutated), `Negative control failed to catch: ${label}`);
  }
  // Direct recursive helper negative control: removing a nested key (lights.sun.radiance) must fail.
  const docExample = stateExample(base.agentsText);
  const missingNested = structuredClone(docExample);
  delete missingNested.lights.sun.radiance;
  assert.throws(() => assertMatchingStateKeys(missingNested, docExample), /lights\.sun/);

  // Also test shot --json game summary & fitJsonBudget size guard + selectPreferredWindowsAdapter
  const smallShotReport = {
    ok: true, command: 'shot', project: 'D:/g', target: 'windows', stage: null, outDir: 'D:/g/out',
    frames: 30, medianMs: 1.0, worstMs: 2.0, adapter: 'RTX 4090',
    shots: [{ name: 'got1', frame: 30, screenshot: 'D:/g/out/got1.png', state: 'D:/g/out/got1.json', game: { score: 1, remaining: 2 } }],
    dropped: 0, problems: [],
  };
  assertCliSchema(smallShotReport, 'shot with game summary');
  const fittedSmall = fitJsonBudget(structuredClone(smallShotReport));
  assert.deepEqual(fittedSmall.shots[0].game, { score: 1, remaining: 2 });

  // Huge game payload overflows 15,500 B budget -> fitJsonBudget trims inline game blocks to keep stdout < 16 KB
  const hugeShotReport = structuredClone(smallShotReport);
  hugeShotReport.shots = Array.from({ length: 20 }, (_, i) => ({
    name: `s${i}`, frame: i + 1, screenshot: `D:/g/out/s${i}.png`, state: `D:/g/out/s${i}.json`,
    game: { blob: 'x'.repeat(1200) },
  }));
  const fittedHuge = fitJsonBudget(hugeShotReport);
  assert(Buffer.byteLength(JSON.stringify(fittedHuge, null, 2), 'utf8') <= 15500, 'fitJsonBudget must keep shot --json under 16 KB');
  assertCliSchema(fittedHuge, 'trimmed shot report');

  // selectPreferredWindowsAdapter rejects Microsoft Basic Display Adapter and picks discrete NVIDIA over integrated Radeon
  assert.equal(selectPreferredWindowsAdapter(['Microsoft Basic Display Adapter']), null);
  assert.equal(selectPreferredWindowsAdapter(['AMD Radeon(TM) Graphics', 'NVIDIA GeForce RTX 4090']), 'NVIDIA GeForce RTX 4090');

  // Mock runWebScript returns shots[*].game matching window.game.snapshot().game
  const dir = temporary(t);
  writeFileSync(join(dir, 'index.html'), '<!doctype html><title>ok</title>');
  const mockSnap = { frame: 1, game: { score: 2, remaining: 1, allCollected: false }, hud: { lines: ['Γειά σου!'] } };
  const okModule = {
    chromium: {
      async launch() {
        return {
          process: () => ({ pid: 0 }),
          async close() {},
          async newPage() {
            return {
              on() {},
              async goto() {},
              async waitForFunction() { return true; },
              async evaluate(fn) {
                const src = String(fn);
                if (src.includes('window.game.step')) return 1.25;
                if (src.includes('window.game.snapshot')) return mockSnap;
                return { state: 'script', frames: 1, error: '', failurePhase: '', support: null, adapter: { vendor: 'nvidia' } };
              },
              locator: () => ({ async screenshot() { return Buffer.from([137, 80, 78, 71]); } }),
            };
          },
        };
      },
    },
  };
  const webShot = await runWebScript({
    player: dir,
    compiled: compileScript([{ shot: 'got2' }]),
    outDir: join(dir, 'shots-out'),
    timeoutMs: 5000,
    browserInfo: { ok: true, module: okModule },
  });
  assert.equal(webShot.ok, true);
  assert.deepEqual(webShot.shots[0].game, mockSnap.game);
  // UTF-8 round-trip preservation in saved state JSON
  assert.equal(JSON.parse(readFileSync(webShot.shots[0].state, 'utf8')).hud.lines[0], 'Γειά σου!');
});

test('A build that takes too long says how far it got and how to go on', async () => {
  // It counts its steps as Ninja does and then sleeps.
  const slow = ['-e', "console.log('[1/9] Compiling a'); console.log('[3/9] Compiling b'); setTimeout(() => {}, 60000)"], seen = [], began = Date.now();
  const stopped = await runBuild(process.execPath, slow, { timeoutMs: 1500, limitSeconds: 40, mirror: (text) => seen.push(text) });
  assert.ok(Date.now() - began < 20000, 'It ends at the limit');
  assert.equal(stopped.timedOut, true);
  assert.equal(stopped.problem.message, 'Build timed out (limit 40 s) after step 3 of 9.');
  assert.equal(stopped.problem.fix, `Run the same command again, it goes on where it stopped. Or give it more time with --timeout ${TIME_LIMIT}.`);
  assert.match(seen.join(''), /\[3\/9\] Compiling b/, 'The steps show while it builds');

  const silent = await runBuild(process.execPath, ['-e', 'setTimeout(() => {}, 60000)'], { timeoutMs: 300, limitSeconds: TIME_LIMIT, clean: true });
  assert.equal(silent.problem.message, `Build timed out (limit ${TIME_LIMIT} s).`);
  assert.match(silent.problem.fix, /again without --clean, .* --timeout 2400\.$/);

  const done = await runBuild(process.execPath, ['-e', "console.log('[1/1] Done')"], { timeoutMs: 20000 });
  assert.deepEqual([done.code, done.timedOut, done.problem], [0, false, undefined]);
});
