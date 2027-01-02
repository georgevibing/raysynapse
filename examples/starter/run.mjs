// SPDX-License-Identifier: MIT
// Build, start, verify and package a project made from the starter. The project's dev.mjs calls
// main(). Finds Visual Studio or Emscripten, fetches the pinned Slang compiler once and
// installs the model importer once. Nothing is installed outside the project and the renderer.
import { spawn } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { join, relative, resolve } from 'node:path';
import { SLANG, ToolError as Stop } from '../../tools/toolchain.mjs';
import { fetchAllBasis, hasCachedBasis } from '../../raysynapse/assets/basis.mjs';
import {
  absoluteBasisMessage,
  acquireProjectLock,
  basisFetchFix,
  buildPlayer,
  formatCheckText,
  formatCompareText,
  formatDoctorText,
  formatShotText,
  resolveBasisDir,
  runCheck,
  runDoctor,
  runList,
  runShot,
  MAX_TIMEOUT,
  TIME_LIMIT,
} from './agent.mjs';
import { runAllCleanups } from './browser.mjs';
import { comparePngFiles } from './compare.mjs';
import { ProblemError, coded, emitJson, emitUnexpectedError, makeProblem, problemFromError } from './errors.mjs';
import { develop } from './live.mjs';
import { formatMeasureText, runMeasure } from './measure.mjs';
import { describe, fileName, knownToWindows, packageWeb, packageWindows, builtProgram, serveFolder } from './package.mjs';
import { MAX_FRAMES } from './script.mjs';

export { SLANG };
const windows = process.platform === 'win32';

export const usage = `./dev [command] [options] [-- player options]        (PowerShell: ./dev.cmd)

  (no command)    Build and play. The Windows player on Windows, the browser elsewhere
  build           Build without starting
  check           Build and run headless scripted verification (--windows|--web|--all)
  shot            Play a JSON input script (60 Hz default) and save PNGs + UTF-8 state JSONs (--input; defaults to Windows on Windows, web elsewhere)
  measure         Play the same frames several times and report how long they take (--keep, --against, --budget)
  compare A B     Compare two PNG images (--out diff.png, --threshold N, --max-percent N)
  package         Build and write dist/windows and dist/web, ready to share
  serve           Serve dist/web under a subfolder, the way a plain web host does
  upgrade [REV]   Move to the newest renderer, or to a commit, branch or tag
  doctor          Check Node, git, compilers, Emscripten, Slang, Playwright/Chromium and GPU
  docs [TOPIC]    Read offline API digest index, module, recipe or symbol lookup
  list            List starter commands and built players
  help            Show this text

  --web           Use the browser player
  --windows       Use the Windows player
  --all           With check, run both players and compare their final frames
  --json          Print one JSON object on stdout (human progress goes to stderr)
  --input SCRIPT  With shot or measure, path to a JSON script or inline JSON (relative to cwd)
  --out PATH      Output directory (check, shot, measure) or diff PNG path (compare), relative to cwd
  --frames N      With check or measure, number of scripted frames to draw (default 60, or 600)
  --threshold N   With compare or check, channel diff threshold 0..255 (default 0 for compare, 2 for check --all)
  --max-percent N With compare or check, allowed differing pixel percentage (default 0.5)
  --quality NAME  With shot or measure, low, medium or high
  --size WxH      With shot or measure, picture size (default 1280x720)
  --runs N        With measure, how often the frames are played (default 6)
  --keep NAME     With measure, keep this build to compare with later
  --against NAME  With measure, play this build and the kept one in turns. Fails when slower
  --tolerance N   With --against, percent of change that does not matter (default 5)
  --budget MS     With measure, fail when slow frames take longer than this
  --timeout SEC   Whole-command timeout in seconds across build and run (default 1200)
  --locale TAG    Pin capture locale tag for check/shot (default en-US)
  --no-debug      With check or shot on Windows, skip the D3D12 debug layer
  --disable-webgpu With check or shot on Web, launch Chromium without WebGPU
  --port N        Port for the browser. Default 8080, 0 picks a free one
  --clean         Build from scratch. Use it after restoring files with old dates
  --pinned        Ignore raysynapse.local.json and use the renderer pinned in raysynapse.json
  --upscale-runtime DIR With package on Windows, copy only the owner's locked, signed runtime

Windows player options follow --, for example -- --smoke 180 --capture frame.png`;

