// SPDX-License-Identifier: MIT
// Agent-friendly commands for starter projects: doctor, check, shot, compare, list.
// Every command returns a plain JSON-serialisable object with stable RS-* problem codes,
// absolute paths for generated files, and bounded execution time.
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
import { findBrowser, runWebScript, runWebSmoke } from './browser.mjs';
import { comparePngFiles } from './compare.mjs';
import { CODES, ProblemError, makeProblem, parseBuildProblems, problemFromError } from './errors.mjs';
import { readGame } from './import.mjs';
import { builtProgram } from './package.mjs';
import { compileScript, loadScript } from './script.mjs';

const windows = process.platform === 'win32';

function probeGpuAdapters(env = process.env) {
  if (!windows) {
    return {
      ok: true,
      found: 'Hardware WebGPU adapter checked when browser launches',
      adapters: [],
      fix: null,
    };
  }
  const ps = join(env.SystemRoot ?? 'C:\\Windows', 'System32\\WindowsPowerShell\\v1.0\\powershell.exe');
  if (!existsSync(ps)) {
    return {
      ok: false,
      found: null,
      adapters: [],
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
      fix: 'Could not query Windows graphics adapters. Check graphics drivers and Direct3D 12 support.',
    };
  }
  const adapters = run.stdout.split(/\r?\n/).map((line) => line.trim()).filter(Boolean);
  // Prefer high-performance discrete GPU; never prefer integrated AMD Radeon or basic display adapters.
  const preferred = adapters.find((name) => /nvidia|geforce|rtx|quadro|arc\b/i.test(name))
    ?? adapters.find((name) => !/microsoft basic|radeon\(tm\) graphics/i.test(name))
    ?? adapters[0]
    ?? null;
  return {
    ok: Boolean(preferred),
    found: preferred,
    adapters,
    fix: preferred ? null : 'Install a Direct3D 12 hardware GPU driver.',
  };
}

