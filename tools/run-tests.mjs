// Bounded Node test runner with --test-force-exit, a timeout per group, active-file reporting,
// and process-tree cleanup on timeout. Also serves as a minimal --test-reporter when imported.
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, globSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, relative, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

export const playerReady = 'The player passed the first half of the recipes.';

// The tests of text, data and plain calculation, which tools/lint.mjs runs here and in CI. What needs a shader compiler
// skips where there is none.
export function textTests() {
  const files = globSync([
    'tools/*.test.mjs', 'tools/launcher/*.test.mjs', 'tests/*.test.mjs', 'packaging/*.test.mjs', 'raysynapse/device/d3d12/*.test.mjs',
    'examples/starter/*.test.mjs', 'examples/game/*.test.mjs', 'examples/game/measure/*.test.mjs', 'examples/orbit/*.test.mjs',
    'examples/kit-check/*.test.mjs', 'examples/kit-check/upscaling/*.test.mjs', 'examples/particle-lab/*.test.mjs',
    'examples/worlds/*.test.mjs', 'examples/night-line/*.test.mjs', 'examples/sponza-gi/*.test.mjs',
    'examples/last-coal/review/*.test.mjs', 'examples/last-coal/surfaces/*.test.mjs',
    'examples/model-viewer/metrics/*.test.mjs', 'examples/model-viewer/finish-probe/*.test.mjs',
    'packages/create-raysynapse/*.test.mjs', ...['bindings', 'native', 'presets', 'types'].map(name => `packages/raysynapse/${name}.test.mjs`),
  ], { cwd: resolve(import.meta.dirname, '..') });
  return files.map(file => file.replaceAll('\\', '/')).filter(file => !Object.hasOwn(apart, file)).sort();
}

// The tests that compile shaders, or have a part that does. A Windows job of CI runs them all with Slang, and a missing tool
// fails there. See shader-tools.mjs.
export const shaderTests = [
  'examples/model-viewer/finish-probe/probe.test.mjs', 'tools/focus-bindings.test.mjs', 'tools/plain-loops.test.mjs', 'tools/shader-includes.test.mjs',
  'tools/transport-bindings.test.mjs', 'tools/upscaling.test.mjs', 'tools/upscaling-blend-camera.test.mjs', 'tools/upscaling-blend-masks.test.mjs',
  'tools/upscaling-camera.test.mjs', 'tools/upscaling-clouds.test.mjs', 'tools/upscaling-finish.test.mjs', 'tools/upscaling-ray-camera.test.mjs',
  'tools/upscaling-reflections.test.mjs', 'tools/upscaling-vendors-transport.test.mjs',
];

// What lint leaves out, and why.
export const apart = {
  'examples/starter/level.test.mjs': 'asks a player that was built on this computer',
  'examples/starter/player-key.test.mjs': 'builds a player with CMake and Ninja',
  'examples/starter/recipes.test.mjs': 'builds every recipe and opens a browser',
  'packaging/games.test.mjs': 'reads the packed games in out/games',
  'tools/import-matrix.test.mjs': 'has a step of its own in CI',
  'tools/long-messages.test.mjs': 'has a step of its own in CI, with Emscripten',
  'tools/shader-includes.test.mjs': 'has a step of its own in CI, with Slang',
  'tools/skinned-clusters.test.mjs': 'calculates for 20 seconds',
  'tools/staging.test.mjs': 'has a step of its own in CI, with CMake',
  'tools/upscaling-blend-masks.test.mjs': 'has a step of its own in CI, with Slang',
  'tools/upscaling-camera.test.mjs': 'has a step of its own in CI, with Slang',
  'tools/upscaling-clouds.test.mjs': 'has a step of its own in CI, with Slang',
  'tools/upscaling-vendors-transport.test.mjs': 'has a step of its own in CI, with Slang',
  'tools/vulkan-options.test.mjs': 'has a step of its own in CI, with CMake',
};

// Keep the expensive groups out of the ordinary test run and away from one another.
// The complementary filter includes every other recipe test, including new ones.
export function testGroups(files, cwd = process.cwd()) {
  const recipes = resolve(cwd, 'examples/starter/recipes.test.mjs');
  const other = files.filter(file => resolve(cwd, file) !== recipes);
  const runs = other.length ? [{ files: other }] : [];
  if (other.length === files.length) return runs;
  const separate = [
    '^all recipes compile .* on Windows',
    '^all recipes compile .* on Emscripten',
    '^all recipes run on hardware Chromium',
    '^all recipes run on Windows',
    '^G3-I1/G3f-I1: loading-state',
  ];
  runs.push({ files: [recipes], skip: separate.join('|') });
  for (const match of separate) runs.push({ files: [recipes], match, player: match.startsWith('^all recipes run') });
  return runs;
}