const COMMANDS = ['run', 'build', 'check', 'shot', 'measure', 'compare', 'package', 'serve', 'doctor', 'docs', 'list', 'help'];

const cliStop = (code, ...lines) => coded(new Stop(...lines), code, { stage: 'usage' });

function parseNumberFlag(name, value, min, max, integer = false) {
  const n = Number(value);
  if (value === undefined || value === '' || !Number.isFinite(n) || (integer && !Number.isInteger(n)) || n < min || n > max)
    throw cliStop('RS-CLI-OPTION', `Use ${name} with a ${integer ? 'whole ' : ''}number from ${min} to ${max}.`);
  return n;
}

export function parse(args, platform = process.platform) {
  const split = args.indexOf('--');
  const own = split < 0 ? args : args.slice(0, split);
  const out = {
    command: 'run',
    web: platform !== 'win32',
    windows: false,
    all: false,
    json: false,
    port: 8080,
    build: false,
    clean: false,
    help: false,
    input: null,
    out: null,
    frames: undefined,
    timeout: undefined,
    threshold: undefined,
    maxPercent: undefined,
    quality: undefined,
    runs: undefined,
    keep: undefined,
    against: undefined,
    tolerance: undefined,
    budget: undefined,
    width: undefined,
    height: undefined,
    locale: undefined,
    debug: true,
    disableWebgpu: false,
    upscaleRuntime: undefined,
    positionals: [],
    extra: split < 0 ? [] : args.slice(split + 1),
  };
  let chosenWeb = false;
  for (let i = 0; i < own.length; ++i) {
    const arg = own[i];
    if (arg === '--web') chosenWeb = out.web = true;
    else if (arg === '--windows') out.windows = true;
    else if (arg === '--all') out.all = true;
    else if (arg === '--json') out.json = true;
    else if (arg === '--clean') out.clean = true;
    else if (arg === '--no-debug') out.debug = false;
    else if (arg === '--disable-webgpu') out.disableWebgpu = true;
    else if (arg === '--build') out.command = 'build'; // The spelling of earlier projects.
    else if (arg === '--help' || arg === '-h') out.command = 'help';
    else if (arg === '--port') {
      const value = own[++i] ?? '';
      if (!/^\d{1,5}$/.test(value) || Number(value) > 65535) throw cliStop('RS-CLI-OPTION', 'Use --port with a number from 0 to 65535.');
      chosenWeb = out.web = true;
      out.port = Number(value);
    } else if (arg === '--input') {
      out.input = own[++i];
      if (!out.input) throw cliStop('RS-CLI-ARGUMENT', 'Missing value after --input.');
    } else if (arg === '--out') {
      out.out = own[++i];
      if (!out.out) throw cliStop('RS-CLI-ARGUMENT', 'Missing value after --out.');
    } else if (arg === '--upscale-runtime') {
      out.upscaleRuntime = own[++i];
      if (!out.upscaleRuntime || out.upscaleRuntime.startsWith('--')) throw cliStop('RS-CLI-ARGUMENT', 'Missing folder after --upscale-runtime.');
    } else if (arg === '--frames') {
      out.frames = parseNumberFlag('--frames', own[++i], 1, MAX_FRAMES, true);
    } else if (arg === '--runs') {
      out.runs = parseNumberFlag('--runs', own[++i], 3, 100, true);
    } else if (arg === '--tolerance') {
      out.tolerance = parseNumberFlag('--tolerance', own[++i], 0, 100, false);
    } else if (arg === '--budget') {
      out.budget = parseNumberFlag('--budget', own[++i], 0.1, 1000, false);
    } else if (arg === '--keep' || arg === '--against') {
      const value = own[++i] ?? '';
      if (!/^\w[\w.-]{0,63}$/.test(value)) throw cliStop('RS-CLI-ARGUMENT', `Use ${arg} with a name of letters, digits, dots and dashes, such as before.`);
      out[arg.slice(2)] = value;
    } else if (arg === '--timeout') {
      out.timeout = parseNumberFlag('--timeout', own[++i], 1, MAX_TIMEOUT, false);
    } else if (arg === '--locale') {
      const value = own[++i] ?? '';
      if (!/^[A-Za-z]{2,3}(?:[-_][A-Za-z0-9]{2,8})*$/.test(value))
        throw cliStop('RS-CLI-OPTION', 'Use --locale with a BCP-47 tag such as en-US.');
      out.locale = value.replace('_', '-');
    } else if (arg === '--threshold') {
      out.threshold = parseNumberFlag('--threshold', own[++i], 0, 255, true);
    } else if (arg === '--max-percent') {
      out.maxPercent = parseNumberFlag('--max-percent', own[++i], 0, 100, false);
    } else if (arg === '--quality') {
      const value = own[++i];
      if (!['low', 'medium', 'high'].includes(value))
        throw cliStop('RS-CLI-OPTION', 'Use --quality with low, medium or high.');
      out.quality = value;
    } else if (arg === '--size') {
      const value = own[++i] ?? '';
      const match = /^(\d+)x(\d+)$/.exec(value);
      if (!match) throw cliStop('RS-CLI-OPTION', 'Use --size WIDTHxHEIGHT, for example 1280x720.');
      const w = Number(match[1]), h = Number(match[2]);
      if (Math.min(w, h) < 16 || Math.max(w, h) > 8192)
        throw cliStop('RS-CLI-OPTION', 'Use a size from 16 to 8192 pixels per side.');
      out.width = w;
      out.height = h;
    } else if (i === 0 && COMMANDS.includes(arg)) {
      out.command = arg;
    } else if (!arg.startsWith('-') && out.command === 'compare') {
      out.positionals.push(arg);
    } else {
      throw cliStop('RS-CLI-OPTION', `Unknown option ${arg}.`, 'Run ./dev help');
    }
  }
  out.build = out.command === 'build';
  out.help = out.command === 'help';
  if (out.windows && chosenWeb) throw cliStop('RS-CLI-TARGET', 'Choose one of --web and --windows.');
  if (out.all && (out.windows || chosenWeb)) throw cliStop('RS-CLI-TARGET', 'Do not combine --all with --windows or --web.');
  if (out.all && out.command !== 'check') throw cliStop('RS-CLI-TARGET', `--all only applies to check, not ${out.command}.`, `Run ./dev ${out.command} with --windows or --web.`);
  if (out.windows && platform !== 'win32') throw cliStop('RS-CLI-TARGET', 'The Windows player is built on Windows.', 'Use --web here.');
  if (out.windows) out.web = false;
  if (out.web && out.extra.length) throw cliStop('RS-CLI-OPTION', 'Options after -- belong to the Windows player.', 'For the browser add ?smoke=180 to the address.');
  if (out.command === 'shot' && !out.input) throw cliStop('RS-CLI-ARGUMENT', 'shot needs --input <script.json or inline JSON>.', 'Example: ./dev shot --input \'[{"shot":"start"}]\'');
  if (out.against && out.runs < 6) throw cliStop('RS-CLI-OPTION', 'Use --runs 6 or more with --against. Fewer pairs prove nothing.');
  if (out.command === 'compare' && out.positionals.length !== 2) throw cliStop('RS-CLI-ARGUMENT', 'compare needs two PNG paths: ./dev compare <a.png> <b.png>.');
  out.chosenWeb = chosenWeb;

  // Without a choice, package writes everything this computer can build.
  if (out.command !== 'package') out.targets = out.all ? (platform === 'win32' ? ['windows', 'web'] : ['web']) : [out.web ? 'web' : 'windows'];
  else if (chosenWeb) out.targets = ['web'];
  else if (out.windows) out.targets = ['windows'];
  else out.targets = platform === 'win32' ? ['windows', 'web'] : ['web'];
  if (out.upscaleRuntime && (out.command !== 'package' || !out.targets.includes('windows')))
    throw cliStop('RS-CLI-OPTION', '--upscale-runtime is only for a Windows game package.');
  return out;
}

