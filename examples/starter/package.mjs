// SPDX-License-Identifier: MIT
// Turn the built players of a starter project into folders and archives to share.
// ./dev package and ./dev serve in a project call this.
import { cpSync, existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { basename, extname, join, relative, resolve, sep } from 'node:path';
import { crc32, deflateRawSync } from 'node:zlib';

// "My first game!" becomes MyFirstGame. Letters and digits of any script stay.
export function fileName(title) {
  const words = String(title).normalize('NFC').split(/[^\p{L}\p{N}]+/u).filter(Boolean);
  return words.map((word) => word.charAt(0).toUpperCase() + word.slice(1)).join('').slice(0, 48) || 'Game';
}

// The Windows program a build wrote into its player folder. A project made before the
// program was called playtest.exe still builds game.exe.
export const builtProgram = (player) => ['playtest.exe', 'game.exe'].map((name) => join(player, name)).find((file) => existsSync(file)) ?? join(player, 'playtest.exe');
// Windows starts its Game Bar for a program with this name. On the test computer the window
// then stopped for up to 12 seconds right after it opened, in about every second start.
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
const SYSTEM = /^(?:kernel32|user32|gdi32|ole32|oleaut32|advapi32|shell32|shlwapi|d3d12|dxgi|dwmapi|winmm|xinput1_4|ws2_32|bcrypt|ntdll|ucrtbase|api-ms-win-[\w-]+)\.dll$/i;
export const foreign = (names) => names.filter((name) => !SYSTEM.test(name));

// A zip archive with deflate. Entries are [{ name, data }] with forward slashes.
export function zip(entries, date = new Date()) {
  const time = (date.getHours() << 11) | (date.getMinutes() << 5) | (date.getSeconds() >> 1);
  const day = (Math.max(0, date.getFullYear() - 1980) << 9) | ((date.getMonth() + 1) << 5) | date.getDate();
  const parts = [], central = [];
  let at = 0;
  for (const { name, data } of entries) {
    const path = Buffer.from(name, 'utf8'), packed = deflateRawSync(data, { level: 9 });
    const stored = packed.length < data.length ? packed : data, method = stored === packed ? 8 : 0;
    const shared = Buffer.alloc(26);
    shared.writeUInt16LE(20, 0);      // Version needed.
    shared.writeUInt16LE(0x800, 2);   // UTF-8 names.
    shared.writeUInt16LE(method, 4);
    shared.writeUInt16LE(time, 6);
    shared.writeUInt16LE(day, 8);
    shared.writeUInt32LE(crc32(data), 10);
    shared.writeUInt32LE(stored.length, 14);
    shared.writeUInt32LE(data.length, 18);
    shared.writeUInt16LE(path.length, 22);
    const local = Buffer.concat([Buffer.from([0x50, 0x4b, 3, 4]), shared, path, stored]);
    const entry = Buffer.alloc(46);
    entry.writeUInt32LE(0x02014b50, 0);
    entry.writeUInt16LE(20, 4);
    shared.copy(entry, 6);
    entry.writeUInt32LE(at, 42);
    central.push(entry, path);
    parts.push(local);
    at += local.length;
  }
  const directory = Buffer.concat(central), end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0);
  end.writeUInt16LE(entries.length, 8);
  end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(directory.length, 12);
  end.writeUInt32LE(at, 16);
  return Buffer.concat([...parts, directory, end]);
}

function listFiles(folder) {
  return readdirSync(folder, { recursive: true, withFileTypes: true }).filter((item) => item.isFile())
    .map((item) => relative(folder, join(item.parentPath, item.name)).replaceAll('\\', '/')).sort();
}
const archive = (folder, top) => zip(listFiles(folder).map((name) => ({ name: top ? `${top}/${name}` : name, data: readFileSync(join(folder, name)) })));
const megabytes = (bytes) => (bytes / 1048576).toFixed(1) + ' MB';
const sizeOf = (folder) => listFiles(folder).reduce((sum, name) => sum + statSync(join(folder, name)).size, 0);

