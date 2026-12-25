// SPDX-License-Identifier: MIT
// Headless Chromium WebGPU runner for ./dev check --web, ./dev shot --web and ./dev doctor.
// Browser rendering is WebGPU-only; an unavailable WebGPU path returns RS-RUN-WEBGPU-UNAVAILABLE.
// Every operation runs under a strict watchdog that force-closes Chromium and the server on
// timeout or SIGINT/SIGTERM so no browser process or port is ever left behind.
import { spawnSync } from 'node:child_process';
import { accessSync, constants as fsConstants, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { homedir } from 'node:os';
import { dirname, extname, join, resolve, sep } from 'node:path';
import { makeProblem, playwrightInstallFix } from './errors.mjs';
import { prepareFilms } from './script.mjs';

const TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
  '.json': 'application/json',
  '.css': 'text/css; charset=utf-8',
  '.png': 'image/png',
};

const activeCleanups = new Set();
export function registerCleanup(fn) {
  activeCleanups.add(fn);
  return () => activeCleanups.delete(fn);
}
export async function runAllCleanups() {
  const fns = [...activeCleanups];
  activeCleanups.clear();
  await Promise.allSettled(fns.map((fn) => fn()));
}

export function killProcessTree(pid) {
  if (!pid || !Number.isInteger(pid)) return;
  try {
    if (process.platform === 'win32') {
      spawnSync('taskkill', ['/pid', String(pid), '/t', '/f'], { stdio: 'ignore', windowsHide: true, timeout: 5000 });
    } else {
      process.kill(pid, 'SIGKILL');
    }
  } catch {
    // Process already exited.
  }
}

async function forceClose(browser, server) {
  const pid = browser?.process?.()?.pid ?? null;
  if (browser) {
    let closed = false;
    await Promise.race([
      browser.close().then(() => { closed = true; }).catch(() => {}),
      new Promise((done) => setTimeout(done, 2000)),
    ]);
    if (!closed && pid) killProcessTree(pid);
  }
  if (server) {
    try { server.closeAllConnections?.(); } catch {}
    await Promise.race([
      server.close().catch(() => {}),
      new Promise((done) => setTimeout(done, 1000)),
    ]);
  }
}

function startStaticServer(playerDir, headers = {}) {
  const root = resolve(playerDir);
  const server = createServer((req, res) => {
    let reqPath;
    try {
      reqPath = decodeURIComponent(new URL(req.url, 'http://127.0.0.1').pathname);
    } catch {
      reqPath = '/';
    }
    const name = reqPath.replace(/^\/+/, '') || 'index.html';
    const file = resolve(root, '.' + sep + name);
    if ((!(file + sep).startsWith(root + sep) && file !== root) || !existsSync(file) || !statSync(file).isFile()) {
      res.writeHead(404).end('Not found');
      return;
    }
    const data = readFileSync(file);
    res.writeHead(200, {
      'Content-Type': TYPES[extname(file)] ?? 'application/octet-stream',
      'Content-Length': data.length,
      'Cache-Control': 'no-store',
      ...headers,
    });
    res.end(req.method === 'HEAD' ? undefined : data);
  });
  return new Promise((done, fail) => {
    server.once('error', fail).listen(0, '127.0.0.1', () => done({
      port: server.address().port,
      closeAllConnections: () => server.closeAllConnections?.(),
      close: () => new Promise((closed) => server.close(closed)),
    }));
  });
}

function detectInstalledChromium(env = process.env) {
  const base = env.PLAYWRIGHT_BROWSERS_PATH
    || (process.platform === 'win32'
      ? join(env.LOCALAPPDATA ?? join(homedir(), 'AppData/Local'), 'ms-playwright')
      : process.platform === 'darwin'
        ? join(homedir(), 'Library/Caches/ms-playwright')
        : join(env.XDG_CACHE_HOME ?? join(homedir(), '.cache'), 'ms-playwright'));
  if (!existsSync(base)) return null;
  try {
    const dirs = readdirSync(base).filter((name) => /^chromium-\d+$/.test(name)).sort();
    return dirs.at(-1) ?? null;
  } catch {
    return null;
  }
}