const freePort = (port) => new Promise((done, fail) => {
  const probe = createServer().once('error', fail).listen(port, '127.0.0.1', () => {
    const { port: chosen } = probe.address();
    probe.close(() => done(chosen));
  });
});
const wait = (child) => new Promise((done, fail) => {
  child.once('error', fail);
  child.once('exit', (code) => done(code ?? 0));
});
const openPort = (port) => freePort(port).catch(() => {
  throw coded(new Stop(`Port ${port} is in use.`, `Add --port ${port + 1}, or --port 0 for a free one.`), 'RS-SETUP-PORT', { stage: 'setup' });
});

const settingsOf = (project) => JSON.parse(readFileSync(join(project, 'raysynapse.json'), 'utf8'));

function origin(project, context) {
  if (context.pinned) return `RaySynapse ${String(context.revision).slice(0, 12)}, pinned in raysynapse.json`;
  return `RaySynapse in ${relative(project, context.root) || context.root} (raysynapse.local.json)`;
}

// Install SIGINT/SIGTERM cleanup around bounded commands so Ctrl-C kills child trees,
// closes browsers/servers, releases locks, prints RS-CLI-INTERRUPTED JSON (under --json) and exits 130.
export async function withSignalCleanup(fn, { json = false, command = 'check', exit = (code) => process.exit(code) } = {}) {
  let interrupted = false;
  let cleanupPromise = null;
  const onSignal = () => {
    if (interrupted) return;
    interrupted = true;
    cleanupPromise = (async () => {
      await runAllCleanups().catch(() => {});
      if (json) {
        emitJson({
          ok: false,
          command,
          stage: 'run',
          problems: [makeProblem('RS-CLI-INTERRUPTED', {
            stage: 'run',
            message: `Command "${command}" was interrupted by signal (exit 130).`,
          })],
        });
      } else {
        console.error(`\n[RS-CLI-INTERRUPTED] Command "${command}" was interrupted (exit 130).`);
      }
      return exit(130);
    })();
  };
  process.on('SIGINT', onSignal);
  process.on('SIGTERM', onSignal);
  if (windows) process.on('SIGBREAK', onSignal);
  try {
    const result = await fn(() => interrupted);
    if (cleanupPromise) return (await cleanupPromise) ?? 130;
    return result;
  } catch (error) {
    if (cleanupPromise) return (await cleanupPromise) ?? 130;
    throw error;
  } finally {
    process.off('SIGINT', onSignal);
    process.off('SIGTERM', onSignal);
    if (windows) process.off('SIGBREAK', onSignal);
  }
}

