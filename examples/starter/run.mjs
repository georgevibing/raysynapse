// SPDX-License-Identifier: MIT
// Build, start, verify and package a project made from the starter. The project's dev.mjs calls
// main(). Finds Visual Studio or Emscripten, fetches the pinned Slang compiler once and
// installs the model importer once. Nothing is installed outside the project and the renderer.
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, readdirSync, readFileSync, rmSync } from 'node:fs';
import { createServer } from 'node:net';
import { delimiter, dirname, join, relative, resolve } from 'node:path';
import { SLANG, ToolError as Stop, bundledTools, fetchSlang, findEmscripten, findVisualStudio, studioEnvironment, which } from '../../tools/toolchain.mjs';
import {
  buildPlayerCaptured,
  formatCheckText,
  formatCompareText,
  formatDoctorText,
  formatShotText,
  runCheck,
  runDoctor,
  runList,
  runShot,
} from './agent.mjs';
import { comparePngFiles } from './compare.mjs';
import { ProblemError, coded, makeProblem, problemFromError } from './errors.mjs';
import { develop } from './live.mjs';
import { describe, fileName, knownToWindows, packageWeb, packageWindows, builtProgram, serveFolder } from './package.mjs';

export { SLANG };
const windows = process.platform === 'win32';

export const usage = `./dev [command] [options] [-- player options]        (PowerShell: ./dev.cmd)

  (no command)    Build and play. The Windows player on Windows, the browser elsewhere
  build           Build without starting
  check           Build and run headless scripted verification (--windows|--web|--all)
  shot            Play a JSON input script and save named PNGs and state JSONs (--input)
  compare A B     Compare two PNG images (--out diff.png, --threshold N, --max-percent N)
  package         Build and write dist/windows and dist/web, ready to share
  serve           Serve dist/web under a subfolder, the way a plain web host does
  upgrade [REV]   Move to the newest renderer, or to a commit, branch or tag
  doctor          Check Node, git, compilers, Emscripten, Slang, Playwright/Chromium and GPU
  list            List starter commands and built players
  help            Show this text

  --web           Use the browser player
  --windows       Use the Windows player
  --all           With check, run both players and compare their final frames
  --json          Print one JSON object on stdout (human progress goes to stderr)
  --input SCRIPT  With shot, path to a JSON script or inline JSON
  --out PATH      Output directory (check, shot) or diff PNG path (compare)
  --frames N      With check, number of scripted frames to draw (default 60)
  --threshold N   With compare or check, channel diff threshold 0..255 (default 0 for compare, 2 for check --all)
  --max-percent N With compare or check, allowed differing pixel percentage (default 0.5)
  --quality NAME  With shot, low, medium or high
  --size WxH      With shot, capture size (default 1280x720)
  --timeout SEC   Maximum build/run time in seconds (default 300)
  --no-debug      With check or shot on Windows, skip the D3D12 debug layer
  --disable-webgpu With check or shot on Web, launch Chromium without WebGPU
  --port N        Port for the browser. Default 8080, 0 picks a free one
  --clean         Build from scratch. Use it after restoring files with old dates
  --pinned        Ignore raysynapse.local.json and use the renderer pinned in raysynapse.json

Windows player options follow --, for example -- --smoke 180 --capture frame.png`;

const COMMANDS = ['run', 'build', 'check', 'shot', 'compare', 'package', 'serve', 'doctor', 'list', 'help'];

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
    width: undefined,
    height: undefined,
    debug: true,
    disableWebgpu: false,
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
    } else if (arg === '--frames') {
      out.frames = parseNumberFlag('--frames', own[++i], 1, 36000, true);
    } else if (arg === '--timeout') {
      out.timeout = parseNumberFlag('--timeout', own[++i], 1, 3600, false);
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
  if (out.windows && platform !== 'win32') throw cliStop('RS-CLI-TARGET', 'The Windows player is built on Windows.', 'Use --web here.');
  if (out.windows) out.web = false;
  if (out.web && out.extra.length) throw cliStop('RS-CLI-OPTION', 'Options after -- belong to the Windows player.', 'For the browser add ?smoke=180 to the address.');
  if (out.command === 'shot' && !out.input) throw cliStop('RS-CLI-ARGUMENT', 'shot needs --input <script.json or inline JSON>.', 'Example: ./dev shot --input \'[{"shot":"start"}]\'');
  if (out.command === 'compare' && out.positionals.length !== 2) throw cliStop('RS-CLI-ARGUMENT', 'compare needs two PNG paths: ./dev compare <a.png> <b.png>.');
  out.chosenWeb = chosenWeb;

  // Without a choice, package writes everything this computer can build.
  if (out.command !== 'package') out.targets = out.all ? (platform === 'win32' ? ['windows', 'web'] : ['web']) : [out.web ? 'web' : 'windows'];
  else if (chosenWeb) out.targets = ['web'];
  else if (out.windows) out.targets = ['windows'];
  else out.targets = platform === 'win32' ? ['windows', 'web'] : ['web'];
  return out;
}

