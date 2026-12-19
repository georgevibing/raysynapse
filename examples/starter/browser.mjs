// SPDX-License-Identifier: MIT
// Headless Chromium WebGPU runner for ./dev check --web, ./dev shot --web and ./dev doctor.
// Browser rendering stays WebGPU-only; an unavailable WebGPU path returns RS-RUN-WEBGPU-UNAVAILABLE.
import { existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { dirname, extname, join, resolve, sep } from 'node:path';
import { makeProblem } from './errors.mjs';

const TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
  '.json': 'application/json',
  '.css': 'text/css; charset=utf-8',
  '.png': 'image/png',
};

function startStaticServer(playerDir) {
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
    if (!(file + sep).startsWith(root + sep) && file !== root || !existsSync(file) || !statSync(file).isFile()) {
      res.writeHead(404).end('Not found');
      return;
    }
    const data = readFileSync(file);
    res.writeHead(200, {
      'Content-Type': TYPES[extname(file)] ?? 'application/octet-stream',
      'Content-Length': data.length,
      'Cache-Control': 'no-store',
    });
    res.end(req.method === 'HEAD' ? undefined : data);
  });
  return new Promise((done, fail) => {
    server.once('error', fail).listen(0, '127.0.0.1', () => done({
      port: server.address().port,
      close: () => new Promise((closed) => server.close(closed)),
    }));
  });
}