export async function runDoctor(project, context, { env = process.env } = {}) {
  const projectDir = resolve(project);
  const nodeMajor = Number.parseInt(process.versions.node, 10);
  const nodeOk = nodeMajor >= 24;
  const gitPath = which('git', env);

  const rendererOk = Boolean(context.root && existsSync(join(context.root, 'engine/CMakeLists.txt')));
  const rendererDesc = context.pinned
    ? `${resolve(context.root)} (pinned ${String(context.revision ?? '').slice(0, 12)})`
    : `${resolve(context.root)} (local via raysynapse.local.json)`;

  // Visual Studio / MSVC x64 toolchain check on Windows.
  let cppCheck;
  let bundled = {};
  if (windows) {
    const studio = findVisualStudio(env);
    if (!studio) {
      cppCheck = { ok: false, found: null, fix: CODES['RS-SETUP-VS'].fix };
    } else {
      bundled = bundledTools(studio);
      try {
        const vsEnv = await studioEnvironment(studio, env);
        const cl = which('cl', vsEnv);
        if (cl) {
          cppCheck = { ok: true, found: `${studio} (${cl})`, fix: null };
        } else {
          cppCheck = { ok: false, found: `${studio} (cl.exe not found)`, fix: CODES['RS-SETUP-VS'].fix };
        }
      } catch (error) {
        cppCheck = { ok: false, found: `${studio} (${error.summary ?? error.message})`, fix: CODES['RS-SETUP-VS'].fix };
      }
    }
  } else {
    cppCheck = { ok: true, found: 'Windows player builds on Windows only (use --web here)', fix: null };
  }

  const findBuildTool = (name) => which(name, env) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
  const cmakePath = findBuildTool('cmake');
  const ninjaPath = findBuildTool('ninja');
  const emscriptenPath = findEmscripten(env);

  let slangCheck;
  try {
    const slangPath = findSlang(env, context.tools);
    if (slangPath) {
      slangCheck = { ok: true, found: slangPath, fix: null };
    } else {
      slangCheck = {
        ok: false,
        found: null,
        fix: `Run ./dev build (downloads Slang ${SLANG.version} automatically) or set SLANGC to slangc from https://github.com/shader-slang/slang/releases/tag/v${SLANG.version}.`,
      };
    }
  } catch (error) {
    slangCheck = { ok: false, found: null, fix: error.message };
  }

  const browser = findBrowser(projectDir, context.root, env);
  const gpu = probeGpuAdapters(env);

  const checks = {
    node: { ok: nodeOk, found: `${process.version} (${process.execPath})`, fix: nodeOk ? null : CODES['RS-SETUP-NODE'].fix },
    git: { ok: Boolean(gitPath), found: gitPath, fix: gitPath ? null : CODES['RS-SETUP-GIT'].fix },
    renderer: {
      ok: rendererOk,
      found: rendererOk ? rendererDesc : null,
      root: context.root ? resolve(context.root) : null,
      pinned: Boolean(context.pinned),
      revision: context.revision ?? null,
      fix: rendererOk ? null : CODES['RS-SETUP-LOCAL-MISSING'].fix,
    },
    cpp: cppCheck,
    cmake: { ok: Boolean(cmakePath), found: cmakePath, fix: cmakePath ? null : CODES['RS-SETUP-CMAKE'].fix },
    ninja: { ok: Boolean(ninjaPath), found: ninjaPath, fix: ninjaPath ? null : CODES['RS-SETUP-NINJA'].fix },
    emscripten: { ok: Boolean(emscriptenPath), found: emscriptenPath, fix: emscriptenPath ? null : CODES['RS-SETUP-EMSCRIPTEN'].fix },
    slang: slangCheck,
    browser: { ok: browser.ok, found: browser.found, fix: browser.fix },
    gpu,
  };

  const windowsReady = windows && checks.node.ok && checks.renderer.ok && checks.cpp.ok && checks.cmake.ok && checks.ninja.ok && checks.gpu.ok;
  const webReady = checks.node.ok && checks.renderer.ok && checks.emscripten.ok && checks.cmake.ok && checks.ninja.ok && checks.browser.ok;

  const problems = [];
  const checkToCode = [
    ['node', 'RS-SETUP-NODE', 'Node.js 24 or newer is required.'],
    ['git', 'RS-SETUP-GIT', 'git was not found on PATH.'],
    ['renderer', 'RS-SETUP-LOCAL-MISSING', 'Configured RaySynapse renderer was not found.'],
    ['cpp', 'RS-SETUP-VS', 'Visual Studio C++ toolchain is unavailable.'],
    ['cmake', 'RS-SETUP-CMAKE', 'CMake 3.28 or newer was not found.'],
    ['ninja', 'RS-SETUP-NINJA', 'Ninja was not found.'],
    ['emscripten', 'RS-SETUP-EMSCRIPTEN', 'Emscripten SDK was not found.'],
    ['slang', 'RS-SETUP-SLANG', `Slang ${SLANG.version} is not installed yet (will download on first build).`],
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
    ok: windows ? (windowsReady && webReady) : webReady,
    command: 'doctor',
    platform: process.platform,
    project: projectDir,
    checks,
    ready: { windows: windowsReady, web: webReady },
    problems,
    _browser: browser,
  };
}

