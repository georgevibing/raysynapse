// SPDX-License-Identifier: MIT
// Agent-friendly commands and shared build/run machinery for starter projects:
// doctor, check, shot, compare, list, buildPlayer, acquireProjectLock.
// Every command returns a plain JSON-serialisable object with stable RS-* problem codes,
// bounded diagnostics (< 16 KB with full log file), absolute output paths, and bounded time.
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { delimiter, dirname, join, relative, resolve } from 'node:path';
import {
  SLANG,
  bundledTools,
  fetchSlang,
  findEmscripten,
  findSlang,
  findVisualStudio,
  studioEnvironment,
  which,
} from '../../tools/toolchain.mjs';
import { defaultBasisCacheDir } from '../../raysynapse/assets/basis.mjs';
import { findBrowser, hasLinuxHardwareGpu, killProcessTree, registerCleanup, runWebScript, runWebSmoke } from './browser.mjs';
import { judge, lightOf } from '../../packages/raysynapse/cli/judge.mjs';
import { comparePngFiles, decodePng } from './compare.mjs';
import {
  CODES,
  MAX_PROBLEMS,
  ProblemError,
  boundProblems,
  emscriptenInstallFix,
  makeProblem,
  parseBuildProblems,
  problemFromError,
  writeLogFile,
} from './errors.mjs';
import { readGame } from './import.mjs';
import { builtProgram } from './package.mjs';
import { modelsOf } from './publish.mjs';
import { compileScript, filmReport, loadScript, prepareFilms } from './script.mjs';

const windows = process.platform === 'win32';
const MAX_JSON_BYTES = 15500; // Strict margin under 16 KB (16384 bytes) for failed checks.
// Time limit in seconds for a build and what follows it, without --timeout. A first build takes about 5 minutes on a
// slow computer with 4 cores, and longer with sky and weather. A game that hangs has its own, shorter limit.
export const TIME_LIMIT = 1200;
// Longest delay of a timer in Node.js, 2^31 - 1 ms, in seconds.
export const MAX_TIMEOUT = Math.floor((2 ** 31 - 1) / 1000);
export const MAX_KEPT_RUNS = 5;
export const AUTO_RUN_SENTINEL = '.raysynapse-auto-run';

// Prune old auto-created per-run output directories and return the paths of those deleted. Only touches directories
// carrying AUTO_RUN_SENTINEL so an explicit --out folder is never deleted even if its name starts with prefix.
export function pruneRunDirs(parentDir, prefix, keep = MAX_KEPT_RUNS, log = () => {}) {
  const deleted = [];
  if (!existsSync(parentDir)) return deleted;
  try {
    const dirs = readdirSync(parentDir, { withFileTypes: true })
      .filter((e) => e.isDirectory() && e.name.startsWith(prefix) && existsSync(join(parentDir, e.name, AUTO_RUN_SENTINEL)))
      .map((e) => e.name)
      .sort()
      .reverse();
    for (const stale of dirs.slice(keep)) {
      const folder = join(parentDir, stale);
      rmSync(folder, { recursive: true, force: true });
      deleted.push(folder);
      log(`Deleted the earlier run ${folder}\n`);
    }
  } catch {
    // Non-fatal cleanup.
  }
  return deleted;
}

export function markAutoRunDir(dir) {
  mkdirSync(dir, { recursive: true });
  writeFileSync(join(dir, AUTO_RUN_SENTINEL), '');
}

export function resolveBasisDir(env = process.env) {
  return env.RAYSYNAPSE_BASIS_DIR ? resolve(process.cwd(), env.RAYSYNAPSE_BASIS_DIR) : defaultBasisCacheDir();
}

export function basisFetchFix(rendererRoot) {
  const script = rendererRoot ? resolve(rendererRoot, 'raysynapse/assets/basis.mjs') : 'raysynapse/assets/basis.mjs';
  return `Run: node "${script}" --fetch (or set RAYSYNAPSE_BASIS_DIR to a populated Basis cache folder).`;
}

export function absoluteBasisMessage(message, rendererRoot) {
  if (!rendererRoot) return message;
  const script = resolve(rendererRoot, 'raysynapse/assets/basis.mjs');
  return String(message).replace(/node\s+raysynapse\/assets\/basis\.mjs/g, `node "${script}"`);
}

// ---------- Project lock ----------

function pidAlive(pid) {
  if (!Number.isInteger(pid) || pid <= 0) return false;
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return error?.code === 'EPERM';
  }
}

export function acquireProjectLock(projectDir, command = 'check') {
  const outRoot = resolve(projectDir, 'out');
  mkdirSync(outRoot, { recursive: true });
  const lockPath = join(outRoot, '.dev-check.lock');
  const payload = JSON.stringify({ pid: process.pid, command, startedAt: new Date().toISOString() }) + '\n';

  for (let attempt = 0; attempt < 2; ++attempt) {
    try {
      writeFileSync(lockPath, payload, { flag: 'wx' });
      let released = false;
      const release = () => {
        if (released) return;
        released = true;
        unregister();
        try {
          const current = JSON.parse(readFileSync(lockPath, 'utf8'));
          if (current?.pid === process.pid) rmSync(lockPath, { force: true });
        } catch {
          // Lock already gone or unreadable.
        }
      };
      const unregister = registerCleanup(release);
      return { lockPath, release };
    } catch (error) {
      if (error?.code !== 'EEXIST') throw error;
      let holder = null;
      try { holder = JSON.parse(readFileSync(lockPath, 'utf8')); } catch { holder = null; }
      if (holder && pidAlive(holder.pid)) {
        const who = holder.command ? `./dev ${holder.command}` : 'another ./dev command';
        throw new ProblemError('RS-CLI-BUSY', `${who} is already running in this project (PID ${holder.pid}).`, {
          stage: 'setup',
          file: lockPath,
          fix: `Wait for PID ${holder.pid} to finish, or stop it before rerunning.`,
        });
      }
      // Stale lock from a crashed or killed run — remove and retry once.
      rmSync(lockPath, { force: true });
    }
  }
  throw new ProblemError('RS-CLI-BUSY', `Could not acquire project lock ${lockPath}.`, {
    stage: 'setup',
    file: lockPath,
  });
}

// ---------- Output size guard & problem compaction ----------

function dedupFixes(problems) {
  const seenFix = new Set();
  return problems.map((p) => {
    if (!p.fix) return p;
    const key = `${p.code}|${p.fix}`;
    if (seenFix.has(key)) {
      const { fix: _omit, ...rest } = p;
      void _omit;
      return rest;
    }
    seenFix.add(key);
    return p;
  });
}

export function fitJsonBudget(report, maxBytes = MAX_JSON_BYTES) {
  const size = () => Buffer.byteLength(JSON.stringify(report, null, 2), 'utf8');
  if (size() <= maxBytes) return report;

  // Step 0: drop inline shot `game` summaries if the summary alone overflows (full UTF-8 state remains in shot.state).
  if (Array.isArray(report.shots)) {
    for (let i = report.shots.length - 1; i >= 0 && size() > maxBytes; --i) {
      if (report.shots[i] && Object.hasOwn(report.shots[i], 'game')) {
        const { game: _omit, ...rest } = report.shots[i];
        void _omit;
        report.shots[i] = rest;
      }
    }
    if (size() <= maxBytes) return report;
  }

  // Step 1: omit repeated identical fix text for repeated codes.
  if (Array.isArray(report.problems)) report.problems = dedupFixes(report.problems);
  if (report.players) {
    for (const p of Object.values(report.players)) {
      if (Array.isArray(p?.problems)) p.problems = dedupFixes(p.problems);
    }
  }
  if (size() <= maxBytes) return report;

  // Step 2: trim trailing problems while keeping accurate dropped counts.
  while (size() > maxBytes) {
    let trimmed = false;
    if (Array.isArray(report.problems) && report.problems.length > 1) {
      report.problems.pop();
      report.dropped = (report.dropped ?? 0) + 1;
      trimmed = true;
    }
    if (report.players) {
      for (const p of Object.values(report.players)) {
        if (Array.isArray(p?.problems) && p.problems.length > 1) {
          p.problems.pop();
          p.dropped = (p.dropped ?? 0) + 1;
          trimmed = true;
        }
      }
    }
    if (!trimmed) break;
  }
  return report;
}

