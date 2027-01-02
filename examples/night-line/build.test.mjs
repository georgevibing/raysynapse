import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, realpathSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { buildNightLine, findBlender } from './build.mjs';

const buildScript = resolve(import.meta.dirname, 'build.mjs');
const LINK_TYPE = process.platform === 'win32' ? 'junction' : 'dir';

function setupFixture(t) {
  const dir = mkdtempSync(join(realpathSync(tmpdir()), 'rs-night-line-'));
  const repoRoot = join(dir, 'repo');
  const playerDir = join(repoRoot, 'out', 'viewer-web', 'player');
  for (const d of [join(repoRoot, 'examples', 'night-line'), join(repoRoot, 'raysynapse', 'assets'), playerDir]) mkdirSync(d, { recursive: true });
  writeFileSync(join(repoRoot, 'examples', 'night-line', 'station.py'), '# station v1\n');
  writeFileSync(join(repoRoot, 'examples', 'night-line', 'night-line.stage'), 'view 0 0 4 0\n');
  writeFileSync(join(repoRoot, 'raysynapse', 'assets', 'compile.mjs'), '// compile\n');
  writeFileSync(join(playerDir, 'index.html'), '<!doctype html>\n');
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  return { dir, repoRoot, playerDir };
}

function mockRunner() {
  const calls = [];
  const run = (cmd, args) => {
    calls.push({ cmd, args });
    if (args.includes('--python')) {
      writeFileSync(join(args.at(-1), 'night-line.blend'), 'BLEND');
      writeFileSync(join(args.at(-1), 'night-line.glb'), 'GLB');
    } else writeFileSync(args[2], 'PACK');
    return { status: 0, stdout: '', stderr: '' };
  };
  return { calls, run };
}

test('builds once, reuses matching pack for both players, and keeps .blend intact', (t) => {
  const { repoRoot, playerDir } = setupFixture(t);
  const { calls, run } = mockRunner();
  const logs = [];
  const first = buildNightLine({ repoRoot, run, log: (m) => logs.push(m) });
  assert.equal(first.reused, false);
  assert.equal(calls.length, 2);
  assert.match(first.nativeCommand, /model-viewer\.exe out\/night-line\/night-line\.pack --stage examples\/night-line\/night-line\.stage --studio/);
  writeFileSync(join(first.outDir, 'night-line.blend'), 'USER-EDITED');
  const second = buildNightLine({ repoRoot, playerDir, run, log: (m) => logs.push(m) });
  assert.equal(second.reused, true);
  assert.equal(calls.length, 2);
  assert.equal(readFileSync(join(first.outDir, 'night-line.blend'), 'utf8'), 'USER-EDITED');
  assert.equal(readFileSync(join(playerDir, 'demo.pack'), 'utf8'), 'PACK');
  assert.equal(readFileSync(join(playerDir, 'demo.stage'), 'utf8'), 'view 0 0 4 0\n');
  assert.ok(logs.some((m) => m.includes('http://127.0.0.1:8080/?stage')));
  assert.equal(buildNightLine({ repoRoot, playerDir, run, log: () => {} }).reused, true);
});

test('refuses overwriting .blend, stale pack, pack alone, and unknown player files', (t) => {
  const { repoRoot, playerDir } = setupFixture(t);
  const { calls, run } = mockRunner();
  buildNightLine({ repoRoot, run, log: () => {} });
  writeFileSync(join(repoRoot, 'examples', 'night-line', 'station.py'), '# station v2\n');
  assert.throws(() => buildNightLine({ repoRoot, run, log: () => {} }), /--out/);
  assert.equal(calls.length, 2);
  mkdirSync(join(repoRoot, 'out', 'pack-only'), { recursive: true });
  writeFileSync(join(repoRoot, 'out', 'pack-only', 'night-line.pack'), 'OLD');
  assert.throws(() => buildNightLine({ repoRoot, outDir: 'out/pack-only', run, log: () => {} }), /--out/);
  writeFileSync(join(playerDir, 'demo.pack'), 'UNKNOWN-DEMO');
  assert.throws(() => buildNightLine({ repoRoot, outDir: 'out/fresh', playerDir, run, log: () => {} }), /clobber/);
  assert.equal(readFileSync(join(playerDir, 'demo.pack'), 'utf8'), 'UNKNOWN-DEMO');
});

test('enforces out/ boundary, rejects symlinks/junctions, detects Blender, and checks CLI', (t) => {
  const { dir, repoRoot, playerDir } = setupFixture(t);
  const { run } = mockRunner();
  for (const bad of ['.', 'out', 'examples/night-line', '../escape']) assert.throws(() => buildNightLine({ repoRoot, outDir: bad, run, log: () => {} }), /inside out\//);
  symlinkSync(dir, join(repoRoot, 'out', 'linked'), LINK_TYPE);
  assert.throws(() => buildNightLine({ repoRoot, outDir: 'out/linked/sub', run, log: () => {} }), /symlink|junction/i);
  symlinkSync(playerDir, join(repoRoot, 'out', 'linked-player'), LINK_TYPE);
  assert.throws(() => buildNightLine({ repoRoot, playerDir: 'out/linked-player', run, log: () => {} }), /symlink|junction/i);
  const pf = join(dir, 'ProgramFiles');
  for (const v of ['Blender 4.5', 'Blender 5.1']) { mkdirSync(join(pf, 'Blender Foundation', v), { recursive: true }); writeFileSync(join(pf, 'Blender Foundation', v, 'blender.exe'), ''); }
  assert.equal(findBlender({ BLENDER: '/custom/blender' }, 'win32'), '/custom/blender');
  assert.equal(findBlender({ ProgramFiles: pf }, 'win32'), join(pf, 'Blender Foundation', 'Blender 5.1', 'blender.exe'));
  assert.equal(findBlender({}, 'linux'), 'blender');
  assert.equal(spawnSync(process.execPath, [buildScript, '--help'], { encoding: 'utf8' }).status, 0);
  assert.equal(spawnSync(process.execPath, [buildScript, '--force'], { encoding: 'utf8' }).status, 1);
});
