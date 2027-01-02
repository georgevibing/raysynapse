// SPDX-License-Identifier: MIT
// Keep a running game in step with the files of its project. Started by ./dev.
//   models/*, levels/*.glb, game.json, shaders/*.slang   imported or compiled again and shown in the running game
//   sounds/*                                             copied, and heard from the next time they are played
//   *.cpp, *.hpp, host/, fonts/, CMakeLists.txt          built again, then the game restarts where it was
// A save that cannot be used leaves the game as it was and puts the reason on screen.
import { spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, mkdirSync, readFileSync, readdirSync, renameSync, rmSync, statSync, watch, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { basename, dirname, extname, join, relative } from 'node:path';
import { isModel } from '../../raysynapse/assets/convert.mjs';
import { refreshModels } from './publish.mjs';
import { builtProgram, sendPart } from './package.mjs';

const isSound = (path) => /^sounds\/.+\.(wav|ogg|mp3)$/i.test(path);

// What a saved file asks for. path is relative to the project, with forward slashes.
//   'content'  the running game can take it
//   'code'     the game has to be built and started again
//   null       nothing to do
export function classify(path) {
  if (/^(out|dist|\.raysynapse|\.git|node_modules)(\/|$)/.test(path) || /(^|\/)[.~#][^/]*$|~$|\.(tmp|swp|bak|blend1?)$/i.test(path)) return null;
  if (isSound(path) || path === 'game.json' || (/^models\/[^/]+$/.test(path) && isModel(path)) || /^models\/.+\.(png|jpe?g|webp|avif|tga|bmp|ktx2|mtl|bin|usd[ac]?)$/i.test(path) || /^levels\/[^/]+\.glb$/i.test(path) || /^shaders\/[^/]+\.slang$/i.test(path)) return 'content';
  if (/\.(cpp|hpp|h|c|cc|cxx|ixx)$/i.test(path) || /^host\//.test(path) || /^(fonts|sounds)\//.test(path) || path === 'CMakeLists.txt' || path === 'raysynapse.json') return 'code';
  return null;
}

// What every file under a folder holds, to see what a build changed. A build can write a file
// again with the same bytes, so the time alone is not enough. known is the last result:
// a file with the same time and size is not read again.
export function snapshot(folder, known = new Map(), into = new Map(), prefix = '') {
  let entries = [];
  try {
    entries = readdirSync(folder, { withFileTypes: true });
  } catch {
    return into;
  }
  for (const entry of entries) {
    const path = join(folder, entry.name), name = prefix + entry.name;
    if (entry.isDirectory()) snapshot(path, known, into, name + '/');
    else if (!entry.name.startsWith('.')) {
      const info = statSync(path, { throwIfNoEntry: false });
      if (!info) continue;
      const stamp = `${info.mtimeMs}:${info.size}`, before = known.get(name);
      into.set(name, before?.stamp === stamp ? before : { stamp, hash: createHash('sha1').update(readFileSync(path)).digest('hex') });
    }
  }
  return into;
}
export const changedFiles = (before, after) => [...after].filter(([name, file]) => before.get(name)?.hash !== file.hash).map(([name]) => name);
export const removedFiles = (before, after) => [...before.keys()].filter((name) => !after.has(name));

// The part of a failed build worth showing in the game: what the importer or compiler said
// about the first thing that failed. project shortens the paths in it.
export function problemFrom(output, project = '') {
  const lines = output.replaceAll('\r', '').split('\n');
  const start = lines.findIndex((line) => line.startsWith('FAILED:'));
  // The command that failed follows FAILED: on one long line. What it printed comes after,
  // up to the next step of the build.
  let said = lines.slice(start < 0 ? 0 : start + 2);
  const end = said.findIndex((line) => /^(FAILED:|ninja: |\[\d+\/\d+\] )/.test(line));
  said = (end < 0 ? said : said.slice(0, end)).map((line) => line.trim()).filter((line) => line && !line.startsWith('RS_PROBLEM ') && !/^[\s|^~'-]+$/.test(line));
  // A compiler prints the name of the file first. Start at its first error.
  const error = said.findIndex((line) => /\berror\b/i.test(line));
  const picked = said.slice(Math.max(error, 0), Math.max(error, 0) + 4).map((line) => {
    for (const root of project ? [project, project.replaceAll('\\', '/')] : []) line = line.replaceAll(root + '/', '').replaceAll(root + '\\', '');
    return line.length > 220 ? line.slice(0, 217) + '...' : line;
  });
  return picked.length ? picked.join('\n') : 'The build failed. Read the terminal.';
}

// One message for the game. See host/live.hpp in the project for the commands.
export const message = (serial, commands) => [serial, ...commands.map((line) => line.replaceAll('\r', '').replaceAll('\n', '\\n'))].join('\n') + '\n';

// Calls back with the project files saved since the last call, once they stop changing.
// Each has its kind and the time the save was seen.
export function watchProject(project, onBatch, delay = 70) {
  const waiting = new Map();
  let timer = null;
  const watcher = watch(project, { recursive: true }, (_, name) => {
    if (!name) return;
    const path = name.replaceAll('\\', '/'), kind = classify(path);
    if (!kind) return;
    waiting.set(path, { kind, seen: Date.now() });
    clearTimeout(timer);
    timer = setTimeout(() => {
      const batch = new Map(waiting);
      waiting.clear();
      onBatch(batch);
    }, delay);
  });
  return () => {
    clearTimeout(timer);
    watcher.close();
  };
}

const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.mjs': 'text/javascript; charset=utf-8',
  '.wasm': 'application/wasm', '.json': 'application/json', '.css': 'text/css; charset=utf-8', '.png': 'image/png', '.svg': 'image/svg+xml' };

// Serves the web player for ./dev --web and tells the open page about saved files.
//   send(data)              to every open page
//   onShown(text)           a page reports the frame with a change is on screen
//   hello()                 what a page that opens now has to catch up on, or null
//   onPage()                a page started the game and listens
export function devServer({ player, folder, port, onShown, hello, onPage }) {
  const pages = new Set();
  const client = readFileSync(join(import.meta.dirname, 'live-client.js'));
  const server = createServer((request, response) => {
    const url = new URL(request.url, 'http://localhost');
    const path = decodeURIComponent(url.pathname);
    const head = { 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff' };
    if (path === '/__dev/events') {
      response.writeHead(200, { ...head, 'Content-Type': 'text/event-stream', Connection: 'keep-alive' });
      response.write(': connected\n\n');
      const missed = hello?.();
      if (missed) response.write(`data: ${JSON.stringify(missed)}\n\n`);
      pages.add(response);
      onPage?.();
      request.on('close', () => pages.delete(response));
      return;
    }
    if (path === '/__dev/shown' && request.method === 'POST') {
      let body = '';
      request.on('data', (part) => { body += part; }).on('end', () => {
        onShown?.(body.slice(0, 2000));
        response.writeHead(204, head).end();
      });
      return;
    }
    if (path === '/__dev/live.js') return void response.writeHead(200, { ...head, 'Content-Type': TYPES['.js'] }).end(client);
    // Files a build changed, read from the build folder. Nothing outside it is served.
    const inBuild = path.startsWith('/__dev/file/');
    const root = inBuild ? folder : player, name = inBuild ? path.slice('/__dev/file/'.length) : path.slice(1) || 'index.html';
    const file = join(root, name);
    if (name.includes('..') || relative(root, file).startsWith('..') || !statSync(file, { throwIfNoEntry: false })?.isFile())
      return void response.writeHead(404, head).end('Not found');
    if (file.endsWith('.pages')) return void sendPart(file, request, response, head);
    let bytes = readFileSync(file);
    // Only this server adds the script. A packaged game has no trace of it.
    if (!inBuild && name === 'index.html')
      bytes = Buffer.from(bytes.toString('utf8').replace('</body>', '  <script type="module" src="./__dev/live.js"></script>\n</body>'));
    response.writeHead(200, { ...head, 'Content-Type': TYPES[extname(file)] ?? 'application/octet-stream' }).end(bytes);
  });
  return new Promise((done, fail) => {
    server.once('error', fail).listen(port, '127.0.0.1', () => done({
      server,
      pages: () => pages.size,
      send: (data) => { for (const page of pages) page.write(`data: ${JSON.stringify(data)}\n\n`); },
      close: () => new Promise((closed) => {
        for (const page of pages) page.end();
        server.closeAllConnections?.();
        server.close(closed);
      }),
    }));
  });
}

const seconds = (ms) => (ms / 1000).toFixed(ms < 9950 ? 1 : 0) + ' s';

// Build, start the player and follow the project until the player closes or Ctrl+C.
//   make(targets)   builds and resolves to { ok, output }. No targets builds everything
//   targets         what a running game can take: content and the surface shaders
//   follow, signal  for tests: another source of saved files, and a way to stop without Ctrl+C
export async function develop({ project, folder, player, web, port, extra, make, targets, log = console.log, follow = watchProject, signal, onReady, quietChild = false }) {
  const live = join(folder, 'live'), commands = join(live, 'commands.txt'), state = join(live, 'state.txt');
  rmSync(live, { recursive: true, force: true });
  mkdirSync(live, { recursive: true });
  let serial = 0, child = null, closed = null, waiter = null, stopping = false, restarting = false;
  let end;
  const ended = new Promise((done) => { end = done; });
  const shown = (text) => {
    const [number, outcome, ...rest] = String(text).trim().split(' ');
    if (waiter && Number(number) === waiter.serial) waiter.done({ ok: outcome === 'ok', reason: rest.join(' ') });
  };
  // The page downloads the game as it was last linked. Files changed since then are sent again
  // to a page that opens or reloads, so it never shows older content than the tab beside it.
  // A file removed since then is not sent. The list and the scene that changed with it no
  // longer name it, and one file the page cannot fetch would cost it all the others.
  const sinceLink = new Map();
  const hello = () => {
    const files = [...sinceLink].filter(([, from]) => existsSync(join(folder, from))).map(([to, from]) => ({ from, to }));
    return files.length ? { serial, commands: message(serial, ['reload all']), files } : null;
  };
  let opened = null; // Called when the next page has started its game.
  const site = web ? await devServer({ player, folder, port, onShown: shown, hello, onPage: () => opened?.() }) : null;

  // Windows: the game reads the file. Browser: the page fetches changed files and writes the same commands.
  const send = (lines, files = []) => {
    ++serial;
    if (site) site.send({ serial, commands: message(serial, lines), files });
    else {
      writeFileSync(commands + '.part', message(serial, lines));
      renameSync(commands + '.part', commands);
    }
    return serial;
  };
  const answer = (number, limit = 15000) => new Promise((done) => {
    const finish = (result) => {
      clearInterval(poll);
      clearTimeout(timeout);
      waiter = null;
      done(result);
    };
    waiter = { serial: number, done: finish };
    const poll = site ? null : setInterval(() => {
      try {
        shown(readFileSync(commands + '.shown', 'utf8'));
      } catch { /* Not written yet. */ }
    }, 15);
    const timeout = setTimeout(() => finish(null), limit);
  });
  // Named once, while the first build is in place. A rebuild moves the running program aside.
  const exe = builtProgram(player), previous = exe.replace(/\.exe$/, '.previous.exe');
  const start = (more = []) => {
    if (web) return;
    // A new game has handled no message yet and would run the last commands of the previous one again.
    rmSync(commands, { force: true });
    rmSync(commands + '.shown', { force: true });
    const mine = child = spawn(exe, [...extra, '--live', commands, ...more], { cwd: project, stdio: quietChild ? ['ignore', 'ignore', 'inherit'] : 'inherit' });
    closed = new Promise((done) => mine.once('exit', (code) => done(code ?? 0)).once('error', () => done(1)));
    closed.then((code) => {
      if (child === mine) child = null;
      if (!restarting) end(code); // The player closed the window. A restart by this session continues.
    });
  };

  const names = (batch) => [...batch.keys()].join(', ');
  // The moment the newest file was saved. A copied file keeps the time of its original, so
  // the time on the file counts only when it is just before the save was seen.
  const since = (batch) => Math.max(...[...batch].map(([path, { seen }]) => {
    const written = statSync(join(project, path), { throwIfNoEntry: false })?.mtimeMs;
    return written <= seen && seen - written < 2000 ? written : seen;
  }));
  const report = async (number, batch, saved) => {
    if (site && !site.pages()) return log(`Built ${names(batch)}. Open the page to see it.`);
    const result = await answer(number);
    if (!result) log(`${names(batch)} was sent, and the game did not answer.`);
    else if (result.ok) log(`Updated ${names(batch)}. On screen ${seconds(Date.now() - saved)} after the save.`);
    else log(`${names(batch)} could not be used. ${result.reason}\nThe game keeps what it had.`);
  };

  const built = join(folder, 'game-materials'), installed = join(player, 'content');
  let have = [snapshot(built), snapshot(installed)];
  const actions = join(folder, 'live-actions.txt');
  const listener = join(project, 'host/live.hpp'), hears = existsSync(listener) && readFileSync(listener, 'utf8').includes('Saved::sounds');
  const imports = new Map();

  async function content(batch) {
    const saved = since(batch);
    const heard = [...batch.keys()].filter(isSound), others = [...batch.keys()].filter((path) => !isSound(path));
    for (const path of heard) {
      const from = join(project, path), to = join(installed, path);
      if (existsSync(from)) mkdirSync(dirname(to), { recursive: true }), copyFileSync(from, to);
      else rmSync(to, { force: true });
    }
    // Adding or removing a GLB changes CMake's glob. Reconfiguring the browser toolchain
    // alone can take over a second. Keep shader edits and older templates on the build path.
    const modelsOnly = others.every((path) => path === 'game.json' || path.startsWith('models/') || path.startsWith('levels/'));
    const result = !others.length ? { ok: true } : modelsOnly && existsSync(actions)
      ? await refreshModels(project, join(live, 'imports'), join(installed, 'models'), readFileSync(actions, 'utf8'), imports, log, batch)
      : await make(targets);
    if (!result.ok) {
      const why = problemFrom(result.output, project);
      log(`\n${why}\nThe game keeps what it had.`);
      send([`problem ${why}`]);
      return;
    }
    const after = [snapshot(built, have[0]), snapshot(installed, have[1])];
    const shaders = changedFiles(have[0], after[0]), files = changedFiles(have[1], after[1]);
    // A new page must never fetch deleted models or shaders from an earlier save.
    for (const name of removedFiles(have[0], after[0])) sinceLink.delete('/shaders/' + basename(name));
    for (const name of removedFiles(have[1], after[1])) sinceLink.delete('/content/' + name);
    have = after;
    // The Windows player reads its shaders from a folder beside it.
    if (!web) for (const name of shaders) copyFileSync(join(built, name), join(player, 'shaders', basename(name)));
    const seen = files.filter((name) => !isSound(name));
    const look = !shaders.length && seen.every((name) => name === 'models/scene.txt');
    // A page reads .pages files from this server when it needs them.
    const fetched = [...shaders.map((name) => ({ from: 'game-materials/' + name, to: '/shaders/' + basename(name) })),
      ...files.filter((name) => !name.endsWith('.pages')).map((name) => ({ from: 'player/content/' + name, to: '/content/' + name }))];
    for (const file of fetched) sinceLink.set(file.to, file.from);
    // A game made before "models" existed takes it as "all".
    const commands = heard.length ? ['reload sounds'] : [];
    if (others.length) commands.push(`reload ${look ? 'look' : shaders.length ? 'all' : 'models'}`);
    await report(send(commands, fetched), batch, saved);
  }

  let moved = false; // The running program was renamed to make room for a new one.
  async function code(batch) {
    const saved = since(batch);
    log(`\nBuilding after ${names(batch)}`);
    // Windows cannot replace a program that is running, and can rename it.
    if (child && !moved) {
      rmSync(previous, { force: true });
      renameSync(exe, previous);
      moved = true;
    }
    imports.clear();
    const result = await make([]);
    if (!result.ok) {
      if (moved && !existsSync(exe)) {
        renameSync(previous, exe);
        moved = false;
      }
      const why = problemFrom(result.output, project);
      log(`The game keeps running as it was.`);
      send([`problem ${why}`]);
      return;
    }
    if (web) {
      sinceLink.clear();
      if (!site.pages()) return log('Built. Open the page to see it.');
      // The page saves its game, loads again and reports once the new game runs.
      let timer;
      const back = new Promise((done) => {
        opened = () => done(true);
        timer = setTimeout(() => done(false), 60000);
      });
      site.send({ restart: true, serial: ++serial });
      const returned = await back;
      clearTimeout(timer);
      opened = null;
      return log(returned ? `Restarted. Playing again ${seconds(Date.now() - saved)} after the save.` : 'Built. The page did not reconnect. Reload it.');
    }
    const running = child, gone = closed;
    restarting = true;
    try {
      if (running) {
        rmSync(state, { force: true });
        send([`quit ${state}`]);
        // Allow the game a moment to save before it is terminated.
        if (!(await Promise.race([gone.then(() => true), new Promise((done) => setTimeout(() => done(false), 5000))]))) running.kill();
        await gone;
      }
      rmSync(previous, { force: true });
      moved = false;
      start(existsSync(state) ? ['--resume', state] : []);
    } finally {
      restarting = false;
    }
    // The first frame of the new game confirms the restart.
    const first = await answer(send(['clear']));
    log(first ? `Restarted. Playing again ${seconds(Date.now() - saved)} after the save.` : 'Built. The game did not start. Read the messages above.');
  }

  // One build at a time. Saves that arrive meanwhile are handled in the next round.
  let queued = new Map(), busy = false;
  const work = async () => {
    if (busy) return;
    busy = true;
    try {
      while (queued.size && !stopping) {
        const batch = queued;
        queued = new Map();
        // A game made before sounds could be replaced is started again.
        const again = !hears && [...batch.keys()].some(isSound);
        await (again || [...batch.values()].some((file) => file.kind === 'code') ? code(batch) : content(batch)).catch((error) => log(`Could not follow the change. ${error.message}`));
      }
    } finally {
      busy = false;
    }
  };
  const unwatch = follow(project, (batch) => {
    for (const [path, file] of batch) queued.set(path, file);
    void work();
  });

  start();
  onReady?.(web
    ? { target: 'web', url: `http://127.0.0.1:${site.server.address().port}/`, port: site.server.address().port, player }
    : { target: 'windows', window: 'open', program: exe, childPid: child?.pid ?? null });
  log(web ? `\nOpen http://127.0.0.1:${site.server.address().port}/ in desktop Chrome or Edge.` : '');
  log('Saving a model, a shader, a sound or game.json updates the running game. Saving C++ restarts it at the same place. Press Ctrl+C to stop.');
  const interrupt = () => end(0);
  process.once('SIGINT', interrupt);
  process.once('SIGTERM', interrupt);
  if (process.platform === 'win32') process.once('SIGBREAK', interrupt);
  signal?.addEventListener('abort', interrupt, { once: true });
  const exit = await ended;
  process.off('SIGINT', interrupt);
  process.off('SIGTERM', interrupt);
  if (process.platform === 'win32') process.off('SIGBREAK', interrupt);
  stopping = true;
  unwatch();
  if (child) {
    if (process.platform === 'win32' && child.pid) {
      spawn('taskkill', ['/pid', String(child.pid), '/t', '/f'], { stdio: 'ignore', windowsHide: true });
    } else {
      child.kill();
    }
  }
  await site?.close();
  return exit;
}
