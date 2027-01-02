// SPDX-License-Identifier: MIT
// Serve what somebody wants to look at: an address as it is, a Vite project with its own Vite, or a folder of files.
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { createServer } from 'node:http';
import { basename, dirname, extname, join, relative, resolve, sep } from 'node:path';
import { Trouble } from './browser.mjs';

const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.mjs': 'text/javascript; charset=utf-8', '.wasm': 'application/wasm', '.json': 'application/json', '.css': 'text/css; charset=utf-8', '.png': 'image/png', '.jpg': 'image/jpeg', '.svg': 'image/svg+xml', '.webp': 'image/webp' };

/** A small server for files. `extra` answers some paths itself: it takes a path and gives bytes, text or a file name. */
export async function files(root, extra = () => null) {
  const server = createServer((request, response) => {
    let path = '/';
    try { path = decodeURIComponent(new URL(request.url, 'http://x').pathname); } catch { /* Not an address. */ }
    const own = extra(path), at = own?.file ?? resolve(root, '.' + sep + path), file = !own?.file && existsSync(at) && statSync(at).isDirectory() ? join(at, 'index.html') : at;
    const inside = own || file === root || file.startsWith(resolve(root) + sep);
    if (own?.text === undefined && (!inside || !existsSync(file) || !statSync(file).isFile())) return response.writeHead(404).end('Not found');
    const body = own?.text ?? readFileSync(file);
    response.writeHead(200, { 'Content-Type': own?.type ?? types[extname(own?.text === undefined ? file : path || '.html')] ?? (own?.text === undefined ? 'application/octet-stream' : types['.html']), 'Cache-Control': 'no-store' }).end(body);
  });
  await new Promise((done, failed) => server.once('error', failed).listen(0, '127.0.0.1', done));
  return { url: `http://127.0.0.1:${server.address().port}/`, close: async () => { server.closeAllConnections(); await new Promise((done) => server.close(done)); } };
}

const free = async () => { const { url, close } = await files('.', () => null); await close(); return new URL(url).port; };

/** Vite of the project in `folder` or above it. */
export function viteOf(folder) {
  for (let at = resolve(folder); ; at = dirname(at)) {
    const script = join(at, 'node_modules/vite/bin/vite.js');
    if (existsSync(script)) return script;
    if (dirname(at) === at) return null;
  }
}

/** The folder whose settings and `public` files a page uses: the nearest one with a package.json or settings of Vite. */
function projectOf(folder) {
  for (let at = resolve(folder); ; at = dirname(at)) {
    if (readdirSync(at).some((name) => name === 'package.json' || /^vite\.config\.\w+$/.test(name))) return at;
    if (dirname(at) === at) return resolve(folder);
  }
}

async function vite(script, folder, timeout) {
  const port = await free(), url = `http://127.0.0.1:${port}/`;
  const child = spawn(process.execPath, [script, '--host', '127.0.0.1', '--port', port, '--strictPort', '--clearScreen', 'false'], { cwd: folder, stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true, env: { ...process.env, NO_COLOR: '1', BROWSER: 'none' } });
  let said = '';
  for (const stream of [child.stdout, child.stderr]) stream.on('data', (data) => { said = (said + data).slice(-4000); });
  const close = async () => {
    if (child.exitCode !== null) return;
    const gone = new Promise((done) => child.once('exit', done));
    if (process.platform === 'win32') spawnSync('taskkill', ['/pid', String(child.pid), '/t', '/f'], { stdio: 'ignore', windowsHide: true });
    else child.kill();
    await Promise.race([gone, new Promise((done) => setTimeout(done, 2000))]);
  };
  for (const end = Date.now() + timeout; Date.now() < end; await new Promise((done) => setTimeout(done, 50))) {
    if (child.exitCode !== null) throw new Trouble(`Vite stopped: ${said.trim().split('\n').slice(-6).join(' ')}`);
    // Vite prints its address when it listens. A page of its own is not needed for that.
    if (said.includes(`:${port}`)) return { url, close };
  }
  await close();
  throw new Trouble(`Vite did not start in ${timeout / 1000} s. ${said.trim().split('\n').at(-1) ?? ''}`);
}

/** What to serve for `target`: an address, a folder with an index.html, or an HTML file. Says so at once when there is nothing. */
export function locate(target = '.') {
  if (/^https?:\/\//.test(target)) return { url: target };
  const [path, query = ''] = target.split(/(?=\?)/);
  // `/menu.html` is an address in this project, unless the disk has such a file.
  const at = path.startsWith('/') && !existsSync(path) ? resolve('.' + path) : resolve(path), page = extname(at) === '.html' ? basename(at) : '', folder = page ? dirname(at) : at;
  const there = existsSync(join(folder, page || 'index.html')), script = viteOf(folder), project = script && projectOf(folder);
  // A project of Vite can keep its pages in a folder that only its settings name.
  if (!there && !(project === at && !page)) throw new Trouble(`${relative('.', join(folder, page || 'index.html')).replaceAll('\\', '/') || target} does not exist.`, 'Run this in the folder of your index.html, or give the path of a page or the address of a running server.');
  return { script, project, folder, page, query };
}

/** Returns an address for the result of `locate`. */
export async function serve({ url, script, project, folder, page, query }, { timeout = 30000 } = {}) {
  if (url) return { url, how: url, close: async () => {} };
  const served = script ? await vite(script, project, timeout) : await files(folder), inside = script ? relative(project, folder).replaceAll('\\', '/') : '';
  return { ...served, url: served.url + (inside && inside + '/') + page + query, how: script ? 'Vite' : 'a plain server' };
}

const digits = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
/** An error with the line of the file as somebody wrote it. A server such as Vite sends TypeScript as other lines, with a map at the end. */
export async function written(error, url) {
  const [all, path, line, column] = error.match(/\(([^()\s]+\.\w+):(\d+):(\d+)\)$/) ?? [];
  if (!all) return error;
  try {
    const code = await (await fetch(new URL('/' + path, url), { signal: AbortSignal.timeout(2000) })).text(), map = code.match(/sourceMappingURL=data:application\/json;[^,]*base64,([\w+/=]+)\s*$/)?.[1];
    if (!map) return error;
    const rows = JSON.parse(Buffer.from(map, 'base64')).mappings.split(';');
    let row = 0, found = 0;
    for (let i = 0; i < Number(line); ++i) {
      let from = 0;
      for (const piece of (rows[i] ?? '').split(',').filter(Boolean)) {
        const numbers = [];
        let value = 0, shift = 0;
        for (const letter of piece) {
          const digit = digits.indexOf(letter);
          value += (digit & 31) << shift;
          if (digit & 32) shift += 5;
          else { numbers.push(value & 1 ? -(value >> 1) : value >> 1); value = shift = 0; }
        }
        from += numbers[0];
        row += numbers[2] ?? 0;
        if (i === Number(line) - 1 && (from < Number(column) || !found)) found = row + 1;
      }
    }
    return found ? error.replace(all, `(${path}:${found})`) : error;
  } catch {
    return error; // The line of the served file is better than none.
  }
}