// Find Playwright (playwright / playwright-core / @playwright/test) and its Chromium executable.
export function findBrowser(project, root, env = process.env) {
  const installedChromium = detectInstalledChromium(env);
  const candidates = [];
  if (env.PLAYWRIGHT_PATH) candidates.push({ from: project, id: env.PLAYWRIGHT_PATH });
  if (env.STARTER_PLAYWRIGHT) candidates.push({ from: project, id: env.STARTER_PLAYWRIGHT });
  for (const base of [project, root].filter(Boolean)) {
    for (const pkg of ['playwright', 'playwright-core', '@playwright/test'])
      candidates.push({ from: base, id: pkg });
    for (const sub of [
      'out/tools/playwright/node_modules/playwright',
      'out/tools/playwright/node_modules/playwright-core',
      'out/playwright/node_modules/playwright',
      'out/playwright/node_modules/playwright-core',
    ]) {
      const full = join(base, sub);
      if (existsSync(full)) candidates.push({ from: base, id: full });
    }
  }
  let mod = null, resolvedPath = null;
  for (const { from, id } of candidates) {
    try {
      const req = createRequire(join(resolve(from), 'package.json'));
      const path = req.resolve(id);
      const loaded = req(path);
      if (loaded?.chromium) {
        mod = loaded;
        resolvedPath = path;
        break;
      }
    } catch {
      // Try next candidate.
    }
  }
  if (!mod) {
    return {
      ok: false,
      module: null,
      modulePath: null,
      executable: null,
      found: null,
      fix: playwrightInstallFix(installedChromium),
    };
  }
  let executable = env.RAYSYNAPSE_CHROMIUM_EXECUTABLE || env.PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH || null;
  if (!executable) {
    try {
      executable = mod.chromium.executablePath();
    } catch {
      executable = null;
    }
  }
  if (!executable || !existsSync(executable)) {
    return {
      ok: false,
      module: mod,
      modulePath: resolvedPath,
      executable: null,
      found: `Playwright at ${resolvedPath}, but its expected Chromium binary is missing`,
      fix: playwrightInstallFix(installedChromium),
    };
  }
  return {
    ok: true,
    module: mod,
    modulePath: resolvedPath,
    executable,
    found: `${executable} (via ${resolvedPath})`,
    fix: null,
  };
}

// Check whether this Linux host has a readable/writable /dev/dri/renderD* hardware GPU node.
export function hasLinuxHardwareGpu(platform = process.platform, driDir = '/dev/dri') {
  if (platform !== 'linux') return true;
  if (!existsSync(driDir)) return false;
  try {
    const nodes = readdirSync(driDir).filter((name) => /^renderD\d+$/.test(name));
    return nodes.some((name) => {
      try {
        accessSync(join(driDir, name), fsConstants.R_OK | fsConstants.W_OK);
        return true;
      } catch {
        return false;
      }
    });
  } catch {
    return false;
  }
}

export function detectSoftwareAdapter(info) {
  if (!info) return false;
  if (info.support?.slow === true) return true;
  if (info.adapter?.isFallbackAdapter === true) return true;
  const text = [info.adapter?.vendor, info.adapter?.architecture, info.adapter?.description]
    .filter(Boolean)
    .join(' ');
  return /swiftshader|llvmpipe|software|microsoft basic render|\bwarp\b/i.test(text);
}

export function launchArgs(disableWebgpu, env = process.env, locale = 'en-US', { platform = process.platform, softwareGpu } = {}) {
  const extra = (env.RAYSYNAPSE_BROWSER_ARGS ?? '').split(/\s+/).filter(Boolean);
  const langArg = locale ? [`--lang=${locale}`] : [];
  if (disableWebgpu) {
    return ['--disable-blink-features=WebGPU', '--disable-gpu', ...langArg, ...extra];
  }
  const useSoftware = softwareGpu ?? (env.RAYSYNAPSE_SOFTWARE_GPU === '1' || (platform === 'linux' && !hasLinuxHardwareGpu(platform)));
  if (useSoftware && platform === 'linux') {
    // Software WebGPU via Dawn Vulkan SwiftShader (WebGPU-only, never WebGL).
    return [
      '--enable-unsafe-webgpu',
      '--enable-features=Vulkan',
      '--use-vulkan=swiftshader',
      '--enable-unsafe-swiftshader',
      '--ignore-gpu-blocklist',
      '--disable-gpu-sandbox',
      ...langArg,
      ...extra,
    ];
  }
  return [
    '--enable-unsafe-webgpu',
    '--force-high-performance-gpu',
    ...(platform === 'win32' ? ['--use-angle=d3d11'] : []),
    ...langArg,
    ...extra,
  ];
}