export function selectPreferredWindowsAdapter(adapters) {
  // Prefer high-performance discrete GPU; never select integrated AMD Radeon or Microsoft Basic software display adapters.
  const hardware = (adapters ?? []).filter((name) => !/microsoft basic/i.test(name));
  return hardware.find((name) => /nvidia|geforce|rtx|quadro|arc\b/i.test(name))
    ?? hardware.find((name) => !/radeon\(tm\) graphics/i.test(name))
    ?? hardware[0]
    ?? null;
}

export function defaultShotTarget(platform = process.platform) {
  return platform === 'win32' ? 'windows' : 'web';
}

// ---------- GPU & Doctor ----------

function probeGpuAdapters(env = process.env) {
  if (!windows) {
    if (process.platform === 'linux' && (env.RAYSYNAPSE_SOFTWARE_GPU === '1' || !hasLinuxHardwareGpu('linux'))) {
      return {
        ok: true,
        softwareAdapter: true,
        found: 'No Linux hardware GPU (/dev/dri/renderD* unavailable); headless web checks use Chromium software WebGPU (SwiftShader — frame timings are not hardware-representative)',
        adapters: [],
        requiredFor: ['windows'],
        fix: null,
      };
    }
    return {
      ok: true,
      found: 'Hardware WebGPU adapter checked when browser launches',
      adapters: [],
      requiredFor: ['windows'],
      fix: null,
    };
  }
  const ps = join(env.SystemRoot ?? 'C:\\Windows', 'System32\\WindowsPowerShell\\v1.0\\powershell.exe');
  if (!existsSync(ps)) {
    return {
      ok: false,
      found: null,
      adapters: [],
      requiredFor: ['windows'],
      fix: 'Ensure a Direct3D 12 (Feature Level 12.0, Shader Model 6.5) hardware graphics adapter is installed.',
    };
  }
  const run = spawnSync(ps, ['-NoProfile', '-NonInteractive', '-Command', '(Get-CimInstance Win32_VideoController).Name'], {
    encoding: 'utf8',
    windowsHide: true,
    timeout: 5000,
    env,
  });
  if (run.status !== 0 || !run.stdout?.trim()) {
    return {
      ok: false,
      found: null,
      adapters: [],
      requiredFor: ['windows'],
      fix: 'Could not query Windows graphics adapters. Check graphics drivers and Direct3D 12 support.',
    };
  }
  const adapters = run.stdout.split(/\r?\n/).map((line) => line.trim()).filter(Boolean);
  const preferred = selectPreferredWindowsAdapter(adapters);
  return {
    ok: Boolean(preferred),
    found: preferred,
    adapters,
    requiredFor: ['windows'],
    fix: preferred ? null : 'Install a Direct3D 12 hardware GPU driver.',
  };
}

export async function runDoctor(project, context, { env = process.env } = {}) {
  const projectDir = resolve(project);
  const nodeMajor = Number.parseInt(process.versions.node, 10);
  const nodeOk = nodeMajor >= 24;
  const gitPath = which('git', env);

  const rendererOk = Boolean(context.root && existsSync(join(context.root, 'raysynapse/CMakeLists.txt')));
  const rendererDesc = context.pinned
    ? `${resolve(context.root)} (pinned ${String(context.revision ?? '').slice(0, 12)})`
    : `${resolve(context.root)} (local via raysynapse.local.json)`;

  // Visual Studio / MSVC x64 toolchain check on Windows (cached for build reuse).
  let cppCheck;
  let bundled = {};
  let cachedVsEnv = null;
  let cachedStudio = null;
  if (windows) {
    const studio = findVisualStudio(env);
    cachedStudio = studio;
    if (!studio) {
      cppCheck = { ok: false, found: null, requiredFor: ['windows'], fix: CODES['RS-SETUP-VS'].fix };
    } else {
      bundled = bundledTools(studio);
      try {
        const vsEnv = await studioEnvironment(studio, env);
        const cl = which('cl', vsEnv);
        if (cl) {
          cachedVsEnv = vsEnv;
          cppCheck = { ok: true, found: `${studio} (${cl})`, requiredFor: ['windows'], fix: null };
        } else {
          cppCheck = { ok: false, found: `${studio} (cl.exe not found)`, requiredFor: ['windows'], fix: CODES['RS-SETUP-VS'].fix };
        }
      } catch (error) {
        cppCheck = { ok: false, found: `${studio} (${error.summary ?? error.message})`, requiredFor: ['windows'], fix: CODES['RS-SETUP-VS'].fix };
      }
    }
  } else {
    cppCheck = { ok: true, found: 'Windows player builds on Windows only (use --web here)', requiredFor: ['windows'], fix: null };
  }

  const findBuildTool = (name) => which(name, env) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
  const cmakePath = findBuildTool('cmake');
  const ninjaPath = findBuildTool('ninja');
  const emscriptenPath = findEmscripten(env);

  let slangCheck;
  try {
    const slangPath = findSlang(env, context.tools);
    if (slangPath) {
      slangCheck = { ok: true, found: slangPath, requiredFor: ['windows', 'web'], fix: null };
    } else {
      // Slang auto-downloads on first build; not a setup failure.
      slangCheck = {
        ok: true,
        found: `Auto-downloads Slang ${SLANG.version} on first build`,
        requiredFor: ['windows', 'web'],
        fix: null,
      };
    }
  } catch (error) {
    slangCheck = { ok: false, found: null, requiredFor: ['windows', 'web'], fix: error.message };
  }

  const browser = findBrowser(projectDir, context.root, env);
  const gpu = probeGpuAdapters(env);

  const checks = {
    node: { ok: nodeOk, found: `${process.version} (${process.execPath})`, requiredFor: ['windows', 'web'], fix: nodeOk ? null : CODES['RS-SETUP-NODE'].fix },
    git: { ok: Boolean(gitPath), found: gitPath, requiredFor: ['upgrade'], fix: gitPath ? null : CODES['RS-SETUP-GIT'].fix },
    renderer: {
      ok: rendererOk,
      found: rendererOk ? rendererDesc : null,
      root: context.root ? resolve(context.root) : null,
      pinned: Boolean(context.pinned),
      revision: context.revision ?? null,
      requiredFor: ['windows', 'web'],
      fix: rendererOk ? null : CODES['RS-SETUP-LOCAL-MISSING'].fix,
    },
    cpp: cppCheck,
    cmake: { ok: Boolean(cmakePath), found: cmakePath, requiredFor: ['windows', 'web'], fix: cmakePath ? null : CODES['RS-SETUP-CMAKE'].fix },
    ninja: { ok: Boolean(ninjaPath), found: ninjaPath, requiredFor: ['windows', 'web'], fix: ninjaPath ? null : CODES['RS-SETUP-NINJA'].fix },
    emscripten: { ok: Boolean(emscriptenPath), found: emscriptenPath, requiredFor: ['web'], fix: emscriptenPath ? null : emscriptenInstallFix() },
    slang: slangCheck,
    browser: { ok: browser.ok, found: browser.found, requiredFor: ['web'], fix: browser.fix },
    gpu,
  };

  const windowsReady = windows && checks.node.ok && checks.renderer.ok && checks.cpp.ok && checks.cmake.ok && checks.ninja.ok && checks.slang.ok && checks.gpu.ok;
  const webReady = checks.node.ok && checks.renderer.ok && checks.emscripten.ok && checks.cmake.ok && checks.ninja.ok && checks.slang.ok && checks.browser.ok;
  const readyPlayers = [...(windowsReady ? ['windows'] : []), ...(webReady ? ['web'] : [])];
  const defaultPlayer = windows ? 'windows' : 'web';

  const problems = [];
  const checkToCode = [
    ['node', 'RS-SETUP-NODE', 'Node.js 24 or newer is required.'],
    ['git', 'RS-SETUP-GIT', 'git was not found on PATH.'],
    ['renderer', 'RS-SETUP-LOCAL-MISSING', 'Configured RaySynapse renderer was not found.'],
    ['cpp', 'RS-SETUP-VS', 'Visual Studio C++ toolchain is unavailable.'],
    ['cmake', 'RS-SETUP-CMAKE', 'CMake 3.28 or newer was not found.'],
    ['ninja', 'RS-SETUP-NINJA', 'Ninja was not found.'],
    ['emscripten', 'RS-SETUP-EMSCRIPTEN', 'Emscripten SDK was not found.'],
    ['slang', 'RS-SETUP-SLANG', `Slang ${SLANG.version} is misconfigured.`],
    ['browser', 'RS-SETUP-BROWSER', 'Playwright or Chromium for headless WebGPU checks was not found.'],
  ];
  for (const [key, code, message] of checkToCode) {
    if (!checks[key].ok) {
      problems.push(makeProblem(code, { stage: 'setup', message, fix: checks[key].fix }));
    }
  }
  if (!checks.gpu.ok) {
    problems.push(makeProblem('RS-RUN-START', { stage: 'setup', message: 'No hardware graphics adapter was detected.', fix: checks.gpu.fix }));
  }

  return {
    ok: readyPlayers.includes(defaultPlayer),
    command: 'doctor',
    platform: process.platform,
    project: projectDir,
    defaultPlayer,
    readyPlayers,
    checks,
    ready: { windows: windowsReady, web: webReady },
    problems,
    _browser: browser,
    _vsEnv: cachedVsEnv,
    _studio: cachedStudio,
  };
}