async function packageGame(project, options, context) {
  const { title } = settingsOf(project);
  // Populate the unified Basis Universal cache once (Wasm encoder/transcoder + C++ transcoder)
  // so every packaged target builds with matched compressed packs + transcoder, never a mismatch.
  const basisDir = resolveBasisDir(process.env);
  if (!hasCachedBasis('all', { cacheDir: basisDir })) {
    try {
      await fetchAllBasis({ cacheDir: basisDir });
    } catch (error) {
      throw new ProblemError(
        'RS-BUILD-BASIS-CACHE',
        `Cannot package compressed textures: ${absoluteBasisMessage(error.message, context.root)}`,
        {
          stage: 'setup',
          file: basisDir,
          fix: basisFetchFix(context.root),
        },
      );
    }
  }
  const made = [];
  const outputs = {};
  const problems = [];
  const lock = acquireProjectLock(project, 'package');
  try {
    for (const target of options.targets) {
      const built = await buildPlayer(project, context, target, {
        clean: options.clean,
        capture: options.json,
        textures: 'compressed',
        timeoutMs: (options.timeout ?? TIME_LIMIT) * 1000,
        limitSeconds: options.timeout ?? TIME_LIMIT,
        log: (chunk) => process.stderr.write(String(chunk)),
        json: options.json,
      });
      if (options.json && !built.ok) {
        emitJson({
          ok: false, command: 'package', title, stage: built.stage, outputs,
          dropped: built.dropped ?? 0,
          ...(built.log ? { log: built.log } : {}),
          problems: built.problems,
        });
        return 1;
      }
      try {
        const result = target === 'web' ? packageWeb(project, title) : packageWindows(project, title, { upscaleRuntime: options.upscaleRuntime });
        made.push([target, result]);
        outputs[target] = {
          folder: resolve(result.folder),
          ...(result.program ? { program: resolve(result.program) } : {}),
          archive: resolve(result.archive),
          bytes: result.bytes,
          unlistedNotices: result.unlisted ?? [],
        };
      } catch (error) {
        if (options.json) {
          problems.push(problemFromError(error, 'package', 'RS-PACKAGE-MISSING'));
          emitJson({ ok: false, command: 'package', title, stage: 'package', outputs, problems });
          return 1;
        }
        throw coded(new Stop(error.message), error.code ?? 'RS-PACKAGE-MISSING', { stage: 'package', file: error.file });
      }
    }
  } finally {
    lock.release();
  }
  if (options.json) {
    emitJson({ ok: true, command: 'package', title, outputs, problems: [] });
    return 0;
  }
  console.log(`\nPackaged ${title} with ${origin(project, context)}`);
  for (const [target, result] of made) console.log(`\n${target === 'web' ? 'Browser' : 'Windows'}  ${describe(result)}`);
  if (made.some(([target]) => target === 'windows')) {
    console.log(`\nSend the Windows archive. Players unpack it and start ${fileName(title)}.exe.`);
    if (knownToWindows(fileName(title)))
      console.log('  Windows starts its Game Bar for a program called Game.exe, which can hold up the first seconds of play.\n' +
        '  Give the game its own name under "title" in raysynapse.json and package again.');
  }
  if (made.some(([target]) => target === 'web'))
    console.log('\nUpload the contents of dist/web to any static web host. It must be served over HTTPS.\nTry it first with ./dev serve. README.md lists hosts and their settings.');
  if (!context.pinned && context.revision)
    console.log(`\nA teammate who clones this game builds with the pinned ${String(context.revision).slice(0, 12)}.\nCheck that revision yourself with ./dev package --pinned`);
  return 0;
}