export function classifyWebFailure(state, consoleErrors, pageErrors, { softwareAdapter = false } = {}) {
  const problems = [];
  if (state?.support && state.support.ok === false) {
    const fix = Array.isArray(state.support.steps) && state.support.steps.length
      ? state.support.steps.join(' ')
      : undefined;
    problems.push(makeProblem('RS-RUN-WEBGPU-UNAVAILABLE', {
      stage: 'start',
      message: state.error || state.support.title || 'WebGPU is unavailable in this browser.',
      fix,
    }));
    return { stage: 'start', problems };
  }
  const stage = (state?.frames ?? 0) > 0 || /Game::(?:update|draw)/.test(state?.failurePhase ?? '') ? 'run' : 'start';
  const errorText = String(state?.error ?? '');
  const phase = state?.failurePhase || (stage === 'run' ? 'Game::update' : 'createGame');
  const lost = state?.deviceLost;
  const isSoftwareDeviceLoss = softwareAdapter && (
    Boolean(lost) ||
    /device was lost|Device was destroyed|Instance reference no longer exists/i.test(errorText) ||
    consoleErrors.some((e) => /device was lost|Device was destroyed|Instance reference no longer exists/i.test(e))
  );
  if (isSoftwareDeviceLoss) {
    const reason = lost?.reason || 'unknown';
    const detail = lost?.message || errorText || consoleErrors.find((e) => /device|lost|destroyed/i.test(e)) || '';
    const frameNote = Number.isInteger(state?.frames) ? ` at frame ${state.frames}` : '';
    problems.push(makeProblem('RS-RUN-SOFTWARE-ADAPTER', {
      stage,
      message: `Software WebGPU adapter lost the graphics device${frameNote} (device.lost reason: ${reason}${detail ? `; message: ${detail}` : ''}).`,
    }));
    return { stage, problems };
  }
  if (/Graphics error\.|device was lost|uncaptured/i.test(errorText)) {
    problems.push(makeProblem('RS-RUN-WEBGPU-ERROR', { stage, message: errorText }));
  } else if (errorText) {
    const frameNote = Number.isInteger(state?.frames) ? ` at frame ${state.frames}` : '';
    problems.push(makeProblem('RS-RUN-EXCEPTION', {
      stage,
      message: `Exception in ${phase}${frameNote} (source file/line unavailable in browser WASM build): ${errorText}`,
    }));
  }
  for (const err of pageErrors) {
    problems.push(makeProblem('RS-RUN-EXCEPTION', { stage, message: err }));
  }
  for (const err of consoleErrors) {
    if (errorText && err.includes(errorText)) continue;
    const code = /webgpu|uncaptured|validation|device lost|gpu/i.test(err) ? 'RS-RUN-WEBGPU-ERROR' : 'RS-RUN-EXCEPTION';
    problems.push(makeProblem(code, { stage, message: err }));
  }
  if (!problems.length) {
    problems.push(makeProblem('RS-RUN-START', { stage, message: 'Browser player stopped without completing.' }));
  }
  return { stage, problems };
}

class WatchdogTimeout extends Error {
  constructor(ms) {
    super(`Browser timed out after ${ms} ms`);
    this.isTimeout = true;
  }
}

// Run a browser workflow under one hard deadline. When the deadline fires, Chromium and
// the HTTP server are closed/killed immediately so blocked page.evaluate() calls reject
// instead of hanging forever.
async function runWithWatchdog(timeoutMs, fn) {
  const deadline = Date.now() + timeoutMs;
  const ctx = { browser: null, server: null, timedOut: false, remaining: () => Math.max(1, deadline - Date.now()) };
  let timer = null;
  let rejectTimeout;
  const timeoutPromise = new Promise((_, reject) => {
    rejectTimeout = reject;
    timer = setTimeout(() => {
      ctx.timedOut = true;
      void forceClose(ctx.browser, ctx.server);
      reject(new WatchdogTimeout(timeoutMs));
    }, timeoutMs);
  });
  const unregister = registerCleanup(() => forceClose(ctx.browser, ctx.server));
  const work = Promise.resolve().then(() => fn(ctx));
  work.catch(() => {}); // Prevent unhandled rejection when watchdog closes browser mid-evaluate.
  try {
    return await Promise.race([work, timeoutPromise]);
  } finally {
    clearTimeout(timer);
    unregister();
    await forceClose(ctx.browser, ctx.server);
    void rejectTimeout;
  }
}