function setupProblemsFor(doctorReport, target) {
  const problems = [];
  const need = (key, code, message) => {
    if (!doctorReport.checks[key].ok)
      problems.push(makeProblem(code, { stage: 'setup', message, fix: doctorReport.checks[key].fix }));
  };
  need('node', 'RS-SETUP-NODE', 'Node.js 24 or newer is required.');
  need('renderer', 'RS-SETUP-LOCAL-MISSING', 'Configured RaySynapse renderer was not found.');
  need('cmake', 'RS-SETUP-CMAKE', 'CMake 3.28 or newer was not found.');
  need('ninja', 'RS-SETUP-NINJA', 'Ninja was not found.');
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

// Run a child process capturing stdout+stderr, optionally mirroring to stderr, with a timeout.
function spawnCaptured(file, args, { cwd, env, timeoutMs = 300000, mirror = null } = {}) {
  return new Promise((done) => {
    const child = spawn(file, args, { cwd, env, stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true });
    let stdout = '', stderr = '', timedOut = false, settled = false;
    const timer = timeoutMs > 0 ? setTimeout(() => {
      timedOut = true;
      if (windows) spawnSync('taskkill', ['/pid', String(child.pid), '/t', '/f'], { stdio: 'ignore', windowsHide: true });
      else child.kill('SIGKILL');
    }, timeoutMs) : null;
    const finish = (result) => {
      if (settled) return;
      settled = true;
      if (timer) clearTimeout(timer);
      done(result);
    };
    child.stdout.on('data', (chunk) => {
      const text = chunk.toString('utf8');
      stdout += text;
      mirror?.(text);
    });
    child.stderr.on('data', (chunk) => {
      const text = chunk.toString('utf8');
      stderr += text;
      mirror?.(text);
    });
    child.once('error', (error) => finish({ code: 1, stdout, stderr, timedOut, error }));
    child.once('exit', (code, signal) => finish({ code: code ?? 1, signal, stdout, stderr, timedOut, error: null }));
  });
}

function ensureImporter(root, env, log) {
  if (existsSync(join(root, 'node_modules/@gltf-transform/core/package.json'))) return;
  const { packageManager } = JSON.parse(readFileSync(join(root, 'package.json'), 'utf8'));
  log(`Installing the model importer once in ${root}`);
  const args = ['install', '--frozen-lockfile', '--ignore-scripts'];
  const pnpm = which('pnpm', env), npm = which('npm', env);
  const [file, all] = pnpm ? [pnpm, args] : [npm, ['exec', '--yes', '--', packageManager, ...args]];
  const result = file && (windows && /\.(cmd|bat)$/i.test(file)
    ? spawnSync(env.ComSpec ?? 'cmd.exe', ['/d', '/s', '/c', `""${file}" ${all.join(' ')}"`], { cwd: root, encoding: 'utf8', windowsVerbatimArguments: true })
    : spawnSync(file, all, { cwd: root, encoding: 'utf8' }));
  if (!result || result.status !== 0) {
    throw new ProblemError('RS-SETUP-IMPORTER', 'The model importer could not be installed.', {
      stage: 'setup',
      fix: `Run pnpm install --frozen-lockfile in ${root} (install pnpm with npm install --global pnpm).`,
    });
  }
}

// Configure and build one player with captured diagnostics.
export async function buildPlayerCaptured(project, context, target, { clean = false, timeoutMs = 300000, log = () => {}, env = process.env } = {}) {
  const web = target === 'web';
  const startMs = Date.now();
  const projectDir = resolve(project);
  // Pre-validate game.json so syntax/key errors report immediately at stage='import'.
  try {
    readGame(projectDir);
  } catch (error) {
    return {
      ok: false,
      stage: 'import',
      folder: resolve(projectDir, 'out', target),
      player: resolve(projectDir, 'out', target, 'player'),
      durationMs: Date.now() - startMs,
      problems: [problemFromError(error, 'import', 'RS-IMPORT-GAME-VALUE')],
    };
  }

  let buildEnv, cmake, ninja, toolchain, slangc;
  try {
    const studio = windows ? findVisualStudio(env) : null;
    if (!web && !studio) throw new ProblemError('RS-SETUP-VS', 'Visual Studio with C++ was not found.', { stage: 'setup' });
    buildEnv = web ? { ...env } : await studioEnvironment(studio, env);
    const bundled = studio ? bundledTools(studio) : {};
    const find = (name) => which(name, buildEnv) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
    cmake = find('cmake');
    ninja = find('ninja');
    if (!cmake) throw new ProblemError('RS-SETUP-CMAKE', 'CMake 3.28 or newer was not found.', { stage: 'setup' });
    if (!ninja) throw new ProblemError('RS-SETUP-NINJA', 'Ninja was not found.', { stage: 'setup' });
    const emscripten = web ? findEmscripten(env) : null;
    toolchain = emscripten && join(emscripten, 'cmake/Modules/Platform/Emscripten.cmake');
    if (web && !toolchain) throw new ProblemError('RS-SETUP-EMSCRIPTEN', 'Emscripten was not found.', { stage: 'setup' });
    try {
      slangc = await fetchSlang(buildEnv, log, context.tools);
    } catch (error) {
      throw new ProblemError('RS-SETUP-SLANG', error.summary ?? error.message, {
        stage: 'setup',
        fix: error.hints?.join(' ') || CODES['RS-SETUP-SLANG'].fix,
      });
    }
    const modelsDir = join(projectDir, 'models');
    if (existsSync(modelsDir) && readdirSync(modelsDir).some((name) => /\.glb$/i.test(name)))
      ensureImporter(context.root, env, log);
  } catch (error) {
    return {
      ok: false,
      stage: 'setup',
      folder: resolve(projectDir, 'out', target),
      player: resolve(projectDir, 'out', target, 'player'),
      durationMs: Date.now() - startMs,
      problems: [problemFromError(error, 'setup', 'RS-SETUP-VS')],
    };
  }

  const folder = resolve(projectDir, 'out', target);
  const player = join(folder, 'player');
  if (clean) rmSync(folder, { recursive: true, force: true });
  const library = process.platform === 'darwin' ? 'DYLD_LIBRARY_PATH' : 'LD_LIBRARY_PATH';
  const childEnv = windows ? buildEnv : { ...buildEnv, [library]: [resolve(dirname(slangc), '../lib'), buildEnv[library]].filter(Boolean).join(delimiter) };

  const cfgArgs = [
    '-S', projectDir, '-B', folder, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    `-DCMAKE_MAKE_PROGRAM=${ninja}`,
    `-DRAYSYNAPSE_ROOT=${context.root.replaceAll('\\', '/')}`,
    `-DSLANGC=${slangc}`,
    `-DNODE_EXECUTABLE=${process.execPath}`,
    ...(toolchain ? [`-DCMAKE_TOOLCHAIN_FILE=${toolchain}`] : []),
  ];
  const configured = await spawnCaptured(cmake, cfgArgs, { cwd: projectDir, env: childEnv, timeoutMs, mirror: log });
  if (configured.timedOut) {
    return {
      ok: false, stage: 'build', folder, player, durationMs: Date.now() - startMs,
      problems: [makeProblem('RS-RUN-TIMEOUT', { stage: 'build', message: `CMake configure timed out after ${timeoutMs} ms.` })],
    };
  }
  if (configured.code !== 0) {
    const parsed = parseBuildProblems(configured.stdout + '\n' + configured.stderr, projectDir);
    const problems = parsed.problems.map((p) => (p.code === 'RS-BUILD-FAILED' ? { ...p, code: 'RS-BUILD-CONFIGURE' } : p));
    return { ok: false, stage: parsed.stage, folder, player, durationMs: Date.now() - startMs, problems };
  }

  const built = await spawnCaptured(cmake, ['--build', folder], { cwd: projectDir, env: childEnv, timeoutMs, mirror: log });
  if (built.timedOut) {
    return {
      ok: false, stage: 'build', folder, player, durationMs: Date.now() - startMs,
      problems: [makeProblem('RS-RUN-TIMEOUT', { stage: 'build', message: `Build timed out after ${timeoutMs} ms.` })],
    };
  }
  if (built.code !== 0) {
    const parsed = parseBuildProblems(built.stdout + '\n' + built.stderr, projectDir);
    return { ok: false, stage: parsed.stage, folder, player, durationMs: Date.now() - startMs, problems: parsed.problems };
  }

  return {
    ok: true,
    stage: null,
    folder,
    player,
    program: web ? null : builtProgram(player),
    entry: web ? join(player, 'index.html') : null,
    durationMs: Date.now() - startMs,
    problems: [],
  };
}

function parseD3D12DebugMessages(stderr) {
  const problems = [];
  for (const raw of String(stderr ?? '').split(/\r?\n/)) {
    const line = raw.trim();
    if (/^D3D12 \[\d+\]/.test(line) || /^D3D12 (?:ERROR|WARNING|CORRUPTION):/i.test(line)) {
      problems.push(makeProblem('RS-RUN-D3D12-DEBUG', { stage: 'run', message: line }));
    }
  }
  return problems;
}

async function runWindowsSmoke({ project, player, frames, outPng, outState, outReport, debug, timeoutMs, log }) {
  const exe = builtProgram(player);
  const pngPath = resolve(outPng), statePath = resolve(outState), reportPath = resolve(outReport);
  rmSync(pngPath, { force: true });
  rmSync(statePath, { force: true });
  rmSync(reportPath, { force: true });
  mkdirSync(dirname(pngPath), { recursive: true });
  const args = [
    '--smoke', String(frames),
    '--capture', pngPath,
    '--state', statePath,
    '--report', reportPath,
    ...(debug ? ['--debug'] : []),
  ];
  const run = await spawnCaptured(exe, args, { cwd: project, env: process.env, timeoutMs, mirror: log });
  const debugProblems = parseD3D12DebugMessages(run.stderr);
  let report = null;
  if (existsSync(reportPath)) {
    try { report = JSON.parse(readFileSync(reportPath, 'utf8')); } catch { report = null; }
  }
  if (run.timedOut) {
    return {
      ok: false, stage: 'run', frames: 0, medianMs: 0, worstMs: 0, adapter: '', screenshot: null, state: null,
      problems: [makeProblem('RS-RUN-TIMEOUT', { stage: 'run', message: `Windows player timed out after ${timeoutMs} ms.` })],
    };
  }
  if (run.code !== 0) {
    const stage = report?.stage === 'run' ? 'run' : 'start';
    const message = report?.error || run.stderr.trim().split(/\r?\n/).find(Boolean) || `Windows player exited with code ${run.code}.`;
    const problems = [...debugProblems];
    if (!problems.length || !/D3D12 validation error/i.test(message)) {
      const code = report?.error ? (stage === 'start' ? 'RS-RUN-START' : 'RS-RUN-EXCEPTION') : 'RS-RUN-CRASH';
      problems.push(makeProblem(code, { stage, message }));
    }
    return {
      ok: false, stage, frames: report?.frames ?? 0, medianMs: report?.medianMs ?? 0, worstMs: report?.worstMs ?? 0,
      adapter: report?.adapter ?? '', screenshot: null, state: null, problems,
    };
  }
  const problems = [...debugProblems];
  if (!existsSync(pngPath)) problems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: pngPath, message: `Expected capture PNG was not written at ${pngPath}.` }));
  if (!existsSync(statePath)) problems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: statePath, message: `Expected state JSON was not written at ${statePath}.` }));
  return {
    ok: problems.length === 0,
    stage: problems.length ? 'run' : null,
    frames: report?.frames ?? frames,
    medianMs: Math.round((report?.medianMs ?? 0) * 1000) / 1000,
    worstMs: Math.round((report?.worstMs ?? 0) * 1000) / 1000,
    adapter: report?.adapter ?? '',
    screenshot: existsSync(pngPath) ? pngPath : null,
    state: existsSync(statePath) ? statePath : null,
    problems,
  };
}