const STOP_HINT = (pid) => windows
  ? `Send SIGINT/SIGTERM or run taskkill /PID ${pid} /T /F`
  : `Send SIGINT or SIGTERM to PID ${pid}`;

async function serve(project, options) {
  const folder = resolve(project, 'dist/web');
  if (!existsSync(join(folder, 'index.html')))
    throw coded(new Stop('dist/web does not exist yet.', 'Run ./dev package first.'), 'RS-PACKAGE-MISSING', { stage: 'package', file: join(folder, 'index.html') });
  const prefix = 'games/' + fileName(settingsOf(project).title).toLowerCase();
  const server = await serveFolder(folder, prefix, await openPort(options.port));
  const port = server.address().port;
  const url = `http://127.0.0.1:${port}/${prefix}/`;
  if (options.json) {
    emitJson({ ok: true, command: 'serve', event: 'ready', url, port, folder, pid: process.pid, stop: STOP_HINT(process.pid), problems: [] }, true);
  } else {
    console.log(`\nServing dist/web at ${url}\nOpen it in desktop Chrome or Edge. Press Ctrl+C to stop.`);
  }
  return new Promise((done) => {
    const close = () => {
      server.closeAllConnections?.();
      server.close(() => done(0));
    };
    process.once('SIGINT', close);
    process.once('SIGTERM', close);
  });
}