export async function runWebSmoke({
  player,
  frames = 60,
  width = 1280,
  height = 720,
  quality = 'high',
  locale = 'en-US',
  outPng,
  outState,
  timeoutMs = 60000,
  limitSeconds = undefined,
  disableWebgpu = false,
  browserInfo,
  env = process.env,
}) {
  let lastFrame = 0;
  let stage = 'start';
  const logLines = [];
  if (outPng) rmSync(resolve(outPng), { force: true });
  if (outState) rmSync(resolve(outState), { force: true });
  try {
    return await runWithWatchdog(timeoutMs, async (ctx) => {
      const server = await startStaticServer(player);
      if (ctx.timedOut) { await forceClose(null, server); throw new WatchdogTimeout(timeoutMs); }
      ctx.server = server;
      const launchOpts = {
        headless: true,
        args: launchArgs(disableWebgpu, env, locale),
        ...(env.RAYSYNAPSE_CHROMIUM_EXECUTABLE || env.PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH
          ? { executablePath: browserInfo.executable }
          : { channel: 'chromium' }),
      };
      const browser = await browserInfo.module.chromium.launch(launchOpts);
      if (ctx.timedOut) { await forceClose(browser, ctx.server); throw new WatchdogTimeout(timeoutMs); }
      ctx.browser = browser;
      const context = browser.newContext
        ? await browser.newContext({ viewport: { width, height }, deviceScaleFactor: 1, locale })
        : null;
      const page = context
        ? await context.newPage()
        : await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
      const consoleErrors = [], pageErrors = [];
      page.on('console', (msg) => {
        logLines.push(`[console:${msg.type()}] ${msg.text()}`);
        if (msg.type() === 'error') consoleErrors.push(msg.text());
      });
      page.on('pageerror', (error) => {
        logLines.push(`[pageerror] ${error.message}`);
        pageErrors.push(error.message);
      });
      await page.exposeFunction('__rsProgress', (n) => {
        if (typeof n === 'number' && n > lastFrame) {
          lastFrame = n;
          stage = 'run';
        }
      });
      await page.goto(`http://127.0.0.1:${ctx.server.port}/?smoke=${frames}&quality=${encodeURIComponent(quality)}&locale=${encodeURIComponent(locale)}`, {
        timeout: ctx.remaining(),
      });
      stage = 'run';
      await page.waitForFunction(() => ['done', 'failed'].includes(window.game?.state), null, { timeout: ctx.remaining() });
      const info = await page.evaluate(() => ({
        state: window.game?.state,
        frames: window.game?.frames ?? 0,
        error: window.game?.error ?? '',
        failurePhase: window.game?.failurePhase ?? '',
        deviceLost: window.game?.deviceLost ?? null,
        support: window.game?.support ?? null,
        adapter: window.game?.adapter ?? null,
        timing: window.game?.timing ?? null,
      }));
      lastFrame = Math.max(lastFrame, info.frames ?? 0);
      const adapterName = [info.adapter?.vendor, info.adapter?.architecture, info.adapter?.description].filter(Boolean).join(' ');
      const softwareAdapter = detectSoftwareAdapter(info);
      if (info.state !== 'done' || pageErrors.length || consoleErrors.some((e) => /uncaptured|validation|Graphics error/i.test(e))) {
        const failed = classifyWebFailure(info, consoleErrors, pageErrors, { softwareAdapter });
        return {
          ok: false,
          stage: failed.stage,
          frames: lastFrame,
          medianMs: info.timing?.medianMs ?? 0,
          worstMs: info.timing?.worstMs ?? 0,
          adapter: adapterName,
          softwareAdapter,
          screenshot: null,
          state: null,
          rawLog: logLines.join('\n'),
          problems: failed.problems,
        };
      }
      let pngPath = null, statePath = null;
      if (outPng) {
        pngPath = resolve(outPng);
        mkdirSync(dirname(pngPath), { recursive: true });
        writeFileSync(pngPath, await page.locator('#view').screenshot({ timeout: ctx.remaining() }));
      }
      if (outState) {
        statePath = resolve(outState);
        mkdirSync(dirname(statePath), { recursive: true });
        const snap = await page.evaluate(() => window.game.snapshot());
        writeFileSync(statePath, JSON.stringify(snap, null, 2) + '\n');
      }
      return {
        ok: true,
        stage: null,
        frames: info.frames,
        medianMs: Math.round((info.timing?.medianMs ?? 0) * 1000) / 1000,
        worstMs: Math.round((info.timing?.worstMs ?? 0) * 1000) / 1000,
        adapter: adapterName,
        softwareAdapter,
        screenshot: pngPath,
        state: statePath,
        rawLog: logLines.join('\n'),
        problems: [],
      };
    });
  } catch (error) {
    if (error?.isTimeout || /Timeout \d+ms exceeded/i.test(error?.message ?? '')) {
      const failStage = lastFrame > 0 ? 'run' : stage;
      const limitDesc = limitSeconds !== undefined ? `the ${limitSeconds} s timeout limit` : `${timeoutMs} ms`;
      return {
        ok: false,
        stage: failStage,
        frames: lastFrame,
        medianMs: 0,
        worstMs: 0,
        adapter: '',
        screenshot: null,
        state: null,
        rawLog: logLines.join('\n'),
        problems: [makeProblem('RS-RUN-TIMEOUT', {
          stage: failStage,
          message: `Browser player timed out after ${limitDesc} at frame ${lastFrame}.`,
        })],
      };
    }
    throw error;
  }
}