export function setupProblemsFor(doctorReport, target) {
  const problems = [];
  const need = (key, code, message) => {
    if (!doctorReport.checks[key].ok)
      problems.push(makeProblem(code, { stage: 'setup', message, fix: doctorReport.checks[key].fix }));
  };
  need('node', 'RS-SETUP-NODE', 'Node.js 24 or newer is required.');
  need('renderer', 'RS-SETUP-LOCAL-MISSING', 'Configured RaySynapse renderer was not found.');
  need('cmake', 'RS-SETUP-CMAKE', 'CMake 3.28 or newer was not found.');
  need('ninja', 'RS-SETUP-NINJA', 'Ninja was not found.');
  need('slang', 'RS-SETUP-SLANG', `Slang ${SLANG.version} is misconfigured.`);
  if (target === 'windows') {
    if (!windows) {
      problems.push(makeProblem('RS-CLI-TARGET', { stage: 'setup', message: 'The Windows player can only run on Windows.' }));
    } else {
      need('cpp', 'RS-SETUP-VS', 'Visual Studio C++ toolchain is unavailable.');
    }
  } else {
    need('emscripten', 'RS-SETUP-EMSCRIPTEN', 'Emscripten SDK was not found.');
    need('browser', 'RS-SETUP-BROWSER', 'Playwright or Chromium for headless WebGPU checks was not found.');
  }
  return problems;
}

// ---------- Shared subprocess, importer & builder ----------

// Run a child process capturing stdout+stderr, stripping RS_FRAME progress lines,
// registering SIGINT/SIGTERM cleanup, and killing the process tree on timeout.
function spawnCaptured(file, args, { cwd, env, timeoutMs = TIME_LIMIT * 1000, mirror = null, trackFrames = false } = {}) {
  return new Promise((done) => {
    const child = spawn(file, args, { cwd, env, stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true });
    let stdout = '', stderr = '', timedOut = false, settled = false, lastFrame = 0, outBuf = '';
    const kill = () => {
      if (child.pid) killProcessTree(child.pid);
      else try { child.kill('SIGKILL'); } catch { /* exited */ }
    };
    const unregister = registerCleanup(kill);
    const timer = timeoutMs > 0 ? setTimeout(() => {
      timedOut = true;
      kill();
    }, timeoutMs) : null;
    const finish = (result) => {
      if (settled) return;
      settled = true;
      if (timer) clearTimeout(timer);
      unregister();
      done({ ...result, lastFrame });
    };
    child.stdout.on('data', (chunk) => {
      const text = chunk.toString('utf8');
      if (!trackFrames) {
        stdout += text;
        mirror?.(text);
        return;
      }
      outBuf += text;
      const lines = outBuf.split('\n');
      outBuf = lines.pop() ?? '';
      for (const raw of lines) {
        const m = /^RS_FRAME\s+(\d+)\r?$/.exec(raw);
        if (m) {
          const n = Number(m[1]);
          if (n > lastFrame) lastFrame = n;
        } else {
          stdout += raw + '\n';
          mirror?.(raw + '\n');
        }
      }
    });
    child.stderr.on('data', (chunk) => {
      const text = chunk.toString('utf8');
      stderr += text;
      mirror?.(text);
    });
    child.once('error', (error) => finish({ code: 1, stdout, stderr, timedOut, error }));
    child.once('exit', (code, signal) => {
      if (outBuf) {
        const m = /^RS_FRAME\s+(\d+)\r?$/.exec(outBuf);
        if (m) lastFrame = Math.max(lastFrame, Number(m[1]));
        else { stdout += outBuf; mirror?.(outBuf); }
      }
      finish({ code: code ?? 1, signal, stdout, stderr, timedOut, error: null });
    });
  });
}

export function ensureImporter(root, env = process.env, log = () => {}, toStderr = true) {
  if (['@gltf-transform/core', 'raysynapse-readers'].every((name) => existsSync(join(root, 'node_modules', name, 'package.json')))) return;
  const { packageManager } = JSON.parse(readFileSync(join(root, 'package.json'), 'utf8'));
  log(`Installing the model importer once in ${root}\n`);
  const args = ['install', '--frozen-lockfile', '--ignore-scripts'];
  const pnpm = which('pnpm', env), npm = which('npm', env);
  const [file, all] = pnpm ? [pnpm, args] : [npm, ['exec', '--yes', '--', packageManager, ...args]];
  const stdio = toStderr ? ['ignore', 'pipe', 'pipe'] : 'inherit';
  const result = file && (windows && /\.(cmd|bat)$/i.test(file)
    ? spawnSync(env.ComSpec ?? 'cmd.exe', ['/d', '/s', '/c', `""${file}" ${all.join(' ')}"`], { cwd: root, stdio, windowsVerbatimArguments: true })
    : spawnSync(file, all, { cwd: root, stdio }));
  if (toStderr && result?.stdout) process.stderr.write(result.stdout);
  if (toStderr && result?.stderr) process.stderr.write(result.stderr);
  if (!result || result.status !== 0) {
    throw new ProblemError('RS-SETUP-IMPORTER', 'The model importer could not be installed.', {
      stage: 'setup',
      fix: `Run pnpm install --frozen-lockfile in ${root} (install pnpm with npm install --global pnpm).`,
    });
  }
}

export async function resolveBuildTools(projectDir, context, target, { env = process.env, cachedVsEnv = null, cachedStudio = null, log = () => {}, toStderr = true } = {}) {
  const web = target === 'web';
  const studio = cachedStudio ?? (windows ? findVisualStudio(env) : null);
  if (!web && !studio) {
    throw new ProblemError('RS-SETUP-VS', 'Visual Studio with C++ was not found.', {
      stage: 'setup',
      fix: CODES['RS-SETUP-VS'].fix,
    });
  }
  const buildEnv = web ? { ...env } : (cachedVsEnv ?? await studioEnvironment(studio, env));
  const bundled = studio ? bundledTools(studio) : {};
  const find = (name) => which(name, buildEnv) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
  const cmake = find('cmake');
  const ninja = find('ninja');
  if (!cmake) throw new ProblemError('RS-SETUP-CMAKE', 'CMake 3.28 or newer was not found.', { stage: 'setup', fix: CODES['RS-SETUP-CMAKE'].fix });
  if (!ninja) throw new ProblemError('RS-SETUP-NINJA', 'Ninja was not found.', { stage: 'setup', fix: CODES['RS-SETUP-NINJA'].fix });
  const emscripten = web ? findEmscripten(env) : null;
  const toolchain = emscripten && join(emscripten, 'cmake/Modules/Platform/Emscripten.cmake');
  if (web && !toolchain) {
    throw new ProblemError('RS-SETUP-EMSCRIPTEN', 'Emscripten was not found.', {
      stage: 'setup',
      fix: emscriptenInstallFix(),
    });
  }
  let slangc;
  try {
    slangc = await fetchSlang(buildEnv, (line) => log(String(line) + '\n'), context.tools);
  } catch (error) {
    throw new ProblemError('RS-SETUP-SLANG', error.summary ?? error.message, {
      stage: 'setup',
      fix: error.hints?.join(' ') || CODES['RS-SETUP-SLANG'].fix,
    });
  }
  const modelsDir = join(projectDir, 'models');
  if (existsSync(modelsDir) && modelsOf(projectDir).length)
    ensureImporter(context.root, env, log, toStderr);
  const library = process.platform === 'darwin' ? 'DYLD_LIBRARY_PATH' : 'LD_LIBRARY_PATH';
  const childEnv = windows ? buildEnv : { ...buildEnv, [library]: [resolve(dirname(slangc), '../lib'), buildEnv[library]].filter(Boolean).join(delimiter) };
  return { cmake, ninja, toolchain, slangc, childEnv };
}