export async function runCheck(project, context, options = {}) {
  const projectDir = resolve(project);
  const frames = options.frames ?? 60;
  const outDir = resolve(projectDir, options.out ?? 'out/check');
  const buildTimeoutMs = (options.timeout ?? 300) * 1000;
  const runTimeoutMs = Math.min(buildTimeoutMs, (options.runTimeout ?? 90) * 1000);
  const debug = options.debug !== false;
  const disableWebgpu = Boolean(options.disableWebgpu || process.env.RAYSYNAPSE_DISABLE_WEBGPU === '1');
  const maxPercent = options.maxPercent ?? 0.5;
  const compareThreshold = options.threshold ?? 2;
  const log = options.log ?? (() => {});

  const doctorReport = await runDoctor(projectDir, context);
  let targets;
  if (options.all) targets = windows ? ['windows', 'web'] : ['web'];
  else if (options.windows) targets = ['windows'];
  else if (options.web) targets = ['web'];
  else targets = windows ? (doctorReport.ready.windows || !doctorReport.ready.web ? ['windows'] : ['web']) : ['web'];

  const players = {};
  const allProblems = [];
  for (const target of targets) {
    const t0 = Date.now();
    const setupProblems = setupProblemsFor(doctorReport, target);
    if (setupProblems.length) {
      players[target] = {
        ok: false, stage: 'setup', frames: 0, medianMs: 0, worstMs: 0, adapter: '',
        screenshot: null, state: null, durationMs: Date.now() - t0, problems: setupProblems,
      };
      allProblems.push(...setupProblems);
      continue;
    }
    const built = await buildPlayerCaptured(projectDir, context, target, {
      clean: Boolean(options.clean), timeoutMs: buildTimeoutMs, log,
    });
    if (!built.ok) {
      players[target] = {
        ok: false, stage: built.stage, frames: 0, medianMs: 0, worstMs: 0, adapter: '',
        screenshot: null, state: null, durationMs: Date.now() - t0, problems: built.problems,
      };
      allProblems.push(...built.problems);
      continue;
    }
    const pngPath = join(outDir, `${target}.png`);
    const statePath = join(outDir, `${target}.state.json`);
    const reportPath = join(outDir, `${target}.report.json`);
    const run = target === 'windows'
      ? await runWindowsSmoke({ project: projectDir, player: built.player, frames, outPng: pngPath, outState: statePath, outReport: reportPath, debug, timeoutMs: runTimeoutMs, log })
      : await runWebSmoke({ player: built.player, frames, outPng: pngPath, outState: statePath, timeoutMs: runTimeoutMs, disableWebgpu, browserInfo: doctorReport._browser });
    players[target] = { ...run, durationMs: Date.now() - t0 };
    allProblems.push(...run.problems);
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
    if (!cmp.ok) allProblems.push(...cmp.problems);
  }

  const ok = targets.every((t) => players[t]?.ok) && (!comparison || comparison.ok);
  return {
    ok,
    command: 'check',
    project: projectDir,
    targets,
    players,
    ...(comparison ? { comparison } : {}),
    problems: allProblems,
  };
}

