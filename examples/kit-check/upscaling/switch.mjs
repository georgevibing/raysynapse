// SPDX-License-Identifier: MIT
// Browser GPU check: verifies live upscaling switches on the starter player
// with cold shaders (Off->Quality at 0 s and 8 s, then Quality->Performance->Off->Temporal->Quality).
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { extname, isAbsolute, join, relative, resolve, sep } from 'node:path';
import {
  saltShaderGroup, isBlockingUpscaleCall, isUpscaleMemoryCall,
  measureGaps, checkSessionReport, ownMessages,
} from './switch-checks.mjs';
import { PREPARATION, preparationWait } from './preparation.mjs';

const root = resolve(import.meta.dirname, '../../..');
const args = process.argv.slice(2);
const options = {
  player: 'out/starter-web/player',
  absent: '',
  out: 'out/upscaling-g/switch',
  tier: 'medium',
  cold: '1',
  part: 'all',
};
for (let i = 0; i < args.length; ++i) {
  const key = args[i].replace(/^--/, '');
  if (!(key in options) || !args[i + 1]) {
    throw Error('Usage: switch.mjs [--player folder] [--absent folder] [--out folder] [--tier low|medium|high] [--cold n] [--part all|start|later|first]');
  }
  options[key] = args[++i];
}
const coldBase = Number(options.cold);
assert.ok(Number.isInteger(coldBase) && coldBase >= 0, '--cold must be a non-negative integer');
// Each part opens a page of its own. Together they are the whole check.
const switches = { all: 6, start: 1, later: 5, first: 0 }[options.part];
assert.ok(switches !== undefined, `Unknown --part ${options.part}`);
assert.ok(options.part !== 'first' || options.absent, '--part first compares with --absent');
const runs = (name) => options.part === 'all' || options.part === name;
const playerDir = resolve(root, options.player);
const absentDir = options.absent ? resolve(root, options.absent) : '';
const outDir = resolve(root, options.out);
const inside = relative(join(root, 'out'), outDir);
assert.ok(!isAbsolute(inside) && inside !== '..' && !inside.startsWith(`..${sep}`), 'output must be under out/');
for (const name of ['index.html', 'game.js', 'game.wasm', 'game.data']) {
  assert.ok(existsSync(join(playerDir, name)), `player missing ${name}`);
  if (absentDir) assert.ok(existsSync(join(absentDir, name)), `absent missing ${name}`);
}
mkdirSync(outDir, { recursive: true });

const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
const types = {
  '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript',
  '.wasm': 'application/wasm', '.json': 'application/json', '.css': 'text/css',
};
let currentSalt = coldBase;
const server = createServer((req, res) => {
  try {
    const pathname = decodeURIComponent(new URL(req.url, 'http://127.0.0.1').pathname);
    const match = pathname.match(/^\/(player|absent)\/(.*)$/);
    if (!match) { res.writeHead(404).end(); return; }
    const baseDir = match[1] === 'absent' ? absentDir : playerDir;
    const relPath = match[2] || 'index.html';
    const file = resolve(baseDir, relPath);
    const check = relative(baseDir, file);
    if (isAbsolute(check) || check === '..' || check.startsWith(`..${sep}`) || !existsSync(file)) {
      res.writeHead(404).end();
      return;
    }
    let body = readFileSync(file);
    if (match[1] === 'player' && /upscaling\/shaders\.json$/.test(pathname) && currentSalt > 0) {
      const salted = saltShaderGroup(body.toString('utf8'), currentSalt);
      console.log(`  salted ${salted.salted} of ${salted.total} upscaling programs (salt=${currentSalt})`);
      body = Buffer.from(salted.text);
    }
    res.writeHead(200, { 'content-type': types[extname(file)] || 'application/octet-stream', 'cache-control': 'no-store' });
    res.end(body);
  } catch { res.writeHead(404).end(); }
});
await new Promise((done, reject) => { server.once('error', reject); server.listen(0, '127.0.0.1', done); });
const origin = `http://127.0.0.1:${server.address().port}`;