/** Runs a build with a time limit. One that takes too long comes with the problem to report: how far it got and how to go on. */
export async function runBuild(file, args, { cwd, env, timeoutMs, limitSeconds, clean = false, mirror = null }) {
  const built = await spawnCaptured(file, args, { cwd, env, timeoutMs, mirror });
  if (!built.timedOut) return built;
  const steps = [...built.stdout.matchAll(/^\[(\d+)\/(\d+)\]/gm)].at(-1), limit = limitSeconds ?? Math.round(timeoutMs / 1000);
  return { ...built, problem: {
    message: `Build timed out (limit ${limit} s)${steps ? ` after step ${steps[1]} of ${steps[2]}` : ''}.`,
    fix: `Run the same command again${clean ? ' without --clean' : ''}, it goes on where it stopped. Or give it more time with --timeout ${Math.min(MAX_TIMEOUT, Math.max(TIME_LIMIT, 2 * limit))}.`,
  } };
}

// Single shared builder for both interactive/live runs (capture=false) and structured runs (capture=true).
export async function buildPlayer(project, context, target, {
  clean = false,
  capture = true,
  textures = 'fast',
  timeoutMs = TIME_LIMIT * 1000,
  limitSeconds = undefined,
  log = () => {},
  env = process.env,
  cachedVsEnv = null,
  cachedStudio = null,
  logFile = null,
  maxProblems = MAX_PROBLEMS,
  json = false,
} = {}) {
  const web = target === 'web';
  const startMs = Date.now();
  const projectDir = resolve(project);
  const folder = resolve(projectDir, 'out', target);
  const player = join(folder, 'player');
  const resolvedLogPath = logFile ? resolve(logFile) : resolve(projectDir, 'out', `${target}-build.log`);

  // Pre-validate game.json so syntax/key errors report immediately at stage='import'.
  try {
    readGame(projectDir);
  } catch (error) {
    if (!capture) throw problemFromError(error, 'import', 'RS-IMPORT-GAME-VALUE');
    const problem = problemFromError(error, 'import', 'RS-IMPORT-GAME-VALUE');
    const savedLog = writeLogFile(resolvedLogPath, `${problem.code}: ${problem.message}\n${problem.fix ?? ''}\n`);
    return {
      ok: false, stage: 'import', folder, player, durationMs: Date.now() - startMs,
      problems: [problem], dropped: 0, log: savedLog,
    };
  }

  // Always decide Basis transcoder + cache explicitly so a stale CMakeCache can never
  // pair compressed packs with RAYSYNAPSE_BASIS_TRANSCODER=OFF.
  const basisDir = resolveBasisDir(env);
  const hasBasisCpp = existsSync(join(basisDir, 'transcoder/basisu_transcoder.cpp'));
  if (textures === 'compressed' && !hasBasisCpp) {
    const err = new ProblemError(
      'RS-BUILD-BASIS-CACHE',
      `Cannot build compressed textures: Basis Universal transcoder cache is missing in ${basisDir}.`,
      {
        stage: 'setup',
        file: basisDir,
        fix: basisFetchFix(context.root),
      },
    );
    if (!capture) throw err;
    const problem = problemFromError(err, 'setup', 'RS-BUILD-BASIS-CACHE');
    const savedLog = writeLogFile(resolvedLogPath, `${problem.code}: ${problem.message}\n${problem.fix ?? ''}\n`);
    return {
      ok: false, stage: 'setup', folder, player, durationMs: Date.now() - startMs,
      problems: [problem], dropped: 0, log: savedLog,
    };
  }
  const enableTranscoder = textures === 'compressed' || hasBasisCpp;

  let tools;
  try {
    tools = await resolveBuildTools(projectDir, context, target, {
      env, cachedVsEnv, cachedStudio, log, toStderr: capture || json,
    });
  } catch (error) {
    if (!capture) throw error;
    const problem = problemFromError(error, 'setup', 'RS-SETUP-VS');
    const savedLog = writeLogFile(resolvedLogPath, `${problem.code}: ${problem.message}\n${problem.fix ?? ''}\n`);
    return {
      ok: false, stage: 'setup', folder, player, durationMs: Date.now() - startMs,
      problems: [problem], dropped: 0, log: savedLog,
    };
  }

  if (clean) rmSync(folder, { recursive: true, force: true });
  const cfgArgs = [
    '-S', projectDir, '-B', folder, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    `-DCMAKE_MAKE_PROGRAM=${tools.ninja}`,
    `-DRAYSYNAPSE_ROOT=${context.root.replaceAll('\\', '/')}`,
    `-DSLANGC=${tools.slangc}`,
    `-DNODE_EXECUTABLE=${process.execPath}`,
    `-DGAME_TEXTURES=${textures}`,
    `-DRAYSYNAPSE_BASIS_TRANSCODER=${enableTranscoder ? 'ON' : 'OFF'}`,
    `-DRAYSYNAPSE_BASIS_CACHE_DIR=${hasBasisCpp ? basisDir.replaceAll('\\', '/') : ''}`,
    ...(tools.toolchain ? [`-DCMAKE_TOOLCHAIN_FILE=${tools.toolchain}`] : []),
  ];

  const mirror = capture ? log : (chunk) => (json ? process.stderr : process.stdout).write(chunk);
  const timeoutDesc = limitSeconds !== undefined ? `limit ${limitSeconds} s` : `${timeoutMs} ms`;
  const configured = await spawnCaptured(tools.cmake, cfgArgs, { cwd: projectDir, env: tools.childEnv, timeoutMs, mirror });
  const cfgLog = configured.stdout + '\n' + configured.stderr;
  if (configured.timedOut) {
    const savedLog = writeLogFile(resolvedLogPath, cfgLog);
    const problem = makeProblem('RS-RUN-TIMEOUT', { stage: 'build', message: `CMake configure timed out (${timeoutDesc}).` });
    if (!capture) throw new ProblemError('RS-RUN-TIMEOUT', problem.message, { stage: 'build' });
    return { ok: false, stage: 'build', folder, player, durationMs: Date.now() - startMs, problems: [problem], dropped: 0, log: savedLog };
  }
  if (configured.code !== 0) {
    const savedLog = writeLogFile(resolvedLogPath, cfgLog);
    const parsed = parseBuildProblems(cfgLog, projectDir, { maxProblems });
    const problems = parsed.problems.map((p) => (p.code === 'RS-BUILD-FAILED' ? { ...p, code: 'RS-BUILD-CONFIGURE' } : p));
    if (!capture) throw new ProblemError(problems[0]?.code ?? 'RS-BUILD-CONFIGURE', 'The project could not be configured. Read the first error above.', { stage: parsed.stage, fix: 'If tools or folders moved, run the same command with --clean.' });
    return { ok: false, stage: parsed.stage, folder, player, durationMs: Date.now() - startMs, problems, dropped: parsed.dropped, log: savedLog };
  }

  const built = await runBuild(tools.cmake, ['--build', folder], { cwd: projectDir, env: tools.childEnv, timeoutMs, limitSeconds, clean, mirror });
  const fullLog = cfgLog + '\n' + built.stdout + '\n' + built.stderr;
  if (built.timedOut) {
    const savedLog = writeLogFile(resolvedLogPath, fullLog);
    const problem = makeProblem('RS-RUN-TIMEOUT', { stage: 'build', ...built.problem });
    if (!capture) throw new ProblemError('RS-RUN-TIMEOUT', problem.message, { stage: 'build', fix: problem.fix });
    return { ok: false, stage: 'build', folder, player, durationMs: Date.now() - startMs, problems: [problem], dropped: 0, log: savedLog };
  }
  if (built.code !== 0) {
    const savedLog = writeLogFile(resolvedLogPath, fullLog);
    const parsed = parseBuildProblems(built.stdout + '\n' + built.stderr, projectDir, { maxProblems });
    if (!capture) throw new ProblemError(parsed.problems[0]?.code ?? 'RS-BUILD-FAILED', 'The build failed. Fix the first error above and run again.', { stage: parsed.stage, fix: 'The last working player was kept.' });
    return { ok: false, stage: parsed.stage, folder, player, durationMs: Date.now() - startMs, problems: parsed.problems, dropped: parsed.dropped, log: savedLog };
  }

  const result = {
    ok: true,
    stage: null,
    folder,
    player,
    program: web ? null : builtProgram(player),
    entry: web ? join(player, 'index.html') : null,
    durationMs: Date.now() - startMs,
    problems: [],
    dropped: 0,
    log: null,
  };

  if (!capture) {
    const environment = { env: tools.childEnv, cwd: projectDir };
    const make = (targets) => new Promise((done) => {
      const child = spawn(tools.cmake, ['--build', folder, ...(targets.length ? ['--target', ...targets] : [])], { ...environment, stdio: ['ignore', 'pipe', 'pipe'] });
      let output = '';
      const outStream = json ? process.stderr : process.stdout;
      for (const stream of [child.stdout, child.stderr])
        stream.on('data', (part) => {
          output += part;
          outStream.write(part);
        });
      child.once('error', (error) => done({ ok: false, output: error.message })).once('exit', (code) => done({ ok: code === 0, output }));
    });
    const listed = spawnSync(tools.cmake, ['--build', folder, '--target', 'help'], { ...environment, encoding: 'utf8' }).stdout ?? '';
    const targets = ['content', ...new Set([...listed.matchAll(/^(?:.*[\\/])?(game-material-[\w-]+): phony/gm)].map((match) => match[1]))];
    return { ...result, make, targets };
  }
  return result;
}