export async function runShot(project, context, options = {}) {
  const projectDir = resolve(project);
  const target = options.web ? 'web' : options.windows ? 'windows' : (windows ? 'windows' : 'web');
  const outDir = resolve(projectDir, options.out ?? join('out/shots', target));
  const buildTimeoutMs = (options.timeout ?? 300) * 1000;
  const runTimeoutMs = Math.min(buildTimeoutMs, (options.runTimeout ?? 120) * 1000);
  const debug = options.debug !== false;
  const disableWebgpu = Boolean(options.disableWebgpu || process.env.RAYSYNAPSE_DISABLE_WEBGPU === '1');
  const log = options.log ?? (() => {});

  let compiled;
  try {
    const loaded = loadScript(options.input, projectDir);
    compiled = compileScript(loaded.data, {
      width: options.width,
      height: options.height,
      quality: options.quality,
    });
  } catch (error) {
    const problem = problemFromError(error, 'shot', 'RS-SHOT-SCRIPT-INVALID');
    return {
      ok: false, command: 'shot', project: projectDir, target, stage: 'shot', outDir,
      frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [], problems: [problem],
    };
  }

  const doctorReport = await runDoctor(projectDir, context);
  const setupProblems = setupProblemsFor(doctorReport, target);
  if (setupProblems.length) {
    return {
      ok: false, command: 'shot', project: projectDir, target, stage: 'setup', outDir,
      frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [], problems: setupProblems,
    };
  }

  const built = await buildPlayerCaptured(projectDir, context, target, {
    clean: Boolean(options.clean), timeoutMs: buildTimeoutMs, log,
  });
  if (!built.ok) {
    return {
      ok: false, command: 'shot', project: projectDir, target, stage: built.stage, outDir,
      frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [], problems: built.problems,
    };
  }

  mkdirSync(outDir, { recursive: true });
  if (target === 'web') {
    const run = await runWebScript({
      player: built.player,
      compiled,
      outDir,
      timeoutMs: runTimeoutMs,
      disableWebgpu,
      browserInfo: doctorReport._browser,
    });
    return {
      ok: run.ok,
      command: 'shot',
      project: projectDir,
      target,
      stage: run.stage,
      outDir,
      frames: run.frames,
      medianMs: run.medianMs,
      worstMs: run.worstMs,
      adapter: run.adapter,
      shots: run.shots,
      problems: run.problems,
    };
  }

  // Windows native shot runner.
  const schedulePath = join(outDir, '.schedule.txt');
  const reportPath = join(outDir, '.report.json');
  writeFileSync(schedulePath, compiled.scheduleText);
  rmSync(reportPath, { force: true });
  const exe = builtProgram(built.player);
  const args = [
    '--script', schedulePath,
    '--out', outDir,
    '--size', `${compiled.width}x${compiled.height}`,
    '--quality', compiled.quality,
    '--report', reportPath,
    ...(debug ? ['--debug'] : []),
  ];
  const run = await spawnCaptured(exe, args, { cwd: projectDir, env: process.env, timeoutMs: runTimeoutMs, mirror: log });
  rmSync(schedulePath, { force: true });
  const debugProblems = parseD3D12DebugMessages(run.stderr);
  let report = null;
  if (existsSync(reportPath)) {
    try { report = JSON.parse(readFileSync(reportPath, 'utf8')); } catch { report = null; }
    rmSync(reportPath, { force: true });
  }
  if (run.timedOut) {
    return {
      ok: false, command: 'shot', project: projectDir, target, stage: 'run', outDir,
      frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [],
      problems: [makeProblem('RS-RUN-TIMEOUT', { stage: 'run', message: `Windows shot run timed out after ${runTimeoutMs} ms.` })],
    };
  }
  if (run.code !== 0) {
    const stage = report?.stage === 'run' ? 'run' : 'start';
    const message = report?.error || run.stderr.trim().split(/\r?\n/).find(Boolean) || `Windows player exited with code ${run.code}.`;
    const problems = [...debugProblems];
    if (!problems.length || !/D3D12 validation error/i.test(message)) {
      const code = report?.error ? (stage === 'start' ? 'RS-RUN-START' : 'RS-RUN-EXCEPTION') : 'RS-RUN-CRASH';
      problems.push(makeProblem(code, { stage, message }));
    }
    return {
      ok: false, command: 'shot', project: projectDir, target, stage, outDir,
      frames: report?.frames ?? 0, medianMs: report?.medianMs ?? 0, worstMs: report?.worstMs ?? 0,
      adapter: report?.adapter ?? '', shots: [], problems,
    };
  }

  const shots = [];
  const problems = [...debugProblems];
  for (let i = 0; i < compiled.frames.length; ++i) {
    for (const name of compiled.frames[i].shots) {
      const screenshot = resolve(outDir, `${name}.png`);
      const stateFile = resolve(outDir, `${name}.json`);
      if (!existsSync(screenshot))
        problems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: screenshot, message: `Shot "${name}" PNG was not created at ${screenshot}.` }));
      if (!existsSync(stateFile))
        problems.push(makeProblem('RS-SHOT-NO-OUTPUT', { stage: 'run', file: stateFile, message: `Shot "${name}" state JSON was not created at ${stateFile}.` }));
      shots.push({ name, frame: i + 1, screenshot, state: stateFile });
    }
  }
  return {
    ok: problems.length === 0,
    command: 'shot',
    project: projectDir,
    target,
    stage: problems.length ? 'run' : null,
    outDir,
    frames: report?.frames ?? compiled.frames.length,
    medianMs: Math.round((report?.medianMs ?? 0) * 1000) / 1000,
    worstMs: Math.round((report?.worstMs ?? 0) * 1000) / 1000,
    adapter: report?.adapter ?? '',
    shots,
    problems,
  };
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
      { name: 'shot', description: 'Play a JSON input script and save named PNGs and states (--input)' },
      { name: 'compare', description: 'Compare two PNGs and report pixel diff metrics (--out, --threshold, --max-percent)' },
      { name: 'doctor', description: 'Check compilers, Emscripten, Slang, Playwright, Chromium and GPU' },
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
  const lines = [];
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
      lines.push(`${target}: ok (${p.frames} frames, median ${p.medianMs} ms, worst ${p.worstMs} ms)`);
      if (p.screenshot) lines.push(`  PNG:   ${p.screenshot}`);
      if (p.state) lines.push(`  State: ${p.state}`);
    } else {
      lines.push(`${target}: FAILED at stage "${p.stage}"`);
      for (const prob of p.problems) {
        const where = prob.file ? ` (${prob.file}${prob.line ? `:${prob.line}` : ''})` : '';
        lines.push(`  [${prob.code}]${where} ${prob.message}`);
        if (prob.fix) lines.push(`    Fix: ${prob.fix}`);
      }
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
    return report.problems.map((p) => `[${p.code}] ${p.message}${p.fix ? `\n  Fix: ${p.fix}` : ''}`).join('\n');
  }
  const lines = [`shot (${report.target}): ok (${report.frames} frames, median ${report.medianMs} ms, worst ${report.worstMs} ms)`];
  for (const s of report.shots) lines.push(`  ${s.name} (frame ${s.frame}): ${s.screenshot}  ${s.state}`);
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
