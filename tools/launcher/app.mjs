// The interactive menu behind make start and ./dev. It draws, reads keys and
// runs one job at a time through the same plan and execute as ./dev.
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { connect } from 'node:net';
import { dirname } from 'node:path';
import { createInterface, emitKeypressEvents } from 'node:readline';
import { commandSpec } from '../dev.mjs';
import { library } from './library.mjs';
import { menu, navigate, preferences, selected } from './menu.mjs';
import { paint, render } from './screen.mjs';

const ADDRESS = /http:\/\/127\.0\.0\.1:\d+\/\S*/;

// Give a local page to the default browser as one argument, without a shell.
export function openBrowser(url, env = process.env, start = spawn) {
  if (!new RegExp(`^${ADDRESS.source}$`).test(url)) throw Error('Only pages served by this menu can be opened.');
  const [tool, ...args] = process.platform === 'win32'
    ? [`${env.SystemRoot ?? 'C:\\Windows'}\\System32\\rundll32.exe`, 'url.dll,FileProtocolHandler']
    : [process.platform === 'darwin' ? 'open' : 'xdg-open'];
  const child = start(tool, [...args, url], { stdio: 'ignore', windowsHide: true, detached: process.platform !== 'win32' });
  child.on('error', () => {});
  child.unref();
}

// Resolve once the local server accepts a connection.
export async function listening(url, signal) {
  const { port } = new URL(url);
  while (!signal.aborted) {
    const up = await new Promise((done) => {
      const probe = connect(Number(port), '127.0.0.1', () => { probe.destroy(); done(true); });
      probe.once('error', () => done(false));
    });
    if (up) return true;
    await new Promise((done) => setTimeout(done, 50));
  }
  return false;
}

// A host for one job. Output goes to log and the signal stops the process tree it started.
export function jobHost(host, { signal, log, serving = () => {} }) {
  const windows = host.platform === 'win32';
  const session = Object.create(host);
  let address = null;
  const line = (text) => {
    for (const part of String(text).split('\n')) {
      log(part);
      const url = ADDRESS.exec(part)?.[0];
      if (url && !address && /^(?:Open|Serving)\b/.test(part)) serving(address = url);
    }
  };
  session.color = false;
  session.out = session.err = line;
  session.serving = (url) => { if (!address) serving(address = url); };
  session.run = (spec) => new Promise((done, fail) => {
    if (signal.aborted) return done({ code: null, signal: null, interrupted: true });
    const child = spawn(spec.file, spec.args, {
      cwd: spec.cwd, env: host.env, stdio: ['ignore', 'pipe', 'pipe'], detached: !windows,
      windowsVerbatimArguments: Boolean(spec.verbatim), windowsHide: true,
    });
    const stop = () => {
      if (!child.pid || child.exitCode !== null || child.signalCode !== null) return;
      if (windows) spawnSync('taskkill.exe', ['/pid', String(child.pid), '/T', '/F'], { windowsHide: true, stdio: 'ignore' });
      else try { process.kill(-child.pid, 'SIGTERM'); } catch (error) { if (error.code !== 'ESRCH') throw error; }
    };
    signal.addEventListener('abort', stop, { once: true });
    for (const input of [child.stdout, child.stderr]) createInterface({ input }).on('line', line);
    const finish = (act, value) => {
      signal.removeEventListener('abort', stop);
      act(value);
    };
    child.once('error', (error) => finish(fail, error));
    child.once('close', (code, reason) => finish(done, { code, signal: reason, interrupted: signal.aborted }));
  });
  session.command = async (command) => (await session.run(commandSpec(command, session))).code;
  return session;
}