export const buildPlayerCaptured = (project, context, target, opts = {}) =>
  buildPlayer(project, context, target, { ...opts, capture: true });

// ---------- Shared Windows player runner ----------

function parseD3D12DebugMessages(stderr) {
  const problems = [];
  for (const raw of String(stderr ?? '').split(/\r?\n/)) {
    const line = raw.trim();
    if (/^(?:gpu: )?D3D12 \[\d+\]/.test(line) || /^D3D12 (?:ERROR|WARNING|CORRUPTION):/i.test(line)) {
      problems.push(makeProblem('RS-RUN-D3D12-DEBUG', { stage: 'run', message: line }));
    }
  }
  return problems;
}

// Statistics of a picture and warnings about them. They never fail a check: a night scene is legitimately dark.
export function lookAt(screenshot) {
  if (!screenshot || !existsSync(screenshot)) return {};
  try {
    const { data } = decodePng(readFileSync(screenshot)), light = lightOf(data, Math.max(1, Math.floor(data.length / 4 / 60000)));
    return { light, hints: judge(light) };
  } catch {
    return {}; // The missing or unreadable picture is reported as a problem of its own.
  }
}

function prettyFormatStateFile(filePath) {
  if (!existsSync(filePath)) return false;
  try {
    const parsed = JSON.parse(readFileSync(filePath, 'utf8'));
    writeFileSync(filePath, JSON.stringify(parsed, null, 2) + '\n');
    return true;
  } catch {
    return false;
  }
}