// Find Playwright (playwright / playwright-core / @playwright/test) and its Chromium executable.
export function findBrowser(project, root, env = process.env) {
  const candidates = [];
  if (env.PLAYWRIGHT_PATH) candidates.push({ from: project, id: env.PLAYWRIGHT_PATH });
  if (env.STARTER_PLAYWRIGHT) candidates.push({ from: project, id: env.STARTER_PLAYWRIGHT });
  for (const base of [project, root].filter(Boolean)) {
    for (const pkg of ['playwright', 'playwright-core', '@playwright/test'])
      candidates.push({ from: base, id: pkg });
    for (const sub of ['out/playwright/node_modules/playwright', 'out/playwright/node_modules/playwright-core']) {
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
      fix: 'Install playwright-core and Chromium (npm install --no-save playwright-core && npx playwright-core install chromium) or set PLAYWRIGHT_PATH.',
    };
  }
  let executable = null;
  try {
    executable = mod.chromium.executablePath();
  } catch {
    executable = null;
  }
  if (!executable || !existsSync(executable)) {
    return {
      ok: false,
      module: mod,
      modulePath: resolvedPath,
      executable: null,
      found: `Playwright at ${resolvedPath}, but Chromium binary is missing`,
      fix: 'Run npx playwright-core install chromium (or npx playwright install chromium).',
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

function launchArgs(disableWebgpu, env = process.env) {
  const extra = (env.RAYSYNAPSE_BROWSER_ARGS ?? '').split(/\s+/).filter(Boolean);
  if (disableWebgpu) {
    return ['--disable-blink-features=WebGPU', '--disable-gpu', ...extra];
  }
  return [
    '--enable-unsafe-webgpu',
    '--force-high-performance-gpu',
    ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : []),
    ...extra,
  ];
}

function classifyWebFailure(state, consoleErrors, pageErrors) {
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
  const stage = (state?.frames ?? 0) > 0 ? 'run' : 'start';
  const errorText = String(state?.error ?? '');
  if (/Graphics error\.|device was lost|uncaptured/i.test(errorText)) {
    problems.push(makeProblem('RS-RUN-WEBGPU-ERROR', { stage, message: errorText }));
  } else if (errorText) {
    problems.push(makeProblem('RS-RUN-EXCEPTION', { stage, message: errorText }));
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

export async function runWebSmoke({
  player,
  frames = 60,
  width = 1280,
  height = 720,
  quality = 'high',
  outPng,
  outState,
  timeoutMs = 60000,
  disableWebgpu = false,
  browserInfo,
  env = process.env,
}) {
  const server = await startStaticServer(player);
  let browser = null;
  try {
    browser = await browserInfo.module.chromium.launch({
      channel: 'chromium',
      headless: true,
      args: launchArgs(disableWebgpu, env),
    });
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
    const consoleErrors = [], pageErrors = [];
    page.on('console', (msg) => {
      if (msg.type() === 'error') consoleErrors.push(msg.text());
    });
    page.on('pageerror', (error) => pageErrors.push(error.message));
    await page.goto(`http://127.0.0.1:${server.port}/?smoke=${frames}&quality=${encodeURIComponent(quality)}`, {
      timeout: timeoutMs,
    });
    try {
      await page.waitForFunction(() => ['done', 'failed'].includes(window.game?.state), null, { timeout: timeoutMs });
    } catch {
      return {
        ok: false,
        stage: 'run',
        frames: await page.evaluate(() => window.game?.frames ?? 0).catch(() => 0),
        medianMs: 0,
        worstMs: 0,
        adapter: '',
        screenshot: null,
        state: null,
        problems: [makeProblem('RS-RUN-TIMEOUT', { stage: 'run', message: `Browser player timed out after ${timeoutMs} ms.` })],
      };
    }
    const info = await page.evaluate(() => ({
      state: window.game?.state,
      frames: window.game?.frames ?? 0,
      error: window.game?.error ?? '',
      support: window.game?.support ?? null,
      adapter: window.game?.adapter ?? null,
      timing: window.game?.timing ?? null,
    }));
    const adapterName = [info.adapter?.vendor, info.adapter?.architecture, info.adapter?.description].filter(Boolean).join(' ');
    if (info.state !== 'done' || pageErrors.length || consoleErrors.some((e) => /uncaptured|validation|Graphics error/i.test(e))) {
      const { stage, problems } = classifyWebFailure(info, consoleErrors, pageErrors);
      return {
        ok: false,
        stage,
        frames: info.frames,
        medianMs: info.timing?.medianMs ?? 0,
        worstMs: info.timing?.worstMs ?? 0,
        adapter: adapterName,
        screenshot: null,
        state: null,
        problems,
      };
    }
    let pngPath = null, statePath = null;
    if (outPng) {
      pngPath = resolve(outPng);
      mkdirSync(dirname(pngPath), { recursive: true });
      writeFileSync(pngPath, await page.locator('#view').screenshot());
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
      screenshot: pngPath,
      state: statePath,
      problems: [],
    };
  } finally {
    await browser?.close().catch(() => {});
    await server.close().catch(() => {});
  }
}

export async function runWebScript({
  player,
  compiled,
  outDir,
  timeoutMs = 120000,
  disableWebgpu = false,
  browserInfo,
  env = process.env,
}) {
  const dir = resolve(outDir);
  mkdirSync(dir, { recursive: true });
  const server = await startStaticServer(player);
  let browser = null;
  try {
    browser = await browserInfo.module.chromium.launch({
      channel: 'chromium',
      headless: true,
      args: launchArgs(disableWebgpu, env),
    });
    const page = await browser.newPage({ viewport: { width: compiled.width, height: compiled.height }, deviceScaleFactor: 1 });
    const consoleErrors = [], pageErrors = [];
    page.on('console', (msg) => {
      if (msg.type() === 'error') consoleErrors.push(msg.text());
    });
    page.on('pageerror', (error) => pageErrors.push(error.message));
    await page.goto(`http://127.0.0.1:${server.port}/?script=1&quality=${encodeURIComponent(compiled.quality)}`, {
      timeout: timeoutMs,
    });
    try {
      await page.waitForFunction(() => ['script', 'failed'].includes(window.game?.state), null, { timeout: timeoutMs });
    } catch {
      return {
        ok: false, stage: 'start', frames: 0, medianMs: 0, worstMs: 0, adapter: '', shots: [],
        problems: [makeProblem('RS-RUN-TIMEOUT', { stage: 'start', message: `Browser player timed out starting after ${timeoutMs} ms.` })],
      };
    }
    const readInfo = () => page.evaluate(() => ({
      state: window.game?.state,
      frames: window.game?.frames ?? 0,
      error: window.game?.error ?? '',
      support: window.game?.support ?? null,
      adapter: window.game?.adapter ?? null,
    }));
    let info = await readInfo();
    const adapterName = [info.adapter?.vendor, info.adapter?.architecture, info.adapter?.description].filter(Boolean).join(' ');
    if (info.state !== 'script') {
      const { stage, problems } = classifyWebFailure(info, consoleErrors, pageErrors);
      return { ok: false, stage, frames: info.frames, medianMs: 0, worstMs: 0, adapter: adapterName, shots: [], problems };
    }

    const dt = 1 / compiled.fps;
    const times = [];
    const shots = [];
    const deadline = Date.now() + timeoutMs;
    for (let i = 0; i < compiled.frames.length; ++i) {
      if (Date.now() > deadline) {
        return {
          ok: false, stage: 'run', frames: i, medianMs: 0, worstMs: 0, adapter: adapterName, shots,
          problems: [makeProblem('RS-RUN-TIMEOUT', { stage: 'run', message: `Browser script timed out at frame ${i}.` })],
        };
      }
      const f = compiled.frames[i];
      const wantState = f.shots.length > 0;
      const ms = await page.evaluate(
        ([s, held, edges, lx, ly, want]) => window.game.step(s, held, edges, lx, ly, want),
        [dt, f.held, f.edges, f.look[0], f.look[1], wantState],
      );
      if (ms < 0 || pageErrors.length) {
        info = await readInfo();
        const { stage, problems } = classifyWebFailure(info, consoleErrors, pageErrors);
        return { ok: false, stage, frames: info.frames, medianMs: 0, worstMs: 0, adapter: adapterName, shots, problems };
      }
      times.push(ms);
      if (wantState) {
        const snap = await page.evaluate(() => window.game.snapshot());
        const pngBytes = await page.locator('#view').screenshot();
        for (const name of f.shots) {
          const screenshot = resolve(dir, `${name}.png`);
          const stateFile = resolve(dir, `${name}.json`);
          writeFileSync(screenshot, pngBytes);
          writeFileSync(stateFile, JSON.stringify(snap, null, 2) + '\n');
          shots.push({ name, frame: i + 1, screenshot, state: stateFile });
        }
      }
    }
    info = await readInfo();
    if (info.state === 'failed' || pageErrors.length || consoleErrors.some((e) => /uncaptured|validation|Graphics error/i.test(e))) {
      const { stage, problems } = classifyWebFailure(info, consoleErrors, pageErrors);
      return { ok: false, stage, frames: info.frames, medianMs: 0, worstMs: 0, adapter: adapterName, shots, problems };
    }
    const sorted = times.slice().sort((a, b) => a - b);
    return {
      ok: true,
      stage: null,
      frames: compiled.frames.length,
      medianMs: sorted.length ? Math.round(sorted[sorted.length >> 1] * 1000) / 1000 : 0,
      worstMs: sorted.length ? Math.round(sorted[sorted.length - 1] * 1000) / 1000 : 0,
      adapter: adapterName,
      shots,
      problems: [],
    };
  } finally {
    await browser?.close().catch(() => {});
    await server.close().catch(() => {});
  }
}