export async function runWebScript({
  player,
  compiled,
  outDir,
  locale = 'en-US',
  timeoutMs = 120000,
  limitSeconds = undefined,
  disableWebgpu = false,
  browserInfo,
  env = process.env,
}) {
  const dir = resolve(outDir);
  mkdirSync(dir, { recursive: true });
  for (const name of compiled.shotNames ?? []) {
    rmSync(resolve(dir, `${name}.png`), { force: true });
    rmSync(resolve(dir, `${name}.json`), { force: true });
  }
  prepareFilms(compiled.films ?? [], dir);
  let lastFrame = 0;
  let stage = 'start';
  let adapterName = '';
  const shots = [];
  const logLines = [];
  try {
    return await runWithWatchdog(timeoutMs, async (ctx) => {
      const server = await startStaticServer(player);
      if (ctx.timedOut) { await forceClose(null, server); throw new WatchdogTimeout(timeoutMs); }
      ctx.server = server;
      const launchOpts = {
        headless: true,
        args: launchArgs(disableWebgpu, env, locale),
        ...(env.RAYSYNAPSE_CHROMIUM_EXECUTABLE || env.PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH
          ? { executablePath: browserInfo.executable }
          : { channel: 'chromium' }),
      };
      const browser = await browserInfo.module.chromium.launch(launchOpts);
      if (ctx.timedOut) { await forceClose(browser, ctx.server); throw new WatchdogTimeout(timeoutMs); }
      ctx.browser = browser;
      const context = browser.newContext
        ? await browser.newContext({ viewport: { width: compiled.width, height: compiled.height }, deviceScaleFactor: 1, locale })
        : null;
      const page = context
        ? await context.newPage()
        : await browser.newPage({ viewport: { width: compiled.width, height: compiled.height }, deviceScaleFactor: 1 });
      const consoleErrors = [], pageErrors = [];
      page.on('console', (msg) => {
        logLines.push(`[console:${msg.type()}] ${msg.text()}`);
        if (msg.type() === 'error') consoleErrors.push(msg.text());
      });
      page.on('pageerror', (error) => {
        logLines.push(`[pageerror] ${error.message}`);
        pageErrors.push(error.message);
      });
      await page.goto(`http://127.0.0.1:${ctx.server.port}/?script=1&quality=${encodeURIComponent(compiled.quality)}&locale=${encodeURIComponent(locale)}`, {
        timeout: ctx.remaining(),
      });
      stage = 'run';
      await page.waitForFunction(() => ['script', 'failed'].includes(window.game?.state), null, { timeout: ctx.remaining() });
      const readInfo = () => page.evaluate(() => ({
        state: window.game?.state,
        frames: window.game?.frames ?? 0,
        error: window.game?.error ?? '',
        failurePhase: window.game?.failurePhase ?? '',
        deviceLost: window.game?.deviceLost ?? null,
        support: window.game?.support ?? null,
        adapter: window.game?.adapter ?? null,
      }));
      let info = await readInfo();
      adapterName = [info.adapter?.vendor, info.adapter?.architecture, info.adapter?.description].filter(Boolean).join(' ');
      const softwareAdapter = detectSoftwareAdapter(info);
      if (info.state !== 'script') {
        const failed = classifyWebFailure(info, consoleErrors, pageErrors, { softwareAdapter });
        return { ok: false, stage: failed.stage, frames: info.frames, medianMs: 0, worstMs: 0, adapter: adapterName, softwareAdapter, shots: [], rawLog: logLines.join('\n'), problems: failed.problems };
      }

      stage = 'run';
      const dt = 1 / compiled.fps;
      const times = [];
      for (let i = 0; i < compiled.frames.length; ++i) {
        const f = compiled.frames[i];
        const wantState = f.shots.length > 0;
        let ms = -1;
        let evalErr = null;
        try {
          ms = await page.evaluate(
            ([s, held, edges, lx, ly, want, film]) => window.game.step(s, held, edges, lx, ly, want, film),
            [dt, f.held, f.edges, f.look[0], f.look[1], wantState, Boolean(f.picture)],
          );
        } catch (err) {
          if (ctx.timedOut || err?.isTimeout) throw err;
          evalErr = String(err?.message ?? err);
          logLines.push(`[evaluate] ${evalErr}`);
        }
        if (ms < 0 || evalErr || pageErrors.length) {
          info = await readInfo().catch(() => info);
          lastFrame = Math.max(lastFrame, info.frames ?? i);
          if (evalErr && !info.error) info = { ...info, error: evalErr };
          const failed = classifyWebFailure(info, consoleErrors, pageErrors, { softwareAdapter });
          return { ok: false, stage: failed.stage, frames: lastFrame, medianMs: 0, worstMs: 0, adapter: adapterName, softwareAdapter, shots, rawLog: logLines.join('\n'), problems: failed.problems };
        }
        lastFrame = i + 1;
        times.push(ms);
        const pngBytes = wantState || f.picture ? await page.locator('#view').screenshot({ timeout: ctx.remaining() }) : null;
        if (f.picture) writeFileSync(resolve(dir, `${f.picture}.png`), pngBytes);
        if (wantState) {
          const snap = await page.evaluate(() => window.game.snapshot());
          for (const name of f.shots) {
            const screenshot = resolve(dir, `${name}.png`);
            const stateFile = resolve(dir, `${name}.json`);
            writeFileSync(screenshot, pngBytes);
            writeFileSync(stateFile, JSON.stringify(snap, null, 2) + '\n');
            const game = snap?.game && typeof snap.game === 'object' && !Array.isArray(snap.game) ? snap.game : {};
            shots.push({ name, frame: i + 1, screenshot, state: stateFile, game });
          }
        }
      }
      info = await readInfo();
      if (info.state === 'failed' || pageErrors.length || consoleErrors.some((e) => /uncaptured|validation|Graphics error/i.test(e))) {
        const failed = classifyWebFailure(info, consoleErrors, pageErrors);
        return { ok: false, stage: failed.stage, frames: lastFrame, medianMs: 0, worstMs: 0, adapter: adapterName, shots, rawLog: logLines.join('\n'), problems: failed.problems };
      }
      const sorted = times.slice().sort((a, b) => a - b);
      return {
        ok: true,
        stage: null,
        frames: compiled.frames.length,
        medianMs: sorted.length ? Math.round(sorted[sorted.length >> 1] * 1000) / 1000 : 0,
        worstMs: sorted.length ? Math.round(sorted[sorted.length - 1] * 1000) / 1000 : 0,
        adapter: adapterName,
        softwareAdapter,
        shots,
        rawLog: logLines.join('\n'),
        problems: [],
      };
    });
  } catch (error) {
    if (error?.isTimeout || /Timeout \d+ms exceeded/i.test(error?.message ?? '')) {
      const failStage = lastFrame > 0 || stage === 'run' ? 'run' : 'start';
      const limitDesc = limitSeconds !== undefined ? `the ${limitSeconds} s timeout limit` : `${timeoutMs} ms`;
      return {
        ok: false,
        stage: failStage,
        frames: lastFrame,
        medianMs: 0,
        worstMs: 0,
        adapter: adapterName,
        shots,
        rawLog: logLines.join('\n'),
        problems: [makeProblem('RS-RUN-TIMEOUT', {
          stage: failStage,
          message: `Browser script timed out after ${limitDesc} at frame ${lastFrame}.`,
        })],
      };
    }
    throw error;
  }
}

