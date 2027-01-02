// SPDX-License-Identifier: MIT
// Turn the built players of a starter project into folders and archives to share.
// ./dev package and ./dev serve in a project call this.
import { appendFileSync, copyFileSync, cpSync, createReadStream, existsSync, lstatSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { basename, dirname, extname, join, relative, resolve, sep } from 'node:path';
import { writeZip } from './archive.mjs';
export { zip } from './archive.mjs';
import { coded } from './errors.mjs';
import { cutProgram, packPrograms, sameAfterPacking, shortNames, unpackGroup } from '../../packages/raysynapse/pack-shaders.mjs';
import { core, known } from '../../engine/device/pack-upscaling.mjs';
import { isUpscaleRuntimePath, stageUpscaleRuntime } from './upscale-runtime.mjs';

// "My first game!" becomes MyFirstGame. Letters and digits of any script stay.
export function fileName(title) {
  const words = String(title).normalize('NFC').split(/[^\p{L}\p{N}]+/u).filter(Boolean);
  return words.map((word) => word.charAt(0).toUpperCase() + word.slice(1)).join('').slice(0, 48) || 'Game';
}

// The Windows program in a player folder. Projects made with an older starter build game.exe
// instead of playtest.exe.
export const builtProgram = (player) => ['playtest.exe', 'game.exe'].map((name) => join(player, name)).find((file) => existsSync(file)) ?? join(player, 'playtest.exe');
// Windows starts the Game Bar for a program with this name, which can block the window for
// several seconds after it opens.
export const knownToWindows = (name) => name.toLowerCase() === 'game';

// Names of the DLLs a 64-bit Windows program loads at startup.
export function imports(exe) {
  const fail = () => { throw Error('Not a 64-bit Windows program'); };
  if (exe.length < 0x40 || exe.readUInt16LE(0) !== 0x5a4d) fail();
  const pe = exe.readUInt32LE(0x3c);
  if (pe + 24 > exe.length || exe.readUInt32LE(pe) !== 0x4550) fail();
  const count = exe.readUInt16LE(pe + 6), optional = pe + 24;
  if (exe.readUInt16LE(optional) !== 0x20b) fail(); // PE32+
  const table = exe.readUInt32LE(optional + 120), sections = optional + exe.readUInt16LE(pe + 20);
  // Addresses in the file are relative to where Windows maps each section.
  const offset = (address) => {
    for (let i = 0; i < count; ++i) {
      const at = sections + i * 40, start = exe.readUInt32LE(at + 12), size = Math.max(exe.readUInt32LE(at + 8), exe.readUInt32LE(at + 16));
      if (address >= start && address < start + size) return address - start + exe.readUInt32LE(at + 20);
    }
    fail();
  };
  const names = [];
  for (let at = table && offset(table); table; at += 20) {
    const name = exe.readUInt32LE(at + 12);
    if (!name) break;
    const start = offset(name);
    names.push(exe.toString('latin1', start, exe.indexOf(0, start)));
  }
  return names;
}

// Part of every Windows 10 and 11 installation. Anything else must ship beside the program.
const SYSTEM = /^(?:kernel32|user32|gdi32|ole32|oleaut32|advapi32|comctl32|hid|cfgmgr32|shell32|shlwapi|d3d12|dxgi|dwmapi|winmm|xinput1_4|ws2_32|bcrypt|wintrust|crypt32|version|ntdll|ucrtbase|api-ms-win-[\w-]+)\.dll$/i;
export const foreign = (names) => names.filter((name) => !SYSTEM.test(name));

function listFiles(folder) {
  return readdirSync(folder, { recursive: true, withFileTypes: true }).filter((item) => item.isFile())
    .map((item) => relative(folder, join(item.parentPath, item.name)).replaceAll('\\', '/')).sort();
}
export function writeArchive(file, folder, top) {
  writeZip(file, listFiles(folder).map((name) => ({ name: top ? `${top}/${name}` : name, path: join(folder, name) })));
}
const megabytes = (bytes) => (bytes / 1048576).toFixed(1) + ' MB';
const sizeOf = (folder) => listFiles(folder).reduce((sum, name) => sum + statSync(join(folder, name)).size, 0);

// dist/windows and dist/web are generated outputs. Never take over a link or a
// possible backup from an interrupted run of the earlier packager.
const checkDestination = (folder) => {
  for (const path of [dirname(folder), folder]) {
    const info = lstatSync(path, { throwIfNoEntry: false });
    if (info && !info.isDirectory()) throw coded(Error(`${path} is a file or link. Move it away before packaging.`), 'RS-PACKAGE-DEST', { stage: 'package', file: path });
  }
  if (!existsSync(folder) && lstatSync(folder + '.previous', { throwIfNoEntry: false }))
    throw coded(Error(`${folder}.previous may hold an earlier package. Restore it or move it away before packaging.`), 'RS-PACKAGE-DEST', { stage: 'package', file: folder + '.previous' });
};
function replace(folder, file, top, fill) {
  mkdirSync(dirname(folder), { recursive: true });
  const work = mkdtempSync(folder + '.staging-');
  const pending = join(work, 'next'), previous = join(work, 'previous'), packed = join(work, 'next.zip');
  let moved = false;
  try {
    mkdirSync(pending);
    fill(pending);
    writeArchive(packed, pending, top);
    if (existsSync(folder)) {
      renameSync(folder, previous);
      moved = true;
    }
    renameSync(pending, folder);
    try {
      renameSync(packed, file);
    } catch (error) {
      renameSync(folder, pending); // The archive is open in another program. Keep folder and archive a pair.
      throw error;
    }
    moved = false; // Both outputs are in place, so the old folder can be deleted.
  } catch (error) {
    if (moved) {
      try {
        renameSync(previous, folder);
        moved = false;
      } catch (rollback) {
        throw new AggregateError([error, rollback], `Cannot restore the last package. Recover it from ${previous}.`);
      }
    }
    throw error;
  } finally {
    if (!moved) rmSync(work, { recursive: true, force: true, maxRetries: 5 });
  }
}

// The code that RaySynapse builds into a game, and where each licence is on this computer.
// at.build is the folder the player was built in.
const PARTS = [
  { name: 'RaySynapse renderer', terms: 'MIT', file: 'RaySynapse.txt', from: (at) => join(at.renderer, 'LICENSE'), see: 'https://github.com/georgevibing/raysynapse/blob/main/LICENSE' },
  { name: 'GLM', terms: 'MIT', file: 'GLM.txt', from: (at) => join(at.fetched('glm'), 'copying.txt'), see: 'https://github.com/g-truc/glm/blob/master/copying.txt' },
  // The header ends with its two licences.
  { name: 'stb_truetype', terms: 'MIT or public domain', file: 'stb_truetype.txt',
    absent: (at) => /^ENGINE_BUILD_TEXT:[^=]*=(?:OFF|FALSE|NO|0)\s*$/im.test(at.cache), from: (at) => join(at.fetched('stb_truetype'), 'stb_truetype.h'),
    cut: /This software is available under 2 licenses/, see: 'https://github.com/nothings/stb/blob/master/LICENSE' },
  // Fetched only by a build with text shaping.
  { name: 'HarfBuzz', terms: 'Old MIT', file: 'HarfBuzz.txt', absent: (at) => !existsSync(at.fetched('harfbuzz')), from: (at) => join(at.fetched('harfbuzz'), 'COPYING'),
    see: 'https://github.com/harfbuzz/harfbuzz/blob/main/COPYING' },
  { name: 'SheenBidi', terms: 'Apache-2.0', file: 'SheenBidi.txt', absent: (at) => !existsSync(at.fetched('sheenbidi')), from: (at) => join(at.fetched('sheenbidi'), 'LICENSE'),
    see: 'https://github.com/Tehreer/SheenBidi/blob/master/LICENSE' },
  // A shared dependency folder can exist even when physics is off.
  // A parent project can also enable the module outside the cache.
  { name: 'Jolt Physics', terms: 'MIT', file: 'JoltPhysics.txt',
    absent: (at) => !['engine/physics', 'renderer/physics'].some((folder) => existsSync(join(at.build, folder))) &&
      (/^ENGINE_BUILD_PHYSICS:[^=]*=(?:OFF|FALSE|NO|0)\s*$/im.test(at.cache) ||
        (!/^ENGINE_BUILD_PHYSICS:[^=]*=(?:ON|TRUE|YES|1)\s*$/im.test(at.cache) && !existsSync(at.fetched('jolt')))),
    from: (at) => join(at.fetched('jolt'), 'LICENSE'),
    see: 'https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/LICENSE' },
  // Its changed sources are part of the navigation module.
  { name: 'Recast Navigation, changed', terms: 'Zlib', file: 'Recast.txt', absent: (at) => !['engine/navigation', 'renderer/navigation'].some((folder) => existsSync(join(at.build, folder))),
    from: (at) => join(at.renderer, 'engine/navigation/recast/License.txt'), see: 'https://github.com/recastnavigation/recastnavigation/blob/main/License.txt' },
  // The sources of both decoders end with their licences. A build without the sound module has neither.
  ...[['stb_vorbis', 'MIT or public domain', 'stb_vorbis.c', /This software is available under 2 licenses/, 'https://github.com/nothings/stb/blob/master/LICENSE'],
    ['dr_mp3', 'MIT-0 or public domain', 'dr_mp3.h', /This software is available as a choice of the following licenses/, 'https://github.com/mackron/dr_libs/blob/master/LICENSE']]
    .map(([name, terms, source, cut, see]) => ({ name, terms, file: `${name}.txt`, cut, see,
      absent: (at) => !['engine/sound', 'renderer/sound'].some((folder) => existsSync(join(at.build, folder))),
      from: (at) => join(at.renderer, 'engine/sound/third-party', source) })),
  { name: 'SADIE II, measurements of a head by the University of York', terms: 'Apache-2.0', file: 'SADIE-II.txt',
    absent: (at) => !['engine/sound', 'renderer/sound'].some((folder) => existsSync(join(at.build, folder))),
    from: (at) => join(at.renderer, 'engine/sound/third-party/LICENSE.txt'), cut: /headphones\.inc, made from the SADIE II database/,
    see: 'https://www.york.ac.uk/sadie-project/database.html' },
  { name: 'Speech recordings used to train the mouth shape reader', terms: 'CC BY 4.0, CC BY-SA 3.0 and CC0 1.0', file: 'speech.txt',
    absent: (at) => !['engine/sound', 'renderer/sound'].some((folder) => existsSync(join(at.build, folder))),
    from: (at) => join(at.renderer, 'engine/sound/third-party/speech.txt'), see: 'https://github.com/georgevibing/raysynapse/blob/main/NOTICES.md#speech' },
  // The transcoder is optional. With ENGINE_BASIS_TRANSCODER off the build has no Basis Universal code.
  { name: 'Basis Universal', terms: 'Apache-2.0', file: 'BasisUniversal.txt',
    absent: (at) => /^ENGINE_BASIS_TRANSCODER:[^=]*=(?:OFF|FALSE|NO|0)\s*$/im.test(at.cache),
    from: (at) => [join(at.build, 'engine/device/basis-v1_50_0_2/LICENSE'), join(at.build, 'renderer/device/basis-v1_50_0_2/LICENSE')].find((file) => existsSync(file)),
    see: 'https://github.com/BinomialLLC/basis_universal/blob/v1_50_0_2/LICENSE' },
  // Optional Windows native upscaler MIT interface headers, compiled only when enabled.
  { name: 'NVIDIA Streamline interface headers', terms: 'MIT', file: 'streamline.txt', windows: true,
    absent: (at) => !/^ENGINE_ENABLE_STREAMLINE:[^=]*=(?:ON|TRUE|YES|1)\s*$/im.test(at.cache),
    from: (at) => [join(at.build, 'player/licenses/streamline.txt'), join(at.build, 'licenses/streamline.txt')].find((file) => existsSync(file)),
    see: 'https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/license.txt' },
  { name: 'AMD FidelityFX interface headers', terms: 'MIT', file: 'amd-fidelityfx-interface.txt', windows: true,
    absent: (at) => !/^ENGINE_ENABLE_FSR_SIGNED:[^=]*=(?:ON|TRUE|YES|1)\s*$/im.test(at.cache),
    from: (at) => [join(at.build, 'player/licenses/amd-fidelityfx-interface.txt'), join(at.build, 'licenses/amd-fidelityfx-interface.txt')].find((file) => existsSync(file)),
    see: 'https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v2.4.0/Kits/FidelityFX/api/include/ffx_api.h' },
  { name: 'Emscripten runtime with musl, libc++ and compiler-rt', terms: 'MIT, University of Illinois/NCSA and Apache 2.0 with LLVM exceptions', file: 'Emscripten.txt', web: true,
    from: (at) => join(at.emscripten, 'LICENSE'), see: 'https://github.com/emscripten-core/emscripten/blob/main/LICENSE' },
  { name: 'Emdawnwebgpu, the WebGPU bindings of Dawn', terms: 'BSD 3-Clause', file: 'Emdawnwebgpu.txt', web: true,
    // Emscripten unpacks the port into its cache on the first build. The folder inside is named by the port.
    from: (at) => {
      const port = join(at.emscripten, 'cache/ports/emdawnwebgpu');
      return [port, ...readdirSync(port, { withFileTypes: true }).filter((item) => item.isDirectory()).map((item) => join(port, item.name))]
        .flatMap((folder) => [join(folder, 'webgpu_cpp/LICENSE'), join(folder, 'LICENSE')]).find((file) => existsSync(file));
    },
    // Some releases of the port have separate licence files for Dawn and for the bindings of Emscripten.
    companion: (file) => basename(dirname(file)) === 'webgpu_cpp' ? resolve(dirname(file), '../webgpu/src/LICENSE') : null,
    see: 'https://dawn.googlesource.com/dawn/+/refs/heads/main/LICENSE' },
];

// Write licenses/ into a package: the licence of the renderer and of each library built
// into the player, the licence files kept beside the project's fonts, and NOTICES.txt, which
// lists them all. A text that is not on this computer is listed with its address instead.
// Returns the names of those. options.renderer is the renderer folder, this one by default.
// options.build is the folder the player was built in, the project's out/web or out/windows
// by default.
export function writeNotices(folder, { project, title, web, renderer = resolve(import.meta.dirname, '../..'),
  build = join(project, 'out', web ? 'web' : 'windows') }) {
  const out = join(folder, 'licenses');
  let emscripten = null, cache = '';
  try {
    cache = readFileSync(join(build, 'CMakeCache.txt'), 'utf8');
    const toolchain = /^CMAKE_TOOLCHAIN_FILE:[^=]*=(.+)$/m.exec(cache)?.[1].trim();
    if (toolchain) emscripten = resolve(dirname(toolchain), '../../..');
  } catch { /* Not configured here. The address is listed. */ }
  // Where CMake put a fetched library: the folder FETCHCONTENT_SOURCE_DIR_<NAME> names, or _deps.
  const fetched = (name) => new RegExp(`^FETCHCONTENT_SOURCE_DIR_${name.toUpperCase()}:[^=]*=(.+)$`, 'm').exec(cache)?.[1].trim()
    || join(build, `_deps/${name}-src`);
  mkdirSync(out, { recursive: true });
  const lines = [], missing = [];
  const active = PARTS.filter((part) => (!part.web || web) && (!part.windows || !web) && !part.absent?.({ cache, build, fetched, web }));
  // The site can stage two different builds into the same folder. Only
  // remove files in the renderer's own list, preserving project licences.
  const files = new Set(active.map((part) => part.file));
  for (const part of PARTS) if (!files.has(part.file)) rmSync(join(out, part.file), { force: true });
  for (const part of active) {
    let text = null;
    try {
      const source = part.from({ renderer, build, emscripten, fetched });
      text = readFileSync(source, 'utf8');
      const companion = part.companion?.(source);
      if (companion && existsSync(companion)) text += '\n\n' + readFileSync(companion, 'utf8');
      if (part.cut) text = part.cut.test(text) ? text.slice(text.search(part.cut)).replace(/\*\/\s*$/, '').trimEnd() + '\n' : null;
    } catch { /* Listed with its address below. */ }
    if (text) writeFileSync(join(out, part.file), text);
    else missing.push(part.name);
    lines.push(`${part.name}. ${part.terms}. ${text ? part.file : `Its text was not found on this computer. Copy it from ${part.see}`}`);
  }
  if (!web) lines.push('Microsoft C++ runtime, linked into the program. Covered by the licence of the Visual Studio that built it.');
  // Fonts belong to the project. Licence texts in the same folder are copied with them.
  const fonts = join(project, 'fonts');
  const texts = existsSync(fonts) ? readdirSync(fonts).filter((name) => /\.(?:txt|md)$|^(?:LICEN[CS]E|COPYING|OFL)/i.test(name)).sort() : [];
  for (const name of texts) {
    cpSync(join(fonts, name), join(out, 'fonts-' + name));
    lines.push(`Fonts in fonts/. fonts-${name}`);
  }
  writeFileSync(join(out, 'NOTICES.txt'), [`Notices for ${title}`, '',
    'This game is drawn by the RaySynapse renderer. This folder holds the licences of what',
    'RaySynapse builds into it. Keep the folder with the game when you share it.', '',
    ...lines, '',
    'The list does not cover the game itself. Add the licence of every model, font, sound and',
    'library that ships with it and is not named above.', ''].join('\n'));
  return missing;
}

// The files that a page loads from its own folder: scripts and links in the HTML, and the modules
// and downloads of its scripts. The game does not start if one of them is missing.
function named(player, files) {
  const found = new Map([['index.html', ''], ['game.js', ''], ['game.wasm', '']]);
  // A link to another page or to a download is not something the page loads.
  const patterns = [
    /\b(?:src|href)\s*=\s*["']([^"'?#:]+\.(?:m?js|css|wasm|data|json|png|jpe?g|webp|svg|ico))(?=[?#"'])/g,
    /(?:\bfrom|\bimport(?:\s*\()?|\b(?:fetch|download)\s*\()\s*["'\x60]([^"'\x60?#:$]+\.\w+)(?=[?#"'\x60])/g,
  ];
  for (const name of files.filter((name) => /\.(?:html|js|mjs)$/.test(name) && name !== 'game.js')) {
    const text = readFileSync(join(player, name), 'utf8');
    for (const pattern of patterns) for (const match of text.matchAll(pattern)) {
      if (match[1].startsWith('//')) continue;
      if (match[1].startsWith('/')) throw coded(Error(name + ' loads ' + match[1] + ' from the site root. Use a relative address.'), 'RS-PACKAGE-PATH', { stage: 'package', file: join(player, name) });
      // The folders of unbundled inputs in the build are already embedded in game.data.
      const dep = match[1].replace(/^\.\//, '');
      if (/[\\/]/.test(dep)) throw coded(Error(name + ' loads ' + match[1] + '. Put runtime files beside index.html and update this reference.'), 'RS-PACKAGE-PATH', { stage: 'package', file: join(player, name) });
      if (!found.has(dep)) found.set(dep, name);
    }
  }
  return found;
}

// Refuse to package a build whose CMakeCache has GAME_TEXTURES=compressed with
// ENGINE_BASIS_TRANSCODER=OFF (or UASTC packs without the transcoder compiled in).
function checkPackTranscoderParity(project, web) {
  const build = join(project, 'out', web ? 'web' : 'windows');
  const cacheFile = join(build, 'CMakeCache.txt');
  if (!existsSync(cacheFile)) return;
  const cache = readFileSync(cacheFile, 'utf8');
  const transcoderOn = /^ENGINE_BASIS_TRANSCODER:BOOL=(?:ON|1|TRUE)$/im.test(cache);
  if (transcoderOn) return;
  const texturesCompressed = /^GAME_TEXTURES:STRING=compressed$/im.test(cache);
  if (texturesCompressed) {
    throw Error(
      `Refusing to package ${web ? 'web' : 'windows'}: GAME_TEXTURES=compressed but ENGINE_BASIS_TRANSCODER is OFF in ${cacheFile}. ` +
      'Rebuild with ENGINE_BASIS_TRANSCODER=ON (run "node engine/assets/basis.mjs --fetch" first if offline).',
    );
  }
}

// The optional portable shader payload is stored beside the browser player,
// outside game.data. The documentation site uses the same function.
export function copyUpscalingShaders(player, folder, { required = false } = {}) {
  const source = join(player, 'upscaling'), destination = join(folder, 'upscaling');
  const cache = join(dirname(player), 'CMakeCache.txt');
  const settings = existsSync(cache) ? readFileSync(cache, 'utf8') : '';
  const scripts = readdirSync(player, { withFileTypes: true }).filter((entry) => entry.isFile() && /\.m?js$/.test(entry.name))
    .map((entry) => readFileSync(join(player, entry.name), 'utf8'));
  // A rebuild with the option turned off can leave the old folder behind. If the cache was
  // changed but the rebuild did not finish, the compiled loader still needs the files.
  required ||= (existsSync(source) && !/^GAME_UPSCALING:BOOL=(?:OFF|0|FALSE|NO)$/im.test(settings)) || /^GAME_UPSCALING:BOOL=(?:ON|1|TRUE|YES)$/im.test(settings) ||
    scripts.some((text) => text.includes('upscaling/shaders.json'));
  if (!required) {
    rmSync(destination, { recursive: true, force: true });
    return false;
  }
  const fail = (file, message) => { throw coded(Error(`${file}: ${message}. Rebuild the optional upscaling programs before packaging. The last package was kept.`),
    'RS-PACKAGE-MISSING', { stage: 'package', file }); };
  if (!lstatSync(source, { throwIfNoEntry: false })?.isDirectory()) fail(source, 'expected a folder with the portable shaders, not a file or a link');
  for (const name of ['shaders.json', 'NOTICE.txt']) {
    const file = join(source, name), info = lstatSync(file, { throwIfNoEntry: false });
    if (!info?.isFile()) fail(file, 'expected a regular file, not a folder or a link');
    if (info.size > 32 * 1024 * 1024) fail(file, 'portable shader payload exceeds 32 MiB');
  }
  const shaderFile = join(source, 'shaders.json'), notice = readFileSync(join(source, 'NOTICE.txt'), 'utf8');
  let data;
  try { data = JSON.parse(readFileSync(shaderFile, 'utf8')); }
  catch { fail(shaderFile, 'invalid portable shader JSON'); }
  if (!data || data.format !== 1 || data.notice !== notice || !notice.includes('Copyright (C) 2026 Advanced Micro Devices, Inc.') ||
      !data.files || Array.isArray(data.files) || typeof data.files !== 'object' || [...core].some((name) => !Object.hasOwn(data.files, name)))
    fail(shaderFile, 'portable shader format, complete program set or matching notice is missing');
  for (const [name, text] of Object.entries(data.files)) {
    if (!known(name) || typeof text !== 'string' || !text.length)
      fail(shaderFile, `invalid portable shader ${name}`);
  }
  if (resolve(source) === resolve(destination)) return true;
  // Older engine builds accept only the raw format. A compiled loader advertises
  // this assignment when it also understands the self-contained declaration pack.
  // Never rewrite generated JavaScript or change the ordinary game.data payload.
  const packedLoader = scripts.some((text) => /(?:\.raysynapseUpscalePackedFormat|\[\s*(['"])raysynapseUpscalePackedFormat\1\s*\])\s*=\s*2\b/.test(text));
  let packed;
  if (packedLoader) {
    try {
      const entries = Object.entries(data.files), programs = entries.map(([name, text]) => cutProgram(name, text));
      const names = shortNames([programs.flatMap(([, lines]) => lines).join('\n')]);
      packed = { ...packPrograms(programs, [], names), notice };
      const again = new Map(unpackGroup(packed));
      for (const [name, text] of entries)
        if (!sameAfterPacking(text, again.get(name), names)) throw Error(`${name} changed while packing`);
    } catch (error) { fail(shaderFile, `could not pack portable shaders: ${error.message}`); }
  }
  rmSync(destination, { recursive: true, force: true });
  mkdirSync(destination, { recursive: true });
  if (packed) writeFileSync(join(destination, 'shaders.json'), JSON.stringify(packed) + '\n');
  else copyFileSync(shaderFile, join(destination, 'shaders.json'));
  copyFileSync(join(source, 'NOTICE.txt'), join(destination, 'NOTICE.txt'));
  return true;
}

// dist/windows/<Name>.exe with shaders/ and content/, and dist/<Name>-windows.zip.
export function packageWindows(project, title, { upscaleRuntime, inspectRuntime, reportRuntime } = {}) {
  checkPackTranscoderParity(project, false);
  const player = join(project, 'out/windows/player'), name = fileName(title), dist = join(project, 'dist');
  checkDestination(join(dist, 'windows'));
  const built = builtProgram(player), exe = readFileSync(built);
  const missing = foreign(imports(exe));
  if (missing.length)
    throw coded(Error(`${basename(built)} needs ${missing.join(', ')}, which a player's computer may not have.\n` +
      '  Keep CMAKE_MSVC_RUNTIME_LIBRARY in CMakeLists.txt and ship any other DLL beside the program.'), 'RS-PACKAGE-DLL', { stage: 'package', file: built });
  const file = join(dist, `${name}-windows.zip`);
  let unlisted;
  replace(join(dist, 'windows'), file, name, (folder) => {
    // Leftovers of an interrupted model install or of a restart by ./dev are not part of the game.
    // Nor is a program an earlier build left under the other name.
    const others = ['playtest.exe', 'game.exe'].map((file) => join(player, file)).filter((file) => file !== built);
    cpSync(player, folder, { recursive: true, filter: (source) => !/[\\/]\.pending-|[\\/](?:game|playtest)\.previous\.exe$/.test(source) && !others.includes(source) && !isUpscaleRuntimePath(relative(player, source)) });
    renameSync(join(folder, basename(built)), join(folder, name + '.exe'));
    unlisted = writeNotices(folder, { project, title, web: false });
    const runtimeNotices = stageUpscaleRuntime(upscaleRuntime, folder, { inspect: inspectRuntime, report: reportRuntime });
    if (runtimeNotices.length) appendFileSync(join(folder, 'licenses/NOTICES.txt'),
      '\nGame-supplied upscaling runtimes. Their separate terms and notices accompany the files:\n' + runtimeNotices.join('\n') + '\n');
  });
  return { folder: join(dist, 'windows'), program: join(dist, 'windows', name + '.exe'), archive: file, bytes: sizeOf(join(dist, 'windows')), unlisted };
}

// dist/web with index.html beside everything it loads, and dist/<Name>-web.zip.
export function packageWeb(project, title) {
  checkPackTranscoderParity(project, true);
  const player = join(project, 'out/web/player'), name = fileName(title), dist = join(project, 'dist');
  checkDestination(join(dist, 'web'));
  const files = readdirSync(player, { withFileTypes: true }).filter((item) => item.isFile() && !/\.dll$/i.test(item.name) && !isUpscaleRuntimePath(item.name)).map((item) => item.name);
  if (!files.includes('index.html')) throw coded(Error(`${join(player, 'index.html')} is missing. Build the browser player first.`), 'RS-PACKAGE-MISSING', { stage: 'package', file: join(player, 'index.html') });
  // A package without one of these files can be uploaded, but its game never starts.
  for (const [needed, by] of named(player, files))
    if (!files.includes(needed))
      throw coded(Error(`${join(player, needed)} is missing${by ? `, and ${by} loads it` : ''}. The game cannot start without it.\n` +
        '  Build the browser player again with ./dev build --web. If the file stays missing, add --clean.\n  The last package was kept.'), 'RS-PACKAGE-MISSING', { stage: 'package', file: join(player, needed) });
  // A page that reaches outside its own folder breaks when hosted under a path.
  for (const name of files.filter((file) => /\.(?:html|js|mjs)$/.test(file) && file !== 'game.js')) {
    const rooted = /(?:src|href)=["']\/(?!\/)|(?:fetch|import)\(\s*["'`]\/(?!\/)/.exec(readFileSync(join(player, name), 'utf8'));
    if (rooted) throw coded(Error(`${name} loads a file from the site root (${rooted[0]}). Use a relative address so the game works in a subfolder.`), 'RS-PACKAGE-PATH', { stage: 'package', file: join(player, name) });
  }
  const file = join(dist, `${name}-web.zip`);
  let unlisted;
  replace(join(dist, 'web'), file, '', (folder) => { // index.html at the top of the archive, as itch.io expects.
    for (const file of files) cpSync(join(player, file), join(folder, file));
    copyUpscalingShaders(player, folder);
    // Detail that is streamed while the game runs. Everything else in content/ is in game.data.
    const models = join(player, 'content/models');
    for (const file of existsSync(models) ? readdirSync(models).filter((name) => name.endsWith('.pages')) : [])
      cpSync(join(models, file), join(folder, 'content/models', file));
    unlisted = writeNotices(folder, { project, title, web: true });
  });
  return { folder: join(dist, 'web'), archive: file, bytes: sizeOf(join(dist, 'web')), unlisted };
}

export const describe = (result) => `${megabytes(result.bytes)} in ${result.folder}\n  Archive ${result.archive}` +
  (result.unlisted?.length ? `\n  No licence text on this computer for ${result.unlisted.join(', ')}. licenses/NOTICES.txt says where to copy each from.` : '');

// Answers a request for a file or for a byte range of it. Streamed model detail is read in ranges.
export function sendPart(file, request, reply, headers) {
  const { size } = statSync(file), [, first, end] = /^bytes=(\d+)-(\d*)$/.exec(request.headers.range ?? '') ?? [];
  const start = Number(first ?? 0), last = Math.min(size - 1, end ? Number(end) : size - 1), part = first !== undefined && start <= last;
  reply.writeHead(part ? 206 : 200, { ...headers, 'Accept-Ranges': 'bytes', 'Content-Length': part ? last - start + 1 : size,
    ...(part ? { 'Content-Range': `bytes ${start}-${last}/${size}` } : {}) });
  if (request.method === 'HEAD') return reply.end();
  createReadStream(file, part ? { start, end: last } : {}).on('error', () => reply.destroy()).pipe(reply);
}

// Serves a folder under /<prefix>/ as a static host does. Only the three types that browsers
// require are declared. Everything else is sent as application/octet-stream.
export function serveFolder(folder, prefix, port) {
  const root = resolve(folder), base = `/${prefix}/`;
  const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.wasm': 'application/wasm' };
  const server = createServer((request, reply) => {
    let path;
    try {
      path = decodeURIComponent(new URL(request.url, 'http://localhost').pathname);
    } catch {
      path = '';
    }
    if (path === '/' || path === base.slice(0, -1)) return reply.writeHead(302, { Location: base }).end();
    if (!path.startsWith(base)) return reply.writeHead(404).end('Not found');
    const file = resolve(root, '.' + sep + (path.slice(base.length) || 'index.html'));
    if (!(file + sep).startsWith(root + sep) || !existsSync(file) || !statSync(file).isFile()) return reply.writeHead(404).end('Not found');
    sendPart(file, request, reply, { 'Content-Type': types[extname(file)] ?? 'application/octet-stream', 'Cache-Control': 'no-cache' });
  });
  return new Promise((done, fail) => server.once('error', fail).listen(port, '127.0.0.1', () => done(server)));
}