function formatWindowsException(report, stage, frames, projectDir) {
  const raw = String(report.error || '');
  const phase = report.phase || (stage === 'start' ? 'createGame' : 'Game::update');
  // Parse source file:line if debug info or exception message includes one; otherwise state plainly it is unknown.
  const loc = /([^\s(]+\.(?:cpp|hpp|h))[:(](\d+)/i.exec(raw);
  const file = loc ? resolve(projectDir, loc[1]) : undefined;
  const line = loc ? Number(loc[2]) : undefined;
  const whereNote = file ? '' : ' (source file/line unavailable without debug symbols)';
  const message = `Unhandled C++ exception in ${phase} at frame ${frames}${whereNote}: ${raw}`;
  const code = stage === 'start' ? 'RS-RUN-START' : 'RS-RUN-EXCEPTION';
  return makeProblem(code, { stage, file, line, message });
}

export async function runWindowsPlayer({ project, player, args, reportPath, logPath, timeoutMs, limitSeconds, log, locale = 'en-US' }) {
  const exe = builtProgram(player);
  const absReport = resolve(reportPath);
  rmSync(absReport, { force: true });
  mkdirSync(dirname(absReport), { recursive: true });
  const runEnv = { ...process.env, LANG: `${locale.replace('-', '_')}.UTF-8`, LC_ALL: `${locale.replace('-', '_')}.UTF-8` };
  const run = await spawnCaptured(exe, args, { cwd: project, env: runEnv, timeoutMs, mirror: log, trackFrames: true });
  const rawLog = [run.stdout, run.stderr].filter(Boolean).join('\n');
  const debugProblems = parseD3D12DebugMessages(run.stderr);
  let report = null;
  if (existsSync(absReport)) {
    try { report = JSON.parse(readFileSync(absReport, 'utf8')); } catch { report = null; }
  }
  const frames = Math.max(report?.frames ?? 0, run.lastFrame ?? 0);
  if (run.timedOut) {
    const limitDesc = limitSeconds !== undefined ? `the ${limitSeconds} s timeout limit` : `${timeoutMs} ms`;
    const msg = `Windows player timed out after ${limitDesc} at frame ${frames}.`;
    const savedLog = writeLogFile(logPath, rawLog || `${msg}\n`);
    return {
      ok: false, stage: 'run', frames, medianMs: 0, worstMs: 0, adapter: report?.adapter ?? '',
      report, rawLog, log: savedLog, dropped: 0,
      problems: [makeProblem('RS-RUN-TIMEOUT', {
        stage: 'run',
        message: msg,
      })],
    };
  }
  if (run.code !== 0) {
    const savedLog = writeLogFile(logPath, rawLog || `Windows player exited with code ${run.code}.\n`);
    const stage = report?.stage === 'run' || frames > 0 ? 'run' : 'start';
    const rawProblems = [...debugProblems];
    const message = report?.error || run.stderr.trim().split(/\r?\n/).find(Boolean) || `Windows player exited with code ${run.code}.`;
    if (!rawProblems.length || !/D3D12 validation error/i.test(message)) {
      if (report?.error) {
        rawProblems.push(formatWindowsException(report, stage, frames, project));
      } else {
        rawProblems.push(makeProblem('RS-RUN-CRASH', { stage, message }));
      }
    }
    const { problems, dropped } = boundProblems(rawProblems);
    return {
      ok: false, stage, frames,
      medianMs: Math.round((report?.medianMs ?? 0) * 1000) / 1000,
      worstMs: Math.round((report?.worstMs ?? 0) * 1000) / 1000,
      adapter: report?.adapter ?? '',
      report, rawLog, log: savedLog, dropped, problems,
    };
  }
  const { problems, dropped } = boundProblems(debugProblems);
  const savedLog = problems.length ? writeLogFile(logPath, rawLog) : null;
  return {
    ok: problems.length === 0,
    stage: problems.length ? 'run' : null,
    frames: report?.frames ?? frames,
    medianMs: Math.round((report?.medianMs ?? 0) * 1000) / 1000,
    worstMs: Math.round((report?.worstMs ?? 0) * 1000) / 1000,
    adapter: report?.adapter ?? '',
    report, rawLog, log: savedLog, dropped, problems,
  };
}

// Build a concise top-level pointer problem for a failing player in `check` so
// `ok: false` always has a non-empty top-level `problems` array without duplicating
// the full per-player list stored under `players.<target>.problems`.
function playerPointerProblem(target, stage, list, dropped = 0) {
  const first = list?.[0];
  if (!first) {
    return makeProblem('RS-RUN-CRASH', {
      stage: stage ?? 'run',
      message: `${target} failed at stage "${stage ?? 'run'}" (see players.${target}.problems).`,
    });
  }
  const total = list.length + dropped;
  const suffix = total > 1
    ? ` (+${total - 1} more in players.${target}.problems)`
    : ` (details in players.${target}.problems)`;
  return makeProblem(first.code, {
    stage: first.stage ?? stage,
    file: first.file,
    line: first.line,
    column: first.column,
    message: `${target}: ${first.message}${suffix}`,
    fix: first.fix,
  });
}

// ---------- check, shot, list ----------

export async function runCheck(project, context, options = {}) {
  const projectDir = resolve(project);
  const frames = options.frames ?? 60;
  const locale = options.locale || process.env.RAYSYNAPSE_LOCALE || 'en-US';
  // Explicit --out resolves against process.cwd(); omitted --out uses a unique per-run dir and prunes old ones.
  const autoOut = !options.out;
  const outDir = options.out
    ? resolve(process.cwd(), options.out)
    : resolve(projectDir, 'out/check', `run-${Date.now()}-${process.pid}`);
  // Whole-command deadline shared across build and run stages (with a 90 s default run cap when --timeout is omitted).
  const totalTimeoutSec = options.timeout ?? TIME_LIMIT;
  const totalTimeoutMs = totalTimeoutSec * 1000;
  const commandDeadline = Date.now() + totalTimeoutMs;
  const remainingMs = () => commandDeadline - Date.now();
  const runCapMs = options.timeout !== undefined ? totalTimeoutMs : (options.runTimeout ?? 90) * 1000;
  const debug = options.debug !== false;
  const disableWebgpu = Boolean(options.disableWebgpu || process.env.RAYSYNAPSE_DISABLE_WEBGPU === '1');
  const maxPercent = options.maxPercent ?? 0.5;
  // Chromium High can differ by one code between launches of the same build. Count pixels beyond the threshold,
  // retaining maxDiff even on a passing comparison.
  const compareThreshold = options.threshold ?? 2;
  const log = options.log ?? (() => {});

  const lock = acquireProjectLock(projectDir, 'check');
  try {
    let deletedRuns = [];
    if (autoOut) {
      deletedRuns = pruneRunDirs(resolve(projectDir, 'out/check'), 'run-', MAX_KEPT_RUNS - 1, log);
      markAutoRunDir(outDir);
    }
    const doctorReport = await runDoctor(projectDir, context);
    let targets;
    if (options.all) targets = windows ? ['windows', 'web'] : ['web'];
    else if (options.windows) targets = ['windows'];
    else if (options.web) targets = ['web'];
    else targets = windows ? (doctorReport.ready.windows || !doctorReport.ready.web ? ['windows'] : ['web']) : ['web'];

    const perPlayerMax = targets.length > 1 ? 10 : MAX_PROBLEMS;
    const players = {};
    const topSummaryProblems = [];
    let extraDropped = 0;
    let firstLog = null;

    for (const target of targets) {
      const t0 = Date.now();
      const targetLogPath = join(outDir, `${target}.log`);
      const setupProblems = setupProblemsFor(doctorReport, target);
      if (setupProblems.length) {
        players[target] = {
          ok: false, stage: 'setup', frames: 0, medianMs: 0, worstMs: 0, adapter: '',
          screenshot: null, state: null, durationMs: Date.now() - t0, dropped: 0, problems: setupProblems,
        };
        topSummaryProblems.push(playerPointerProblem(target, 'setup', setupProblems));
        continue;
      }
      const leftForBuild = remainingMs();
      if (leftForBuild <= 0) {
        const timeoutProb = makeProblem('RS-RUN-TIMEOUT', {
          stage: 'run',
          message: `Whole-command timeout (${totalTimeoutSec} s) expired before starting ${target}.`,
        });
        players[target] = {
          ok: false, stage: 'run', frames: 0, medianMs: 0, worstMs: 0, adapter: '',
          screenshot: null, state: null, durationMs: Date.now() - t0, dropped: 0, problems: [timeoutProb],
        };
        topSummaryProblems.push(playerPointerProblem(target, 'run', [timeoutProb]));
        continue;
      }
      const built = await buildPlayer(projectDir, context, target, {
        clean: Boolean(options.clean), capture: true, timeoutMs: leftForBuild, limitSeconds: totalTimeoutSec, log,
        cachedVsEnv: doctorReport._vsEnv, cachedStudio: doctorReport._studio,
        logFile: targetLogPath, maxProblems: perPlayerMax,
      });
      if (!built.ok) {
        if (!firstLog && built.log) firstLog = built.log;
        extraDropped += built.dropped;
        players[target] = {
          ok: false, stage: built.stage, frames: 0, medianMs: 0, worstMs: 0, adapter: '',
          screenshot: null, state: null, durationMs: Date.now() - t0,
          dropped: built.dropped,
          ...(built.log ? { log: built.log } : {}),
          problems: built.problems,
        };
        topSummaryProblems.push(playerPointerProblem(target, built.stage, built.problems, built.dropped));
        continue;
      }
      const remAfterBuild = remainingMs();
      const leftForRun = Math.min(runCapMs, remAfterBuild);
      const runLimitSeconds = options.timeout !== undefined ? totalTimeoutSec : (remAfterBuild < runCapMs ? totalTimeoutSec : Math.round(runCapMs / 1000));
      if (leftForRun <= 0) {
        const timeoutProb = makeProblem('RS-RUN-TIMEOUT', {
          stage: 'run',
          message: `Whole-command timeout (${totalTimeoutSec} s) expired after building ${target}.`,
        });
        players[target] = {
          ok: false, stage: 'run', frames: 0, medianMs: 0, worstMs: 0, adapter: '',
          screenshot: null, state: null, durationMs: Date.now() - t0, dropped: 0, problems: [timeoutProb],
        };
        topSummaryProblems.push(playerPointerProblem(target, 'run', [timeoutProb]));
        continue;
      }
      const pngPath = join(outDir, `${target}.png`);
      const statePath = join(outDir, `${target}.state.json`);
      const reportPath = join(outDir, `${target}.report.json`);
      let run;
      if (target === 'windows') {
        rmSync(pngPath, { force: true });
        rmSync(statePath, { force: true });
        mkdirSync(dirname(pngPath), { recursive: true });
        const winArgs = [
          '--smoke', String(frames),
          '--capture', pngPath,
          '--state', statePath,
          '--report', reportPath,
          '--locale', locale,
          ...(debug ? ['--debug'] : []),
        ];
        const res = await runWindowsPlayer({
          project: projectDir, player: built.player, args: winArgs,
          reportPath, logPath: targetLogPath, timeoutMs: leftForRun, limitSeconds: runLimitSeconds, log, locale,
        });
        const problems = [...res.problems];
        if (res.ok) {
          if (!existsSync(pngPath)) problems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: pngPath, message: `Expected capture PNG was not written at ${pngPath}.` }));
          if (!prettyFormatStateFile(statePath)) problems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: statePath, message: `Expected state JSON was not written at ${statePath}.` }));
        }
        const bounded = boundProblems(problems, { maxProblems: perPlayerMax });
        const savedLog = res.log || (bounded.problems.length ? writeLogFile(targetLogPath, res.rawLog) : null);
        run = {
          ok: res.ok && bounded.problems.length === 0,
          stage: bounded.problems.length ? (res.stage ?? 'run') : null,
          frames: res.frames,
          medianMs: res.medianMs,
          worstMs: res.worstMs,
          adapter: res.adapter,
          screenshot: res.ok && existsSync(pngPath) ? pngPath : null,
          state: res.ok && existsSync(statePath) ? statePath : null,
          dropped: (res.dropped ?? 0) + bounded.dropped,
          ...(savedLog ? { log: savedLog } : {}),
          problems: bounded.problems,
        };
      } else {
        const res = await runWebSmoke({
          player: built.player, frames, locale, outPng: pngPath, outState: statePath,
          timeoutMs: leftForRun, limitSeconds: runLimitSeconds, disableWebgpu, browserInfo: doctorReport._browser,
        });
        const bounded = boundProblems(res.problems, { maxProblems: perPlayerMax });
        const savedLog = !res.ok || bounded.problems.length
          ? writeLogFile(targetLogPath, res.rawLog || bounded.problems.map((p) => `[${p.code}] ${p.message}`).join('\n') + '\n')
          : null;
        run = {
          ok: res.ok,
          stage: res.stage,
          frames: res.frames,
          medianMs: res.medianMs,
          worstMs: res.worstMs,
          adapter: res.adapter,
          ...(res.softwareAdapter ? { softwareAdapter: true } : {}),
          screenshot: res.screenshot,
          state: res.state,
          dropped: bounded.dropped,
          ...(savedLog ? { log: savedLog } : {}),
          problems: bounded.problems,
        };
      }
      if (!firstLog && run.log) firstLog = run.log;
      extraDropped += run.dropped ?? 0;
      players[target] = { ...run, ...lookAt(run.screenshot), durationMs: Date.now() - t0 };
      if (!run.ok) topSummaryProblems.push(playerPointerProblem(target, run.stage, run.problems, run.dropped ?? 0));
    }

    let comparison = null;
    if (options.all && players.windows?.ok && players.web?.ok && players.windows.screenshot && players.web.screenshot) {
      const diffPath = join(outDir, 'diff.png');
      const cmp = comparePngFiles(players.windows.screenshot, players.web.screenshot, {
        out: diffPath, threshold: compareThreshold, maxPercent,
      });
      comparison = {
        ok: cmp.ok,
        size: cmp.size,
        threshold: cmp.threshold,
        maxPercent: cmp.maxPercent,
        differingPixels: cmp.differingPixels,
        percent: cmp.percent,
        meanDiff: cmp.meanDiff,
        maxDiff: cmp.maxDiff,
        bbox: cmp.bbox,
        diffImage: cmp.diffImage,
      };
      if (!cmp.ok && cmp.problems.length) topSummaryProblems.push(cmp.problems[0]);
    }

    // Whenever ok is false, top-level problems holds one pointer problem per failing player
    // (carrying its primary code/file/line/fix and pointing to players.<target>.problems) plus any
    // comparison mismatch, so top-level problems is never empty on failure and never repeats the full list.
    const topBounded = boundProblems(topSummaryProblems, { maxProblems: MAX_PROBLEMS });
    const totalDropped = topBounded.dropped + extraDropped;
    const ok = targets.every((t) => players[t]?.ok) && (!comparison || comparison.ok);
    const report = {
      ok,
      command: 'check',
      project: projectDir,
      targets,
      timeoutSeconds: totalTimeoutSec,
      ...(deletedRuns.length ? { deletedRuns } : {}),
      players,
      ...(comparison ? { comparison } : {}),
      dropped: totalDropped,
      ...(firstLog ? { log: firstLog } : {}),
      problems: topBounded.problems,
    };
    return fitJsonBudget(report);
  } finally {
    lock.release();
  }
}