async function run(project, options, context) {
  if (options.command === 'doctor') {
    const report = await runDoctor(project, context);
    const { _browser, _vsEnv, _studio, ...publicReport } = report;
    void _browser; void _vsEnv; void _studio;
    if (options.json) emitJson(publicReport);
    else console.log(formatDoctorText(publicReport));
    return publicReport.ok ? 0 : 1;
  }
  if (options.command === 'list') {
    const report = runList(project, context);
    if (options.json) emitJson(report);
    else {
      console.log('Commands');
      for (const c of report.commands) console.log(`  ${c.name.padEnd(10)} ${c.description}`);
      console.log('\nPlayers');
      for (const p of report.players) console.log(`  ${p.target.padEnd(10)} ${p.built ? 'built' : 'not built'}  ${p.artifact}`);
    }
    return 0;
  }
  if (options.command === 'compare') {
    const report = comparePngFiles(options.positionals[0], options.positionals[1], {
      out: options.out,
      threshold: options.threshold ?? 0,
      maxPercent: options.maxPercent ?? 0.5,
    });
    if (options.json) emitJson(report);
    else console.log(formatCompareText(report));
    return report.ok ? 0 : 1;
  }
  if (options.command === 'check') {
    return withSignalCleanup(async (isInterrupted) => {
      const report = await runCheck(project, context, {
        windows: options.windows,
        web: options.chosenWeb,
        all: options.all,
        frames: options.frames,
        out: options.out,
        clean: options.clean,
        timeout: options.timeout,
        locale: options.locale,
        threshold: options.threshold,
        maxPercent: options.maxPercent,
        debug: options.debug,
        disableWebgpu: options.disableWebgpu,
        log: (chunk) => process.stderr.write(String(chunk)),
      });
      if (isInterrupted()) return 130;
      if (options.json) emitJson(report);
      else console.log(formatCheckText(report));
      return report.ok ? 0 : 1;
    }, { json: options.json, command: 'check' });
  }
  if (options.command === 'shot') {
    return withSignalCleanup(async (isInterrupted) => {
      const report = await runShot(project, context, {
        windows: options.windows,
        web: options.chosenWeb,
        input: options.input,
        out: options.out,
        clean: options.clean,
        timeout: options.timeout,
        locale: options.locale,
        width: options.width,
        height: options.height,
        quality: options.quality,
        debug: options.debug,
        disableWebgpu: options.disableWebgpu,
        log: (chunk) => process.stderr.write(String(chunk)),
      });
      if (isInterrupted()) return 130;
      if (options.json) emitJson(report);
      else console.log(formatShotText(report));
      return report.ok ? 0 : 1;
    }, { json: options.json, command: 'shot' });
  }
  if (options.command === 'measure') {
    return withSignalCleanup(async (isInterrupted) => {
      const { windows: native, chosenWeb: web, input, out, frames, clean, timeout, locale, width, height, quality, runs, keep, against, tolerance, budget } = options;
      const report = await runMeasure(project, context, {
        windows: native, web, input, out, frames, clean, timeout, locale, width, height, quality, runs, keep, against, tolerance, budget,
        log: (chunk) => process.stderr.write(String(chunk)),
      });
      if (isInterrupted()) return 130;
      if (options.json) emitJson(report);
      else console.log(formatMeasureText(report));
      return report.ok ? 0 : 1;
    }, { json: options.json, command: 'measure' });
  }
  if (options.command === 'package') return withSignalCleanup(() => packageGame(project, options, context), { json: options.json, command: 'package' });
  if (options.command === 'serve') return serve(project, options);
  if (options.build) {
    return withSignalCleanup(async (isInterrupted) => {
      const target = options.web ? 'web' : 'windows';
      const lock = acquireProjectLock(project, 'build');
      try {
        const built = await buildPlayer(project, context, target, {
          clean: options.clean,
          capture: options.json,
          timeoutMs: (options.timeout ?? TIME_LIMIT) * 1000,
          limitSeconds: options.timeout ?? TIME_LIMIT,
          log: (chunk) => process.stderr.write(String(chunk)),
          json: options.json,
        });
        if (isInterrupted()) return 130;
        if (options.json) {
          emitJson({
            ok: built.ok,
            command: 'build',
            target,
            ...(built.stage ? { stage: built.stage } : {}),
            folder: built.folder,
            player: built.player,
            ...(built.program ? { program: built.program } : {}),
            ...(built.entry ? { entry: built.entry } : {}),
            durationMs: built.durationMs,
            dropped: built.dropped ?? 0,
            ...(built.log ? { log: built.log } : {}),
            problems: built.problems,
          });
          return built.ok ? 0 : 1;
        }
        console.log(`Built ${built.player}`);
        return 0;
      } finally {
        lock.release();
      }
    }, { json: options.json, command: 'build' });
  }

  // Interactive / live dev run (uses shared buildPlayer).
  const target = options.web ? 'web' : 'windows';
  const built = await withSignalCleanup(() => buildPlayer(project, context, target, {
    clean: options.clean,
    capture: false,
    timeoutMs: (options.timeout ?? TIME_LIMIT) * 1000,
    limitSeconds: options.timeout ?? TIME_LIMIT,
    json: options.json,
  }), { json: options.json, command: 'run' });
  if (typeof built === 'number') return built;
  const { player } = built;
  // A scripted native run draws its frames and exits, so there is no session to follow.
  if (!options.web && options.extra.some((arg) => ['--smoke', '--tour', '--hdr-probe', '--capture', '--script', '--help', '-h'].includes(arg))) {
    const code = await wait(spawn(builtProgram(player), options.extra, {
      cwd: project, stdio: options.json ? ['ignore', 'ignore', 'inherit'] : 'inherit',
    }));
    if (options.json) {
      emitJson({
        ok: code === 0,
        command: 'run',
        target: 'windows',
        program: resolve(builtProgram(player)),
        exitCode: code,
        problems: code === 0 ? [] : [makeProblem('RS-RUN-CRASH', { stage: 'run', message: `Player exited with code ${code}.` })],
      });
    }
    return code;
  }
  // A project made before live editing has no channel to its game. Run it without live updates.
  if (!existsSync(join(project, 'host/live.hpp'))) {
    if (!options.web) return wait(spawn(builtProgram(player), options.extra, { cwd: project, stdio: 'inherit' }));
    const port = await openPort(options.port);
    const url = `http://127.0.0.1:${port}/`;
    if (options.json) emitJson({ ok: true, command: 'run', event: 'ready', target: 'web', url, port, player: resolve(player), pid: process.pid, stop: STOP_HINT(process.pid), problems: [] }, true);
    else console.log(`\nOpen ${url} in desktop Chrome or Edge. Press Ctrl+C to stop.`);
    process.once('SIGINT', () => {});
    return wait(spawn(process.execPath, [join(context.root, 'tools/serve.mjs'), String(port), player], { stdio: options.json ? ['ignore', 'ignore', 'inherit'] : 'inherit' }));
  }
  const port = options.web ? await openPort(options.port) : 0;
  return develop({
    project,
    ...built,
    web: options.web,
    port,
    extra: options.extra,
    log: options.json ? (...a) => console.error(...a) : console.log,
    quietChild: options.json,
    onReady: options.json ? (info) => {
      emitJson({
        ok: true,
        command: 'run',
        event: 'ready',
        ...info,
        ...(info.player ? { player: resolve(info.player) } : {}),
        ...(info.program ? { program: resolve(info.program) } : {}),
        pid: process.pid,
        stop: STOP_HINT(process.pid),
        problems: [],
      }, true);
    } : undefined,
  });
}