export async function open(host, { input = process.stdin, output = process.stdout, signal } = {}) {
  const file = host.path.join(host.root, 'out/launcher/preferences.json');
  let saved = {};
  try {
    saved = JSON.parse(readFileSync(file, 'utf8')) ?? {};
  } catch {
    // First start, or an unreadable file. Defaults apply.
  }
  const color = !('NO_COLOR' in process.env);
  let shelf = library(host);
  const state = menu(shelf.items, saved);
  if (!color) state.motion = false;
  const begun = performance.now();
  let previous, controller, tick, leave, leaving = false;
  const left = new Promise((done) => { leave = done; });

  function draw() {
    if (leaving || output.writableNeedDrain) return;
    if (state.job && !state.job.done) state.job.time = `${((performance.now() - state.job.start) / 1000).toFixed(0)} s`;
    const frame = render(state, output.columns, output.rows, (performance.now() - begun) / 1000, color);
    const change = paint(frame, previous, color);
    if (change) output.write(change);
    previous = frame;
  }
  function save() {
    try {
      mkdirSync(dirname(file), { recursive: true });
      writeFileSync(file, JSON.stringify(preferences(state), null, 2) + '\n');
    } catch {
      state.notice = 'Settings in memory only';
    }
  }
  // Look again for builds, projects and tools. Keep the selection on the same entry.
  function refresh() {
    const kept = preferences(state), current = selected(state)?.id;
    shelf = library(host);
    const fresh = menu(shelf.items, kept);
    state.items = fresh.items;
    const list = state.items.filter((item) => state.group === 2 ? item.star : item.group === state.group);
    if (state.search === null) state.index = Math.max(0, list.findIndex((item) => item.id === current));
  }
  function restore() {
    if (leaving) return;
    leaving = true;
    signal?.removeEventListener('abort', quit);
    clearInterval(tick);
    input.off('keypress', keypress);
    // Stop reading before leaving raw mode. A pending read can disturb the parent PowerShell.
    input.pause();
    input.setRawMode(false);
    output.off('resize', draw);
    output.off('drain', draw);
    output.write('\x1b[0m\x1b[?25h\x1b[?1049l');
    leave(0);
  }
  function quit() {
    controller?.abort();
    setImmediate(restore);
  }
  signal?.addEventListener('abort', quit, { once: true });
  async function launch() {
    const item = selected(state), action = item.action;
    const job = state.job = { title: item.title, lines: [], start: performance.now(), status: 'Running', windowed: action.windowed };
    state.scroll = 0;
    controller = new AbortController();
    const { signal } = controller;
    const log = (line) => {
      job.lines.push(String(line).slice(0, 2000));
      if (job.lines.length > 1000) job.lines.shift();
    };
    if (item.hint && item.group === 0) log(item.hint);
    if (action.windowed) log('Close the player to return here.');
    draw();
    const session = jobHost(host, {
      signal, log,
      serving(url) {
        job.url = url;
        job.status = 'Serving';
        log('Keep this terminal open while you use the page.');
        // The address is printed just before the server starts listening.
        void listening(url, signal).then((up) => up && openBrowser(url));
        draw();
      },
    });
    try {
      const code = await action.run(session);
      if (signal.aborted) job.status = 'Stopped';
      else if (code) throw Error(`Stopped with exit code ${code}. Read the first error above.`);
      else job.status = 'Completed';
      if (job.url || (action.windowed && !signal.aborted)) {
        state.notice = job.url ? 'Server stopped' : 'Player closed';
        state.job = null;
      }
    } catch (error) {
      if (signal.aborted) job.status = 'Stopped';
      else {
        job.status = 'Failed';
        job.failed = true;
        for (const text of [error.message, ...(error.hint ?? error.hints ?? [])]) log(text);
      }
    }
    job.done = true;
    job.url = null;
    controller = null;
    refresh();
    draw();
  }
  function keypress(_, key) {
    if (!key || leaving) return;
    if (key.ctrl && key.name === 'c') return quit();
    if (output.columns < 40 || output.rows < 12) return void (key.name === 'q' && quit());
    if (!color && key.name === 'm' && state.search === null) return;
    const job = state.job;
    if (job) {
      if (job.done && ['escape', 'q', 'return'].includes(key.name)) {
        state.job = null;
        state.scroll = 0;
      } else if (job.url && ['escape', 'q'].includes(key.name)) controller.abort();
      else if (job.url && key.name === 'o') openBrowser(job.url);
      else if (key.name === 'escape') job.stopping = !job.stopping;
      else if (job.stopping && key.name === 'y') controller.abort();
      else if (key.name === 'up' || key.name === 'down') state.scroll = Math.max(0, state.scroll + (key.name === 'up' ? 1 : -1));
    } else {
      const effect = navigate(state, key);
      if (effect === 'quit') return quit();
      if (effect === 'save') save();
      if (effect === 'refresh') {
        refresh();
        state.notice = 'Builds refreshed';
      }
      if (effect === 'run') void launch();
    }
    draw();
  }

  process.once('exit', restore);
  for (const signal of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.once(signal, quit);
  output.write('\x1b[?1049h\x1b[?25l');
  emitKeypressEvents(input, { escapeCodeTimeout: 50 });
  input.setRawMode(true);
  input.resume();
  input.on('keypress', keypress);
  output.on('resize', draw);
  output.on('drain', draw);
  state.notice = 'Looking for compilers';
  draw();
  tick = setInterval(() => {
    if ((state.job && !state.job.done) || (!state.job && !state.modal && state.motion && color)) draw();
  }, 100);
  // The menu is usable at once. Entries update when the compilers are found.
  Promise.resolve(host.prepare?.()).catch(() => {}).then(() => {
    if (leaving || state.job) return;
    refresh();
    if (state.notice === 'Looking for compilers') state.notice = '';
    draw();
  });
  return left;
}