// Plays frames once in a new browser for ./dev measure, not held back by the display, and returns what the profiler
// wrote. Developer features make the clock of the graphics card exact.
export async function runWebMeasure({ player, frames, seconds, warm, width, height, quality, locale = 'en-US', timeoutMs, limitSeconds, browserInfo, env = process.env }) {
  const logLines = [], consoleErrors = [], pageErrors = [];
  let lastFrame = 0, adapter = '';
  const stopped = (stage, problems, more = {}) => ({ ok: false, stage, frames: lastFrame, adapter, rawLog: logLines.join('\n'), problems, ...more });
  try {
    return await runWithWatchdog(timeoutMs, async (ctx) => {
      // A page on its own gets a clock of 5 microseconds. Others get steps of 100.
      ctx.server = await startStaticServer(player, { 'Cross-Origin-Opener-Policy': 'same-origin', 'Cross-Origin-Embedder-Policy': 'require-corp' });
      const executable = env.RAYSYNAPSE_CHROMIUM_EXECUTABLE || env.PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH;
      ctx.browser = await browserInfo.module.chromium.launch({
        headless: true, ...(executable ? { executablePath: browserInfo.executable } : { channel: 'chromium' }),
        args: [...launchArgs(false, env, locale), '--enable-webgpu-developer-features', '--disable-gpu-vsync', '--disable-frame-rate-limit'],
      });
      if (ctx.timedOut) throw new WatchdogTimeout(timeoutMs);
      const page = await ctx.browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1, locale });
      page.on('console', (msg) => {
        logLines.push(`[console:${msg.type()}] ${msg.text()}`);
        if (msg.type() === 'error') consoleErrors.push(msg.text());
      });
      page.on('pageerror', (error) => { logLines.push(`[pageerror] ${error.message}`); pageErrors.push(error.message); });
      await page.exposeFunction('__rsProgress', (n) => { lastFrame = n; });
      await page.goto(`http://127.0.0.1:${ctx.server.port}/?record&quality=${encodeURIComponent(quality)}&locale=${encodeURIComponent(locale)}`, { timeout: ctx.remaining() });
      await page.waitForFunction(() => ['record', 'failed'].includes(window.game?.state), null, { timeout: ctx.remaining() });
      const recording = await page.evaluate(([list, step, skip]) => window.game.measure?.(list, step, skip) ?? null, [frames, seconds, warm]);
      const info = await page.evaluate(() => {
        const { state, frames: count, error, failurePhase, deviceLost, support, adapter: card } = window.game;
        return { state, frames: count, error, failurePhase, deviceLost, support, adapter: card };
      });
      adapter = [info.adapter?.vendor, info.adapter?.architecture, info.adapter?.description].filter(Boolean).join(' ');
      lastFrame = info.frames;
      const softwareAdapter = detectSoftwareAdapter(info);
      if (info.state !== 'done' || pageErrors.length || !recording?.summary) {
        const failed = classifyWebFailure(info, consoleErrors, pageErrors, { softwareAdapter });
        return stopped(failed.stage, failed.problems, { softwareAdapter });
      }
      return { ok: true, stage: null, frames: lastFrame, adapter, softwareAdapter, recording, rawLog: logLines.join('\n'), problems: [] };
    });
  } catch (error) {
    if (!error?.isTimeout && !/Timeout \d+ms exceeded/i.test(error?.message ?? '')) throw error;
    return stopped('run', [makeProblem('RS-RUN-TIMEOUT', { stage: 'run', message: `Browser player timed out after ${limitSeconds !== undefined ? `the ${limitSeconds} s timeout limit` : `${timeoutMs} ms`} at frame ${lastFrame}.` })]);
  }
}