// ---------- tools ----------

async function tools(web, env) {
  const studio = windows ? findVisualStudio(env) : null;
  if (!web && !studio)
    throw coded(new Stop('Visual Studio with C++ was not found.', 'Install Visual Studio 2022 or newer and tick Desktop development with C++.',
      'https://visualstudio.microsoft.com/downloads/', 'Or run ./dev --web, which needs Emscripten instead.'), 'RS-SETUP-VS', { stage: 'setup' });
  const building = web ? { ...env } : await studioEnvironment(studio, env);
  const bundled = studio ? bundledTools(studio) : {};
  const find = (name) => which(name, building) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
  const cmake = find('cmake'), ninja = find('ninja');
  const install = (id, brew) => windows ? `Install it with winget install ${id}, then open a new terminal.`
    : process.platform === 'darwin' ? `Install it with brew install ${brew}` : `Install the ${brew} package for your system.`;
  if (!cmake) throw coded(new Stop('CMake 3.28 or newer was not found.', install('Kitware.CMake', 'cmake')), 'RS-SETUP-CMAKE', { stage: 'setup' });
  if (!ninja) throw coded(new Stop('Ninja was not found.', install('Ninja-build.Ninja', 'ninja')), 'RS-SETUP-NINJA', { stage: 'setup' });
  const emscripten = web ? findEmscripten(env) : null;
  const toolchain = emscripten && join(emscripten, 'cmake/Modules/Platform/Emscripten.cmake');
  if (web && !toolchain)
    throw coded(new Stop('Emscripten was not found.', 'Install it once:', '  git clone https://github.com/emscripten-core/emsdk',
      ...(windows ? ['  cd emsdk', '  ./emsdk.bat install 7.0.5', '  ./emsdk.bat activate 7.0.5', 'Then set EMSDK to that folder, or keep it beside the game or in your home folder.']
        : ['  cd emsdk && ./emsdk install 7.0.5 && ./emsdk activate 7.0.5', 'Then set EMSDK to that folder, or keep it in your home folder.'])), 'RS-SETUP-EMSCRIPTEN', { stage: 'setup' });
  return { cmake, ninja, toolchain, env: building };
}

function installImporter(root, env, log = console.log, toStderr = false) {
  if (existsSync(join(root, 'node_modules/@gltf-transform/core/package.json'))) return;
  const { packageManager } = JSON.parse(readFileSync(join(root, 'package.json'), 'utf8'));
  log(`Installing the model importer once in ${root}`);
  const args = ['install', '--frozen-lockfile', '--ignore-scripts'];
  const pnpm = which('pnpm', env), npm = which('npm', env);
  const [file, all] = pnpm ? [pnpm, args] : [npm, ['exec', '--yes', '--', packageManager, ...args]];
  const stdio = toStderr ? ['ignore', 'pipe', 'pipe'] : 'inherit';
  const result = file && (windows && /\.(cmd|bat)$/i.test(file)
    ? spawnSync(env.ComSpec ?? 'cmd.exe', ['/d', '/s', '/c', `""${file}" ${all.join(' ')}"`], { cwd: root, stdio, windowsVerbatimArguments: true })
    : spawnSync(file, all, { cwd: root, stdio }));
  if (toStderr && result?.stdout) process.stderr.write(result.stdout);
  if (toStderr && result?.stderr) process.stderr.write(result.stderr);
  if (!result || result.status !== 0)
    throw coded(new Stop('The model importer could not be installed.', `Run pnpm install --frozen-lockfile in ${root}`, 'Install pnpm with npm install --global pnpm'), 'RS-SETUP-IMPORTER', { stage: 'setup' });
}