// context comes from the project's dev.mjs. Projects made before it existed pass none and
// name this checkout as "root" in raysynapse.json.
export async function main(project, args, context = {}) {
  const split = args.indexOf('--');
  const own = split < 0 ? args : args.slice(0, split);
  const wantJson = own.includes('--json');
  const command = COMMANDS.includes(own[0]) ? own[0] : (own.includes('--build') ? 'build' : 'run');
  try {
    const options = parse(args);
    if (options.help) {
      if (options.json) {
        emitJson({ ok: true, command: 'help', usage, problems: [] });
        return 0;
      }
      console.log(usage);
      return 0;
    }
    return await run(project, options, { root: resolve(import.meta.dirname, '../..'), pinned: false, ...context });
  } catch (error) {
    if (error instanceof Stop || error instanceof ProblemError) {
      if (wantJson) {
        emitJson({
          ok: false,
          command,
          stage: error.stage ?? 'setup',
          problems: [problemFromError(error, error.stage ?? 'setup', 'RS-CLI-OPTION')],
        });
      } else {
        const prefix = error.code ? `[${error.code}] ` : '';
        console.error('\n' + prefix + error.message);
      }
      return 1;
    }
    // In --json mode every exit path prints exactly one JSON object, including unexpected exceptions.
    if (wantJson) {
      emitUnexpectedError(error, command, resolve(project, 'out'));
      return 1;
    }
    throw error;
  }
}