// Build into a sibling and swap, so a failure leaves the previous package whole.
function replace(folder, fill) {
  const pending = folder + '.pending';
  rmSync(pending, { recursive: true, force: true });
  mkdirSync(pending, { recursive: true });
  try {
    fill(pending);
  } catch (error) {
    rmSync(pending, { recursive: true, force: true });
    throw error;
  }
  rmSync(folder, { recursive: true, force: true });
  renameSync(pending, folder);
}

// dist/windows/<Name>.exe with shaders/ and content/, and dist/<Name>-windows.zip.
export function packageWindows(project, title) {
  const player = join(project, 'out/windows/player'), name = fileName(title), dist = join(project, 'dist');
  const built = builtProgram(player), exe = readFileSync(built);
  const missing = foreign(imports(exe));
  if (missing.length)
    throw Error(`${basename(built)} needs ${missing.join(', ')}, which a player's computer may not have.\n` +
      '  Keep CMAKE_MSVC_RUNTIME_LIBRARY in CMakeLists.txt and ship any other DLL beside the program.');
  replace(join(dist, 'windows'), (folder) => {
    // Leftovers of an interrupted model install or of a restart by ./dev are not part of the game.
    // Nor is a program an earlier build left under the other name.
    const others = ['playtest.exe', 'game.exe'].map((file) => join(player, file)).filter((file) => file !== built);
    cpSync(player, folder, { recursive: true, filter: (source) => !/[\\/]\.pending-|[\\/](?:game|playtest)\.previous\.exe$/.test(source) && !others.includes(source) });
    renameSync(join(folder, basename(built)), join(folder, name + '.exe'));
  });
  const file = join(dist, `${name}-windows.zip`);
  writeFileSync(file, archive(join(dist, 'windows'), name));
  return { folder: join(dist, 'windows'), program: join(dist, 'windows', name + '.exe'), archive: file, bytes: sizeOf(join(dist, 'windows')) };
}

// dist/web with index.html beside everything it loads, and dist/<Name>-web.zip.
export function packageWeb(project, title) {
  const player = join(project, 'out/web/player'), name = fileName(title), dist = join(project, 'dist');
  const files = readdirSync(player, { withFileTypes: true }).filter((item) => item.isFile()).map((item) => item.name);
  for (const needed of ['index.html', 'game.js', 'game.wasm'])
    if (!files.includes(needed)) throw Error(`${join(player, needed)} is missing. Build the browser player first.`);
  // A page that reaches outside its own folder breaks when hosted under a path.
  for (const name of files.filter((file) => /\.(?:html|js|mjs)$/.test(file) && file !== 'game.js')) {
    const rooted = /(?:src|href)=["']\/(?!\/)|(?:fetch|import)\(\s*["'`]\/(?!\/)/.exec(readFileSync(join(player, name), 'utf8'));
    if (rooted) throw Error(`${name} loads a file from the site root (${rooted[0]}). Use a relative address so the game works in a subfolder.`);
  }
  replace(join(dist, 'web'), (folder) => {
    for (const file of files) cpSync(join(player, file), join(folder, file));
  });
  const file = join(dist, `${name}-web.zip`);
  writeFileSync(file, archive(join(dist, 'web'), '')); // index.html at the top, as itch.io expects.
  return { folder: join(dist, 'web'), archive: file, bytes: sizeOf(join(dist, 'web')) };
}

export const describe = (result) => `${megabytes(result.bytes)} in ${result.folder}\n  Archive ${result.archive}`;

// Serve a folder under /<prefix>/ the way a plain static host does. Only the three types a
// browser insists on are named. Everything else is sent as bytes.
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
    const data = readFileSync(file);
    reply.writeHead(200, { 'Content-Type': types[extname(file)] ?? 'application/octet-stream', 'Content-Length': data.length, 'Cache-Control': 'no-cache' });
    reply.end(request.method === 'HEAD' ? undefined : data);
  });
  return new Promise((done, fail) => server.once('error', fail).listen(port, '127.0.0.1', () => done(server)));
}