// Reporter entry point used via --test-reporter=<this file> --test-reporter-destination=<trackFile>.
export default async function* trackFiles(source) {
  for await (const event of source) {
    if (event.type === 'test:stdout' && event.data.message.split(/\r?\n/).includes(playerReady))
      yield `READY\t${Date.now()}\n`;
    const file = event.data?.file;
    if (!file) continue;
    if (event.type === 'test:start' && event.data.nesting === 0) yield `START\t${file}\n`;
    else if ((event.type === 'test:pass' || event.type === 'test:fail') && event.data.nesting === 0) yield `END\t${file}\n`;
  }
}

// A repeat of the message cannot extend a run. Even a clock change cannot
// grant more than one extra interval.
export function remainingPlayerTime(log, timeoutMs, now = Date.now()) {
  const ready = /^READY\t(\d+)$/m.exec(log);
  return ready ? Math.max(0, Math.min(timeoutMs, Number(ready[1]) + timeoutMs - now)) : 0;
}

function killTree(pid) {
  if (!pid) return;
  try {
    if (process.platform === 'win32') {
      spawnSync('taskkill.exe', ['/pid', String(pid), '/T', '/F'], { windowsHide: true, stdio: 'ignore', timeout: 5000 });
    } else {
      process.kill(-pid, 'SIGKILL');
    }
  } catch {
    try { process.kill(pid, 'SIGKILL'); } catch { /* already gone */ }
  }
}

function stillRunningFiles(trackPath, fallbackFiles) {
  const counts = new Map();
  let lastStarted = null;
  if (existsSync(trackPath)) {
    for (const line of readFileSync(trackPath, 'utf8').split(/\r?\n/)) {
      const [kind, file] = line.split('\t');
      if (!file) continue;
      const rel = relative(process.cwd(), file).replaceAll('\\', '/') || file;
      if (kind === 'START') {
        counts.set(rel, (counts.get(rel) ?? 0) + 1);
        lastStarted = rel;
      } else if (kind === 'END') {
        counts.set(rel, Math.max(0, (counts.get(rel) ?? 1) - 1));
      }
    }
  }
  const active = [...counts.entries()].filter(([, n]) => n > 0).map(([f]) => f);
  if (active.length) return active;
  if (lastStarted) return [lastStarted];
  return fallbackFiles;
}

export async function runNodeTests(patterns, { timeoutMs = 600_000, cwd = process.cwd() } = {}) {
  const files = [];
  for (const pat of patterns) {
    const matched = /[*?[\]{}]/.test(pat) ? globSync(pat, { cwd }).sort() : [pat];
    for (const f of matched) if (!files.includes(f)) files.push(f);
  }
  let result = 0;
  for (const group of testGroups(files, cwd)) {
    if (group.skip || group.match) console.log('Recipe tests', group.match || 'portable checks');
    const code = await runGroup(group, cwd, timeoutMs);
    if (code) result ||= code;
  }
  return result;
}

function runGroup({ files, match, skip, player }, cwd, timeoutMs) {
  const trackPath = join(tmpdir(), `raysynapse-test-track-${process.pid}-${Date.now()}.log`);
  const selfUrl = pathToFileURL(fileURLToPath(import.meta.url)).href;
  const args = [
    '--test',
    '--test-force-exit',
    '--test-reporter=spec',
    '--test-reporter-destination=stdout',
    `--test-reporter=${selfUrl}`,
    `--test-reporter-destination=${trackPath}`,
    ...(match ? [`--test-name-pattern=${match}`] : []),
    ...(skip ? [`--test-skip-pattern=${skip}`] : []),
    ...files,
  ];
  return new Promise((done) => {
    const child = spawn(process.execPath, args, {
      cwd,
      stdio: 'inherit',
      detached: process.platform !== 'win32',
    });
    let timedOut = false;
    // Keep the clean build and the first half together. Only a successful first
    // half starts a second bounded period on the same installed player.
    const expire = (period = '') => {
      timedOut = true;
      const active = stillRunningFiles(trackPath, files);
      console.error(`\nnode --test timed out after ${timeoutMs} ms${period}; still running: ${active.join(', ')}`);
      killTree(child.pid);
    };
    let timer = setTimeout(() => {
      if (player && existsSync(trackPath)) {
        const remaining = remainingPlayerTime(readFileSync(trackPath, 'utf8'), timeoutMs);
        if (remaining > 0) {
          timer = setTimeout(expire, remaining, ' since the first half passed');
          return;
        }
      }
      expire();
    }, timeoutMs);
    const finish = (code) => {
      clearTimeout(timer);
      try { rmSync(trackPath, { force: true }); } catch { /* ignore */ }
      done(timedOut ? 1 : (code ?? 1));
    };
    child.once('error', (err) => {
      console.error(err);
      finish(1);
    });
    child.once('close', (code) => finish(code));
  });
}

const isMain = process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
  const argv = process.argv.slice(2);
  let timeoutMs = 600_000;
  const patterns = [];
  for (let i = 0; i < argv.length; ++i) {
    if (argv[i] === '--timeout' && argv[i + 1]) {
      timeoutMs = Number(argv[++i]);
    } else {
      patterns.push(argv[i]);
    }
  }
  process.exitCode = await runNodeTests(patterns, { timeoutMs });
}