// ---------- build and start ----------

function step(file, args, options, failure, toStderr = false) {
  const result = spawnSync(file, args, { stdio: toStderr ? ['ignore', 'pipe', 'pipe'] : 'inherit', ...options });
  if (toStderr && result.stdout) process.stderr.write(result.stdout);
  if (toStderr && result.stderr) process.stderr.write(result.stderr);
  if (result.error) throw coded(new Stop(`Could not start ${file}. ${result.error.message}`), 'RS-BUILD-FAILED', { stage: 'build' });
  if (result.status !== 0) throw failure;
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

// Configure and build one player for interactive/live mode. Returns its folder and rebuild handle.
async function build(project, context, web, clean, json = false) {
  const log = json ? (...a) => console.error(...a) : console.log;
  const tool = await tools(web, process.env);
  const slangc = await fetchSlang(tool.env, log, context.tools);
  if (readdirSync(join(project, 'models')).some((name) => /\.glb$/i.test(name))) installImporter(context.root, process.env, log, json);
  const folder = join(project, 'out', web ? 'web' : 'windows');
  if (clean) rmSync(folder, { recursive: true, force: true });
  // A downloaded Slang keeps its libraries beside it. Not every system looks there.
  const library = process.platform === 'darwin' ? 'DYLD_LIBRARY_PATH' : 'LD_LIBRARY_PATH';
  const env = windows ? tool.env : { ...tool.env, [library]: [resolve(dirname(slangc), '../lib'), tool.env[library]].filter(Boolean).join(delimiter) };
  const environment = { env, cwd: project };
  step(tool.cmake, ['-S', project, '-B', folder, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', `-DCMAKE_MAKE_PROGRAM=${tool.ninja}`,
    `-DRAYSYNAPSE_ROOT=${context.root.replaceAll('\\', '/')}`, `-DSLANGC=${slangc}`, `-DNODE_EXECUTABLE=${process.execPath}`,
    ...(tool.toolchain ? [`-DCMAKE_TOOLCHAIN_FILE=${tool.toolchain}`] : [])],
  environment, coded(new Stop('The project could not be configured. Read the first error above.', 'If tools or folders moved, run the same command with --clean.'), 'RS-BUILD-CONFIGURE', { stage: 'build' }), json);
  step(tool.cmake, ['--build', folder], environment, coded(new Stop('The build failed. Fix the first error above and run again.',
    'The last working player was kept.'), 'RS-BUILD-FAILED', { stage: 'build' }), json);
  // Later builds for a running game. They show their output and hand it back.
  const make = (targets) => new Promise((done) => {
    const child = spawn(tool.cmake, ['--build', folder, ...(targets.length ? ['--target', ...targets] : [])], { ...environment, stdio: ['ignore', 'pipe', 'pipe'] });
    let output = '';
    const outStream = json ? process.stderr : process.stdout;
    for (const stream of [child.stdout, child.stderr])
      stream.on('data', (part) => {
        output += part;
        outStream.write(part);
      });
    child.once('error', (error) => done({ ok: false, output: error.message })).once('exit', (code) => done({ ok: code === 0, output }));
  });
  // What a running game can take without a restart: its content and its surface shaders.
  const listed = spawnSync(tool.cmake, ['--build', folder, '--target', 'help'], { ...environment, encoding: 'utf8' }).stdout ?? '';
  const targets = ['content', ...new Set([...listed.matchAll(/^(?:.*[\\/])?(game-material-[\w-]+): phony/gm)].map((match) => match[1]))];
  return { player: join(folder, 'player'), folder, make, targets };
}
const settingsOf = (project) => JSON.parse(readFileSync(join(project, 'raysynapse.json'), 'utf8'));

function origin(project, context) {
  if (context.pinned) return `RaySynapse ${String(context.revision).slice(0, 12)}, pinned in raysynapse.json`;
  return `RaySynapse in ${relative(project, context.root) || context.root} (raysynapse.local.json)`;
}

const emitJson = (obj, singleLine = false) => {
  process.stdout.write((singleLine ? JSON.stringify(obj) : JSON.stringify(obj, null, 2)) + '\n');
};

async function packageGame(project, options, context) {
  const { title } = settingsOf(project);
  const made = [];
  const outputs = {};
  const problems = [];
  for (const target of options.targets) {
    if (options.json) {
      const built = await buildPlayerCaptured(project, context, target, {
        clean: options.clean,
        timeoutMs: (options.timeout ?? 300) * 1000,
        log: (chunk) => process.stderr.write(String(chunk)),
      });
      if (!built.ok) {
        emitJson({ ok: false, command: 'package', title, stage: built.stage, outputs, problems: built.problems });
        return 1;
      }
    } else {
      await build(project, context, target === 'web', options.clean, false);
    }
    try {
      const result = target === 'web' ? packageWeb(project, title) : packageWindows(project, title);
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
    const close = () => server.close(() => done(0));
    process.once('SIGINT', close);
    process.once('SIGTERM', close);
  });
}

async function run(project, options, context) {
  if (options.command === 'doctor') {
    const report = await runDoctor(project, context);
    const { _browser, ...publicReport } = report;
    void _browser;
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
    const report = await runCheck(project, context, {
      windows: options.windows,
      web: options.chosenWeb,
      all: options.all,
      frames: options.frames,
      out: options.out,
      clean: options.clean,
      timeout: options.timeout,
      threshold: options.threshold,
      maxPercent: options.maxPercent,
      debug: options.debug,
      disableWebgpu: options.disableWebgpu,
      log: (chunk) => process.stderr.write(String(chunk)),
    });
    if (options.json) emitJson(report);
    else console.log(formatCheckText(report));
    return report.ok ? 0 : 1;
  }
  if (options.command === 'shot') {
    const report = await runShot(project, context, {
      windows: options.windows,
      web: options.chosenWeb,
      input: options.input,
      out: options.out,
      clean: options.clean,
      timeout: options.timeout,
      width: options.width,
      height: options.height,
      quality: options.quality,
      debug: options.debug,
      disableWebgpu: options.disableWebgpu,
      log: (chunk) => process.stderr.write(String(chunk)),
    });
    if (options.json) emitJson(report);
    else console.log(formatShotText(report));
    return report.ok ? 0 : 1;
  }
  if (options.command === 'package') return packageGame(project, options, context);
  if (options.command === 'serve') return serve(project, options);
  if (options.build) {
    if (options.json) {
      const target = options.web ? 'web' : 'windows';
      const built = await buildPlayerCaptured(project, context, target, {
        clean: options.clean,
        timeoutMs: (options.timeout ?? 300) * 1000,
        log: (chunk) => process.stderr.write(String(chunk)),
      });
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
        problems: built.problems,
      });
      return built.ok ? 0 : 1;
    }
    const built = await build(project, context, options.web, options.clean, false);
    console.log(`Built ${built.player}`);
    return 0;
  }

  // Interactive / live dev run.
  const built = await build(project, context, options.web, options.clean, options.json), { player } = built;
  // A scripted native run draws its frames and leaves. Nothing to follow.
  if (!options.web && options.extra.some((arg) => ['--smoke', '--tour', '--capture', '--script', '--help', '-h'].includes(arg))) {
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
  // A project made before live editing has no channel to its game. It plays as before.
  if (!existsSync(join(project, 'host/live.hpp'))) {
    if (!options.web) return wait(spawn(builtProgram(player), options.extra, { cwd: project, stdio: 'inherit' }));
    const port = await openPort(options.port);
    const url = `http://127.0.0.1:${port}/`;
    if (options.json) emitJson({ ok: true, command: 'run', event: 'ready', target: 'web', url, port, player: resolve(player), pid: process.pid, stop: STOP_HINT(process.pid), problems: [] }, true);
    else console.log(`\nOpen ${url} in desktop Chrome or Edge. Press Ctrl+C to stop.`);
    process.once('SIGINT', () => {});
    return wait(spawn(process.execPath, [join(context.root, 'website/serve.mjs'), String(port), player], { stdio: options.json ? ['ignore', 'ignore', 'inherit'] : 'inherit' }));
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
    if (!(error instanceof Stop) && !(error instanceof ProblemError)) throw error;
    if (wantJson) {
      emitJson({
        ok: false,
        command,
        stage: error.stage ?? 'setup',
        problems: [problemFromError(error, error.stage ?? 'setup', 'RS-CLI-OPTION')],
      });
    } else {
      console.error('\n' + error.message);
    }
    return 1;
  }
}