export async function runShot(project, context, options = {}) {
  const projectDir = resolve(project);
  const target = options.web ? 'web' : options.windows ? 'windows' : defaultShotTarget();
  const locale = options.locale || process.env.RAYSYNAPSE_LOCALE || 'en-US';
  // Explicit --out and --input resolve against process.cwd(); omitted --out gets unique dir and prunes old ones.
  const autoOut = !options.out;
  const outDir = options.out
    ? resolve(process.cwd(), options.out)
    : resolve(projectDir, 'out/shots', `${target}-${Date.now()}-${process.pid}`);
  let totalTimeoutSec = options.timeout ?? TIME_LIMIT, commandDeadline = Date.now() + totalTimeoutSec * 1000;
  const remainingMs = () => commandDeadline - Date.now();
  let runCapMs = options.timeout !== undefined ? totalTimeoutSec * 1000 : (options.runTimeout ?? 120) * 1000;
  const debug = options.debug !== false;
  const disableWebgpu = Boolean(options.disableWebgpu || process.env.RAYSYNAPSE_DISABLE_WEBGPU === '1');
  const log = options.log ?? (() => {});

  let compiled;
  try {
    const loaded = loadScript(options.input, process.cwd());
    compiled = compileScript(loaded.data, {
      width: options.width,
      height: options.height,
      quality: options.quality,
    });
    if (options.timeout === undefined) { // Each picture of a film adds a second to the default limit.
      const more = compiled.films.reduce((sum, film) => sum + film.pictures, 0);
      const limit = Math.min(MAX_TIMEOUT, totalTimeoutSec + more);
      commandDeadline += (limit - totalTimeoutSec) * 1000;
      totalTimeoutSec = limit;
      runCapMs += more * 1000;
    }
  } catch (error) {
    const problem = problemFromError(error, 'shot', 'RS-SHOT-SCRIPT-INVALID');
    return {
      ok: false, command: 'shot', project: projectDir, target, stage: 'shot', outDir, timeoutSeconds: totalTimeoutSec,
      frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [], dropped: 0, problems: [problem],
    };
  }

  const lock = acquireProjectLock(projectDir, 'shot');
  let deletedRuns = [];
  const answer = (report) => fitJsonBudget(deletedRuns.length ? { ...report, deletedRuns } : report);
  try {
    if (autoOut) {
      deletedRuns = pruneRunDirs(resolve(projectDir, 'out/shots'), `${target}-`, MAX_KEPT_RUNS - 1, log);
      markAutoRunDir(outDir);
    }
    const doctorReport = await runDoctor(projectDir, context);
    const setupProblems = setupProblemsFor(doctorReport, target);
    if (setupProblems.length) {
      return answer({
        ok: false, command: 'shot', project: projectDir, target, stage: 'setup', outDir, timeoutSeconds: totalTimeoutSec,
        frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [], dropped: 0, problems: setupProblems,
      });
    }

    const logPath = join(outDir, `${target}.log`);
    const built = await buildPlayer(projectDir, context, target, {
      clean: Boolean(options.clean), capture: true, timeoutMs: Math.max(1000, remainingMs()), limitSeconds: totalTimeoutSec, log,
      cachedVsEnv: doctorReport._vsEnv, cachedStudio: doctorReport._studio,
      logFile: logPath,
    });
    if (!built.ok) {
      return answer({
        ok: false, command: 'shot', project: projectDir, target, stage: built.stage, outDir, timeoutSeconds: totalTimeoutSec,
        frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [],
        dropped: built.dropped,
        ...(built.log ? { log: built.log } : {}),
        problems: built.problems,
      });
    }

    const remAfterBuild = remainingMs();
    const leftForRun = Math.min(runCapMs, remAfterBuild);
    const runLimitSeconds = options.timeout !== undefined ? totalTimeoutSec : (remAfterBuild < runCapMs ? totalTimeoutSec : Math.round(runCapMs / 1000));
    if (leftForRun <= 0) {
      return answer({
        ok: false, command: 'shot', project: projectDir, target, stage: 'run', outDir, timeoutSeconds: totalTimeoutSec,
        frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [], dropped: 0,
        problems: [makeProblem('RS-RUN-TIMEOUT', { stage: 'run', message: `Whole-command timeout (${totalTimeoutSec} s) expired after building ${target}.` })],
      });
    }

    mkdirSync(outDir, { recursive: true });
    if (target === 'web') {
      const res = await runWebScript({
        player: built.player,
        compiled,
        outDir,
        locale,
        timeoutMs: leftForRun,
        limitSeconds: runLimitSeconds,
        disableWebgpu,
        browserInfo: doctorReport._browser,
      });
      const bounded = boundProblems(res.problems);
      const savedLog = !res.ok || bounded.problems.length
        ? writeLogFile(logPath, res.rawLog || bounded.problems.map((p) => `[${p.code}] ${p.message}`).join('\n') + '\n')
        : null;
      return answer({
        ok: res.ok,
        command: 'shot',
        project: projectDir,
        target,
        stage: res.stage,
        outDir,
        timeoutSeconds: totalTimeoutSec,
        frames: res.frames,
        medianMs: res.medianMs,
        worstMs: res.worstMs,
        adapter: res.adapter,
        ...(res.softwareAdapter ? { softwareAdapter: true } : {}),
        shots: res.shots,
        ...(res.ok && compiled.films.length ? { films: filmReport(compiled, outDir) } : {}),
        dropped: bounded.dropped,
        ...(savedLog ? { log: savedLog } : {}),
        problems: bounded.problems,
      });
    }

    // Windows native shot runner: delete stale outputs first.
    for (const name of compiled.shotNames) {
      rmSync(resolve(outDir, `${name}.png`), { force: true });
      rmSync(resolve(outDir, `${name}.json`), { force: true });
    }
    prepareFilms(compiled.films, outDir);
    const schedulePath = join(outDir, '.schedule.txt');
    const reportPath = join(outDir, '.report.json');
    writeFileSync(schedulePath, compiled.scheduleText);
    const args = [
      '--script', schedulePath,
      '--out', outDir,
      '--size', `${compiled.width}x${compiled.height}`,
      '--quality', compiled.quality,
      '--report', reportPath,
      '--locale', locale,
      ...(debug ? ['--debug'] : []),
    ];
    const res = await runWindowsPlayer({
      project: projectDir, player: built.player, args,
      reportPath, logPath, timeoutMs: leftForRun, limitSeconds: runLimitSeconds, log, locale,
    });
    rmSync(schedulePath, { force: true });
    rmSync(reportPath, { force: true });

    if (!res.ok) {
      return answer({
        ok: false, command: 'shot', project: projectDir, target, stage: res.stage, outDir, timeoutSeconds: totalTimeoutSec,
        frames: res.frames, medianMs: res.medianMs, worstMs: res.worstMs,
        adapter: res.adapter, shots: [], dropped: res.dropped,
        ...(res.log ? { log: res.log } : {}),
        problems: res.problems,
      });
    }

    const shots = [];
    const rawProblems = [...res.problems];
    for (let i = 0; i < compiled.frames.length; ++i) {
      for (const name of compiled.frames[i].shots) {
        const screenshot = resolve(outDir, `${name}.png`);
        const stateFile = resolve(outDir, `${name}.json`);
        if (!existsSync(screenshot))
          rawProblems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: screenshot, message: `Shot "${name}" PNG was not created at ${screenshot}.` }));
        let game = {};
        if (!prettyFormatStateFile(stateFile)) {
          rawProblems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: stateFile, message: `Shot "${name}" state JSON was not created at ${stateFile}.` }));
        } else {
          try {
            const parsed = JSON.parse(readFileSync(stateFile, 'utf8'));
            if (parsed?.game && typeof parsed.game === 'object' && !Array.isArray(parsed.game)) game = parsed.game;
          } catch {
            // Unreadable state already handled above.
          }
        }
        shots.push({ name, frame: i + 1, screenshot, state: stateFile, ...lookAt(screenshot), game });
      }
    }
    for (const { picture } of compiled.frames)
      if (picture && !existsSync(resolve(outDir, `${picture}.png`)))
        rawProblems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: resolve(outDir, `${picture}.png`), message: `Picture ${picture} of the film was not created.` }));
    const bounded = boundProblems(rawProblems);
    const savedLog = res.log || (bounded.problems.length ? writeLogFile(logPath, res.rawLog) : null);
    return answer({
      ok: bounded.problems.length === 0,
      command: 'shot',
      project: projectDir,
      target,
      stage: bounded.problems.length ? 'run' : null,
      outDir,
      timeoutSeconds: totalTimeoutSec,
      frames: res.frames || compiled.frames.length,
      medianMs: res.medianMs,
      worstMs: res.worstMs,
      adapter: res.adapter,
      shots,
      ...(compiled.films.length ? { films: filmReport(compiled, outDir) } : {}),
      dropped: (res.dropped ?? 0) + bounded.dropped,
      ...(savedLog ? { log: savedLog } : {}),
      problems: bounded.problems,
    });
  } finally {
    lock.release();
  }
}

