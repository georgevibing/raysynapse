// SPDX-License-Identifier: MIT
// Find the compilers without a developer shell. Shared by ./dev, make start and
// projects made from the starter, and by npx raysynapse shaders. Only fetchSlang downloads anything, into out/ by default.
import { execFile, execFileSync, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readdirSync, renameSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { homedir } from 'node:os';
import { delimiter, dirname, join, resolve } from 'node:path';

const root = resolve(import.meta.dirname, '..');
const windows = process.platform === 'win32';

export const SLANG = {
  version: '2026.24',
  files: {
    'win32-x64': ['windows-x86_64.zip', '3866878c106ec82fae7cc2f5e000c588358c23f99f4a89032661085653ae2254'],
    'win32-arm64': ['windows-aarch64.zip', '801dd5fcd92fcd48e524632e3fc8c1eda7c9a29eb97c0d1634f52ce6a79c8ad1'],
    'linux-x64': ['linux-x86_64.tar.gz', '3fca796a0b71bee278f1cde48fd8fb4e3d18033dd62cd3e556a2661377dc5b47'],
    'linux-arm64': ['linux-aarch64.tar.gz', 'd4512f1f9edf939980dd46dd42489aa60b7bce0bf8c93622922aab73108d06d3'],
    'darwin-arm64': ['macos-aarch64.zip', '43547fea11471b7982e2589d1c632b2f055f69416d049bc17c4202f5347d2f0c'],
    'darwin-x64': ['macos-x86_64.zip', '815504bdfe959ca0bda173df2f27bc9088d5377abe91d35da8ff920ddcb3aff4'],
  },
};

// An expected problem with steps the user can take.
export class ToolError extends Error {
  constructor(message, ...hints) {
    super([message, ...hints.map((hint) => '  ' + hint)].join('\n'));
    this.summary = message;
    this.hints = hints;
  }
}

const pathKey = (env) => Object.keys(env).find((key) => key.toUpperCase() === 'PATH') ?? 'PATH';

export function which(name, env) {
  for (const folder of (env[pathKey(env)] ?? '').split(delimiter).filter(Boolean))
    for (const suffix of windows ? ['.exe', '.cmd', '.bat'] : ['']) {
      const file = join(folder.replace(/^"|"$/g, ''), name + suffix);
      if (existsSync(file) && statSync(file).isFile()) return file; // Emscripten has a folder named cmake.
    }
  return null;
}

export function findVisualStudio(env) {
  if (!windows) return null;
  const where = join(env['ProgramFiles(x86)'] ?? 'C:\\Program Files (x86)', 'Microsoft Visual Studio/Installer/vswhere.exe');
  if (!existsSync(where)) return null;
  try {
    return execFileSync(where, ['-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
      '-property', 'installationPath', '-utf8'], { encoding: 'utf8', windowsHide: true, timeout: 10000 }).split(/\r?\n/)[0].trim() || null;
  } catch {
    return null;
  }
}

// The variables an x64 developer prompt would set, so any terminal works.
export async function studioEnvironment(studio, env) {
  const script = join(studio, 'VC/Auxiliary/Build/vcvars64.bat').replaceAll('/', '\\');
  const text = await new Promise((done) =>
    execFile(env.ComSpec ?? 'cmd.exe', ['/d', '/s', '/c', `""${script}" >nul 2>nul && set"`],
      { encoding: 'utf8', windowsVerbatimArguments: true, windowsHide: true, env, maxBuffer: 1 << 22 }, (error, stdout) => done(error ? '' : stdout)));
  const out = Object.fromEntries(text.split(/\r?\n/).map((line) => /^([^=]+)=(.*)$/.exec(line)?.slice(1)).filter(Boolean));
  if (!out.INCLUDE) throw new ToolError('Visual Studio could not set up its C++ tools.', 'Repair the Desktop development with C++ workload in the Visual Studio Installer.');
  return out;
}

// CMake and Ninja that ship with Visual Studio.
export function bundledTools(studio) {
  const base = join(studio, 'Common7/IDE/CommonExtensions/Microsoft/CMake');
  return { cmake: join(base, 'CMake/bin/cmake.exe'), ninja: join(base, 'Ninja/ninja.exe') };
}

// The folder that holds emcmake. Looks at the active SDK first, then beside the checkout and at home.
export function findEmscripten(env) {
  const candidates = [
    env.EMSDK && join(env.EMSDK, 'upstream/emscripten'),
    env.EMSCRIPTEN,
    ...['emcmake', 'emcc'].map((name) => which(name, env)).filter(Boolean).flatMap((file) => [dirname(file), join(dirname(file), '../libexec')]),
    ...[join(root, 'out/tools/emsdk'), join(root, '../emsdk'), join(homedir(), 'emsdk')].map((sdk) => join(sdk, 'upstream/emscripten')),
  ].filter(Boolean);
  return candidates.map((folder) => resolve(folder)).find((folder) => existsSync(join(folder, 'cmake/Modules/Platform/Emscripten.cmake'))) ?? null;
}

const slangName = windows ? 'slangc.exe' : 'slangc';
// tools is the folder downloads go to. A project passes its own so they survive a renderer upgrade.
const slangFolder = (tools) => join(tools ?? join(root, 'out/tools'), 'slang-' + SLANG.version);
const slangMatches = (file) => {
  const { stdout, stderr } = spawnSync(file, ['-v'], { encoding: 'utf8', windowsHide: true });
  return `${stdout}${stderr}`.includes(SLANG.version);
};

// SLANGC, then the pinned version on PATH, then an earlier download.
export function findSlang(env, tools) {
  if (env.SLANGC) {
    if (!existsSync(env.SLANGC)) throw new ToolError(`SLANGC names a missing file, ${env.SLANGC}.`);
    return env.SLANGC;
  }
  const installed = which('slangc', env);
  if (installed && slangMatches(installed)) return installed;
  const ready = join(slangFolder(tools), 'bin', slangName);
  return existsSync(ready) ? ready : null;
}

export async function fetchSlang(env, log = console.log, tools) {
  const found = findSlang(env, tools);
  if (found) return found;
  const folder = slangFolder(tools), ready = join(folder, 'bin', slangName);
  const [file, hash] = SLANG.files[`${process.platform}-${process.arch}`] ?? [];
  if (!file) throw new ToolError(`No Slang ${SLANG.version} download is listed for this system.`, 'Set SLANGC to a slangc you built.');
  const url = `https://github.com/shader-slang/slang/releases/download/v${SLANG.version}/slang-${SLANG.version}-${file}`;
  log(`Downloading the Slang ${SLANG.version} shader compiler into ${folder}`);
  let bytes;
  try {
    const reply = await fetch(url);
    if (!reply.ok) throw Error('HTTP ' + reply.status);
    bytes = Buffer.from(await reply.arrayBuffer());
  } catch (error) {
    throw new ToolError(`Slang could not be downloaded. ${error.cause?.code ?? error.message}`, 'Check the connection and run this again,',
      `or unpack ${url}`, `into ${folder}`);
  }
  if (createHash('sha256').update(bytes).digest('hex') !== hash) throw new ToolError('The Slang download does not match its known SHA-256. It was not used.', 'Run this again.');
  const partial = folder + '.partial';
  rmSync(partial, { recursive: true, force: true });
  mkdirSync(partial, { recursive: true });
  const archive = join(partial, file);
  writeFileSync(archive, bytes);
  // Windows and macOS ship bsdtar, which also reads zip files.
  const tar = windows ? join(env.SystemRoot ?? 'C:\\Windows', 'System32/tar.exe') : 'tar';
  if (spawnSync(tar, ['-xf', archive, '-C', partial], { stdio: 'ignore', windowsHide: true }).status !== 0 || !existsSync(join(partial, 'bin', slangName)))
    throw new ToolError('Slang could not be unpacked.', `Unpack ${url}`, `into ${folder}`);
  rmSync(archive);
  rmSync(folder, { recursive: true, force: true });
  renameSync(partial, folder);
  return ready;
}

// A copy of env in which installed tools are on PATH. Anything already active stays first.
// A developer shell for another architecture is left alone so the caller can report it.
export async function activate(env) {
  const studio = findVisualStudio(env);
  let out = { ...env };
  if (studio && !env.INCLUDE && !env.VSCMD_ARG_TGT_ARCH) out = await studioEnvironment(studio, env).catch(() => out);
  const add = (folder) => {
    const key = pathKey(out);
    out[key] = [out[key], folder].filter(Boolean).join(delimiter);
  };
  if (studio)
    for (const [name, file] of Object.entries(bundledTools(studio))) if (!which(name, out) && existsSync(file)) add(dirname(file));
  const emscripten = findEmscripten(env);
  if (emscripten && !which('emcmake', out)) {
    add(emscripten);
    // Windows SDKs bring their own Python. emsdk_env would set these.
    const sdk = resolve(emscripten, '../..'), python = join(sdk, 'python');
    if (existsSync(join(sdk, '.emscripten'))) out.EM_CONFIG ??= join(sdk, '.emscripten');
    const own = windows && existsSync(python) && readdirSync(python).map((name) => join(python, name, 'python.exe')).find((file) => existsSync(file));
    if (own) out.EMSDK_PYTHON ??= own;
  }
  if (!which('slangc', out)) {
    const slang = findSlang(out);
    if (slang) add(dirname(slang));
  }
  return out;
}