let browserServer, browser;
const logs = [];
const say = (line) => { logs.push(line); console.log(line); };
function killBrowser() {
  const child = browserServer?.process(), pid = child?.pid;
  if (!pid || child.exitCode !== null || child.signalCode !== null) return;
  if (process.platform === 'win32') spawnSync('taskkill.exe', ['/pid', String(pid), '/T', '/F'], { stdio: 'ignore', timeout: 2000, windowsHide: true });
  else { try { process.kill(-pid, 'SIGKILL'); } catch { try { process.kill(pid, 'SIGKILL'); } catch {} } }
}
// 120 s for the switches and their pictures, and the longest wait for a page that builds everything anew.
const hardSeconds = 120 + PREPARATION.mostMs / 1000;
const hard = setTimeout(() => {
  say(`CHECK FAIL: ${hardSeconds}-second switch test deadline`);
  killBrowser(); server.closeAllConnections(); server.close();
  process.exit(1);
}, hardSeconds * 1000);

async function openStarter(kind, salt) {
  currentSalt = salt;
  const page = await browser.newPage({ viewport: { width: 1600, height: 900 }, deviceScaleFactor: 1 });
  const messages = [];
  page.on('console', (m) => { if (['error', 'warning'].includes(m.type())) messages.push(m.text().slice(0, 240)); });
  page.on('pageerror', (e) => messages.push(String(e).slice(0, 240)));
  await page.addInitScript(() => {
    window.calls = [];
    window.shownPictures = 0;
    const D = GPUDevice.prototype;
    for (const k of [
      'createShaderModule', 'createRenderPipeline', 'createComputePipeline',
      'createRenderPipelineAsync', 'createComputePipelineAsync',
      'pushErrorScope', 'popErrorScope', 'createTexture', 'createBuffer',
    ]) {
      const o = D[k];
      D[k] = function (...x) {
        const b = performance.now();
        const r = o.apply(this, x);
        const desc = x[0];
        const label = desc?.label || desc?.fragment?.module?.label || desc?.compute?.module?.label || '';
        const c = { k, at: b, sync: performance.now() - b, label };
        window.calls.push(c);
        if (r?.then) r.then(() => { c.done = performance.now() - b; }, () => { c.done = -1; });
        return r;
      };
    }
    const qSubmit = GPUQueue.prototype.submit;
    GPUQueue.prototype.submit = function (...x) {
      const b = performance.now();
      const r = qSubmit.apply(this, x);
      window.calls.push({ k: 'submit', at: b, sync: performance.now() - b, label: '' });
      return r;
    };
    const getTex = GPUCanvasContext.prototype.getCurrentTexture;
    GPUCanvasContext.prototype.getCurrentTexture = function (...x) {
      const r = getTex.apply(this, x);
      if (r) ++window.shownPictures;
      return r;
    };
    window.frameSamples = [];
    let prevShown = 0;
    const tick = () => {
      const now = performance.now();
      const shown = window.shownPictures;
      window.frameSamples.push([now, shown - prevShown]);
      prevShown = shown;
      requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
  });
  const navStart = Date.now();
  await page.goto(`${origin}/${kind}/?quality=${options.tier}`);
  await page.waitForFunction(() => window.game && (window.game.error || (window.game.frames >= 3 && document.getElementById('cover')?.hidden)), null, { timeout: 45000 });
  const firstPictureMs = Date.now() - navStart;
  const err = await page.evaluate(() => window.game?.error || '');
  assert.equal(err, '', `${kind}: game failed: ${err}`);
  return { page, messages, firstPictureMs };
}

async function runSwitch(page, {
  name, mode, technique, ready, expectActive, expectMode, expectWidthMax = null,
  allowedActives, disallowHeld = false, timeoutMs = 15000,
}) {
  const startMs = await page.evaluate(([m, tech]) => {
    const t = performance.now();
    const techEl = document.getElementById('upscale-technique');
    const modeEl = document.getElementById('upscale-mode');
    if (techEl && [...techEl.options].some((o) => o.value === String(tech))) techEl.value = String(tech);
    modeEl.value = String(m);
    modeEl.dispatchEvent(new Event('change'));
    return t;
  }, [mode, technique]);

  const observedActives = [];
  const observedReasons = [];
  let heldSeen = false;
  const deadline = Date.now() + timeoutMs;
  let settledAtMs = null;
  let lastStatus = '';
  while (Date.now() < deadline) {
    const snap = await page.evaluate(async () => {
      const line = document.getElementById('upscale-status')?.textContent || '';
      let state = null;
      try { state = (await window.game.snapshot()).rendering.upscale; } catch {}
      return {
        now: performance.now(),
        line,
        active: state?.active || '',
        mode: state?.mode || '',
        reason: state?.reason || '',
        width: state?.width || 0,
        outputWidth: state?.outputWidth || 0,
        held: Boolean(state?.heldLastPicture),
      };
    });
    if (snap.active && observedActives.at(-1) !== snap.active) observedActives.push(snap.active);
    if (snap.reason && observedReasons.at(-1) !== snap.reason) observedReasons.push(snap.reason);
    if (snap.held) heldSeen = true;
    lastStatus = snap.line;
    const widthOk = expectWidthMax == null || (snap.width > 0 && snap.width <= expectWidthMax);
    const modeOk = !expectMode || snap.mode === expectMode;
    const activeMatch = snap.active === expectActive && modeOk && widthOk && !snap.held && !/Preparing|Keeping/.test(snap.line);
    if (activeMatch) {
      settledAtMs = snap.now;
      break;
    }
    await page.waitForTimeout(40);
  }
  assert.ok(settledAtMs != null, `${name}: did not settle to ${expectActive}/${expectMode || '*'} (last status: ${lastStatus})`);
  await page.waitForTimeout(250);
  const samples = await page.evaluate(() => window.frameSamples);
  const timing = measureGaps(samples, startMs);
  return {
    name, ready, ...timing,
    settledMs: +(settledAtMs - startMs).toFixed(1),
    observedActives, observedReasons, allowedActives, heldSeen, disallowHeld, lastStatus,
  };
}

// A second is steady once the background queue is empty: every program asked for has arrived and
// none followed for 750 ms. The queue also builds the ordinary scene's spare programs, so its end is
// waited for as preparation.mjs describes, and its length is reported. It is no limit of its own.
async function steadyCreatesAfter(page, ms = 1000) {
  const wait = preparationWait();
  let waitedMs;
  while ((waitedMs = wait(await page.evaluate(() => {
    const made = window.calls.filter((c) => /^create(?:ShaderModule|(?:Render|Compute)Pipeline)/.test(c.k));
    const open = made.filter((c) => c.k.endsWith('Async') && c.done === undefined), now = performance.now();
    const latest = Math.max(0, ...made.map((c) => c.at + (c.done > 0 ? c.done : 0)));
    return { now, asked: made.length, open: open.map((c) => c.label), quiet: !open.length && now - latest > 750 };
  }))) === undefined) await page.waitForTimeout(100);
  const since = await page.evaluate(() => performance.now());
  await page.waitForTimeout(ms);
  const names = await page.evaluate((from) => window.calls.filter((c) =>
    c.at >= from && /^create(?:ShaderModule|(?:Render|Compute)Pipeline)/.test(c.k)).map((c) => `${c.k} ${c.label}`), since);
  return { names, waitedMs: +waitedMs.toFixed(1) };
}
// The first picture with upscaling prepared and without it, in turn and after one unmeasured start
// each, so that neither side gains from what the browser learned during the other.
async function firstPictures(rounds = 7) {
  const times = { player: [], absent: [] };
  for (let round = 0; round <= rounds; ++round) for (const kind of round % 2 ? ['absent', 'player'] : ['player', 'absent']) {
    const { page, firstPictureMs } = await openStarter(kind, kind === 'player' && coldBase ? coldBase + 2 + round : 0);
    await page.close();
    if (round) times[kind].push(firstPictureMs);
  }
  const middle = (list) => list.toSorted((a, b) => a - b)[list.length >> 1];
  return { prepared: middle(times.player), absent: middle(times.absent), times };
}

async function switchAtOnce() {
  const { page, messages, firstPictureMs } = await openStarter('player', coldBase);
  const firstPictureAtMs = await page.evaluate(() => performance.now());
  const preparedOff = (await page.evaluate(() => window.calls)).filter(isUpscaleMemoryCall).length;
  const steps = [await runSwitch(page, {
    name: 'cold-0s-off-to-quality', mode: 2, technique: 3, ready: false,
    expectActive: 'Built-in FSR 3.1', expectMode: 'Quality',
    allowedActives: ['Off', 'Built-in FSR 3.1'], disallowHeld: true,
  })];
  const coldReadyAfterFirstMs = +(await page.evaluate(() => performance.now()) - firstPictureAtMs - 250).toFixed(1);
  const steady = await steadyCreatesAfter(page, 1000);
  const blocking = (await page.evaluate(() => window.calls)).filter(isBlockingUpscaleCall).length;
  await page.close();
  return { firstPictureMs, preparedOff, steps, coldReadyAfterFirstMs, steady, blocking, messages };
}

async function switchLater() {
  const { page, messages } = await openStarter('player', coldBase ? coldBase + 1 : 0);
  await page.waitForTimeout(8000);
  const preparedOff = (await page.evaluate(() => window.calls)).filter(isUpscaleMemoryCall).length;
  const steps = [];
  steps.push(await runSwitch(page, {
    name: 'cold-8s-off-to-quality', mode: 2, technique: 3, ready: true,
    expectActive: 'Built-in FSR 3.1', expectMode: 'Quality',
    allowedActives: ['Off', 'Built-in FSR 3.1'],
  }));
  const steady = await steadyCreatesAfter(page, 1000);
  steps.push(await runSwitch(page, {
    name: 'ready-quality-to-performance', mode: 4, technique: 3, ready: true,
    expectActive: 'Built-in FSR 3.1', expectMode: 'Performance', expectWidthMax: 840,
    allowedActives: ['Built-in FSR 3.1'],
  }));
  steps.push(await runSwitch(page, {
    name: 'ready-performance-to-off', mode: 0, technique: 0, ready: true,
    expectActive: 'Off', expectMode: 'Off',
    allowedActives: ['Built-in FSR 3.1', 'Off'],
  }));
  steps.push(await runSwitch(page, {
    name: 'ready-off-to-temporal', mode: 2, technique: 4, ready: true,
    expectActive: 'Temporal reconstruction', expectMode: 'Quality',
    allowedActives: ['Off', 'Temporal reconstruction'],
  }));
  steps.push(await runSwitch(page, {
    name: 'ready-temporal-to-quality', mode: 2, technique: 3, ready: true,
    expectActive: 'Built-in FSR 3.1', expectMode: 'Quality',
    allowedActives: ['Temporal reconstruction', 'Built-in FSR 3.1'],
  }));
  const blocking = (await page.evaluate(() => window.calls)).filter(isBlockingUpscaleCall).length;
  await page.close();
  return { preparedOff, steps, steady, blocking, messages };
}

try {
  browserServer = await chromium.launchServer({
    headless: true,
    channel: 'chromium',
    timeout: 20000,
    args: [
      '--enable-unsafe-webgpu', '--enable-gpu', '--ignore-gpu-blocklist', '--force-high-performance-gpu',
      ...(process.platform === 'darwin' ? ['--use-angle=metal'] : process.platform === 'win32' ? ['--use-angle=d3d11'] : []),
    ],
  });
  browser = await chromium.connect(browserServer.wsEndpoint(), { timeout: 10000 });

  // 1. Cold shaders, Off -> Quality after 0 s.
  const start = runs('start') ? await switchAtOnce() : null;

  // 2. Cold shaders, Off -> Quality after 8 s, then Quality -> Performance -> Off -> Temporal -> Quality.
  const later = runs('later') ? await switchLater() : null;

  // 3. Optional absent comparison for cold first picture.
  const first = absentDir && runs('first') ? await firstPictures() : null;

  const sessions = [start, later].filter(Boolean), sum = (key) => sessions.reduce((all, session) => all + session[key], 0);
  const report = {
    tier: options.tier,
    part: options.part,
    coldBase,
    blockingUpscaleCreates: sum('blocking'),
    preparedOffFsrAllocations: sum('preparedOff'),
    steadyCreates: Math.max(0, ...sessions.map(({ steady }) => steady.names.length)),
    steadyNames: sessions.flatMap(({ steady }) => steady.names),
    backgroundMs: sessions.map(({ steady }) => steady.waitedMs),
    coldReadyAfterFirstMs: start?.coldReadyAfterFirstMs ?? null,
    firstPicturePreparedMs: first?.prepared ?? start?.firstPictureMs ?? null,
    firstPictureAbsentMs: first?.absent ?? null,
    firstPictures: first?.times,
    steps: sessions.flatMap(({ steps }) => steps),
    messages: ownMessages(sessions.flatMap(({ messages }) => messages)),
  };
  writeFileSync(join(outDir, 'switch.json'), JSON.stringify(report, null, 2));
  say(JSON.stringify(report, null, 2));
  assert.equal(report.steps.length, switches, `switches in part ${options.part}`);
  assert.deepEqual(report.messages, [], `browser errors/warnings: ${report.messages.join(' | ')}`);
  checkSessionReport(report);
  say('CHECK PASS: live upscaling switch limits');
} catch (error) {
  say(`CHECK FAIL: ${error.message}`);
  process.exitCode = 1;
} finally {
  clearTimeout(hard);
  writeFileSync(join(outDir, 'switch.log'), logs.join('\n') + '\n');
  server.closeAllConnections();
  await Promise.allSettled([browser?.close(), browserServer?.close(), new Promise((done) => server.close(done))]);
  killBrowser();
}