export function runList(project, context) {
  const projectDir = resolve(project);
  const winExe = builtProgram(join(projectDir, 'out/windows/player'));
  const webHtml = join(projectDir, 'out/web/player/index.html');
  return {
    ok: true,
    command: 'list',
    project: projectDir,
    renderer: {
      root: resolve(context.root),
      pinned: Boolean(context.pinned),
      revision: context.revision ?? null,
    },
    commands: [
      { name: 'run', description: 'Build, play and live-reload edits (--web for browser)' },
      { name: 'build', description: 'Build without starting (--windows|--web, --clean)' },
      { name: 'check', description: 'Build and run headless scripted verification (--windows|--web|--all)' },
      { name: 'shot', description: 'Play a JSON input script (60 Hz default; Windows on Windows, web elsewhere) and save named PNGs and UTF-8 states (--input)' },
      { name: 'measure', description: 'Play the same frames several times, report their times and compare with an earlier build (--keep, --against, --budget)' },
      { name: 'compare', description: 'Compare two PNGs and report pixel diff metrics (--out, --threshold, --max-percent)' },
      { name: 'doctor', description: 'Check compilers, Emscripten, Slang, Playwright, Chromium and GPU' },
      { name: 'docs', description: 'Read offline API digest index, module, recipe or symbol lookup' },
      { name: 'package', description: 'Build and package dist/windows and dist/web' },
      { name: 'serve', description: 'Serve dist/web from a subfolder' },
      { name: 'upgrade', description: 'Move raysynapse.json to another renderer revision' },
      { name: 'list', description: 'List available commands and built players' },
    ],
    players: [
      { target: 'windows', built: existsSync(winExe), artifact: resolve(winExe) },
      { target: 'web', built: existsSync(webHtml), artifact: resolve(webHtml) },
    ],
    problems: [],
  };
}

export function formatDoctorText(report) {
  const lines = [`Ready players: ${report.readyPlayers.length ? report.readyPlayers.join(', ') : 'none'} (default: ${report.defaultPlayer})`, ''];
  const row = (label, item) => {
    const status = item.ok ? 'ok     ' : 'missing';
    lines.push(`${label.padEnd(14)}${status}  ${item.found ?? 'Not found'}`);
    if (!item.ok && item.fix) lines.push(`${''.padEnd(23)}Fix: ${item.fix}`);
  };
  row('Renderer', report.checks.renderer);
  row('Node.js', report.checks.node);
  row('git', report.checks.git);
  if (windows) row('C++ (VS)', report.checks.cpp);
  row('CMake', report.checks.cmake);
  row('Ninja', report.checks.ninja);
  row('Emscripten', report.checks.emscripten);
  row('Slang', report.checks.slang);
  row('Browser', report.checks.browser);
  row('GPU', report.checks.gpu);
  return lines.join('\n');
}

export function formatCheckText(report) {
  const lines = [];
  for (const [target, p] of Object.entries(report.players)) {
    if (p.ok) {
      const sw = p.softwareAdapter ? ' [software WebGPU; timings not hardware-representative]' : '';
      lines.push(`${target}: ok (${p.frames} frames, median ${p.medianMs} ms, worst ${p.worstMs} ms)${sw}`);
      if (p.screenshot) lines.push(`  PNG:   ${p.screenshot}`, ...(p.hints ?? []).map((hint) => `         ${hint}`));
      if (p.state) lines.push(`  State: ${p.state}`);
    } else {
      lines.push(`${target}: FAILED at stage "${p.stage}"`);
      for (const prob of p.problems) {
        const where = prob.file ? ` (${prob.file}${prob.line ? `:${prob.line}` : ''})` : '';
        lines.push(`  [${prob.code}]${where} ${prob.message}`);
        if (prob.fix) lines.push(`    Fix: ${prob.fix}`);
      }
      if (p.dropped > 0) lines.push(`  (${p.dropped} additional problems omitted)`);
      if (p.log) lines.push(`  Log:   ${p.log}`);
    }
  }
  if (report.comparison) {
    const c = report.comparison;
    lines.push(`compare: ${c.ok ? 'ok' : 'DIFF'} (${c.percent}% differing, mean ${c.meanDiff}, max ${c.maxDiff})`);
    if (c.diffImage) lines.push(`  Diff:  ${c.diffImage}`);
  }
  return lines.join('\n');
}

export function formatShotText(report) {
  if (!report.ok) {
    const lines = report.problems.map((p) => `[${p.code}] ${p.message}${p.fix ? `\n  Fix: ${p.fix}` : ''}`);
    if (report.dropped > 0) lines.push(`(${report.dropped} additional problems omitted)`);
    if (report.log) lines.push(`Log: ${report.log}`);
    return lines.join('\n');
  }
  const sw = report.softwareAdapter ? ' [software WebGPU; timings not hardware-representative]' : '';
  const lines = [`shot (${report.target}): ok (${report.frames} frames, median ${report.medianMs} ms, worst ${report.worstMs} ms)${sw}`];
  for (const s of report.shots) lines.push(`  ${s.name} (frame ${s.frame}): ${s.screenshot}  ${s.state}`, ...(s.hints ?? []).map((hint) => `    ${hint}`));
  for (const f of report.films ?? []) lines.push(`  ${f.name}: ${f.pictures} pictures, ${f.seconds} s at ${f.fps} a second in ${f.folder}\n  Make a video with ffmpeg: ${f.video}`);
  return lines.join('\n');
}

export function formatCompareText(report) {
  if (!report.ok && report.problems.length && !report.size) {
    return report.problems.map((p) => `[${p.code}] ${p.message}${p.fix ? `\n  Fix: ${p.fix}` : ''}`).join('\n');
  }
  const lines = [
    `${report.ok ? 'ok' : 'DIFF'}: ${report.percent}% pixels differ (${report.differingPixels}/${report.totalPixels}) at threshold ${report.threshold} (limit ${report.maxPercent}%)`,
    `  Size: ${report.size.width}x${report.size.height}, mean diff ${report.meanDiff}, max diff ${report.maxDiff}`,
  ];
  if (report.bbox) lines.push(`  BBox: x=${report.bbox.x} y=${report.bbox.y} w=${report.bbox.width} h=${report.bbox.height}`);
  if (report.diffImage) lines.push(`  Diff: ${report.diffImage}`);
  return lines.join('\n');
}

export { relative };
