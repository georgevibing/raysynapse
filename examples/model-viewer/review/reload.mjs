import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, statSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { createViewerServer } from '../serve.mjs';

const require = createRequire(import.meta.url);
const BROKEN_RIG = Buffer.from('RAYSYNAPSE_BROKEN_RIG\n', 'utf8');
const USAGE = `Usage: node examples/model-viewer/review/reload.mjs --player <dir> --stage <file> --rig <file> --out <dir>
  --player <dir>   Built viewer dir with demo.pack, demo.stage, demo.rig (A)
  --stage <file>   Replacement .stage file (B)
  --rig <file>     Replacement .rig file (B)
  --shot <frame>   Check Shift+U with matching camera keys and a visible edit at this interior frame
  --out <dir>      Output directory for screenshots (set VIEWER_PLAYWRIGHT if external)`;

function loadPlaywright() {
  const ids = process.env.VIEWER_PLAYWRIGHT ? [process.env.VIEWER_PLAYWRIGHT] : ['@playwright/test', 'playwright'];
  for (const id of ids) {
    try {
      const mod = require(id);
      if (mod?.chromium) return mod;
    } catch { /* try next */ }
  }
  throw new Error('Install @playwright/test or set VIEWER_PLAYWRIGHT.');
}

function inputFile(filePath, label) {
  const abs = resolve(filePath);
  const info = statSync(abs);
  if (!info.isFile() || info.size === 0) throw new Error(`${label} must be a non-empty file: ${abs}`);
  return abs;
}

async function run(argv) {
  const { player, stage, rig, out, shot, help } = parseArgs({
    args: argv,
    options: {
      player: { type: 'string' }, stage: { type: 'string' }, rig: { type: 'string' },
      out: { type: 'string' }, shot: { type: 'string' }, help: { type: 'boolean', short: 'h', default: false },
    },
  }).values;
  if (help) return console.log(USAGE);
  if (!player || !stage || !rig || !out) throw new Error(`Missing required flags.\n\n${USAGE}`);
  if (shot !== undefined && (!/^[1-9]\d{0,5}$/.test(shot) || Number(shot) >= 108000))
    throw new Error('--shot needs a frame after zero and before the last camera frame.');

  const playerDir = resolve(player);
  for (const name of ['demo.pack', 'demo.stage', 'demo.rig']) inputFile(join(playerDir, name), name);
  const stageB = readFileSync(inputFile(stage, '--stage'));
  const rigB = readFileSync(inputFile(rig, '--rig'));
  const outDir = resolve(out);
  mkdirSync(outDir);

  const { chromium } = loadPlaywright();
  const server = await createViewerServer(playerDir, { port: 0 });
  const origin = new URL(server.url).origin;
  const pageErrors = [];
  const sentinel = `rs-${Date.now()}`;
  let mode = 'a', armed = false, navigations = 0, hits = { stage: 0, rig: 0 }, browser;

  try {
    browser = await chromium.launch({ headless: true, channel: 'chromium', args: ['--enable-webgpu-developer-features', '--use-angle=d3d11'] });
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    page.setDefaultTimeout(30_000);
    page.on('pageerror', (err) => pageErrors.push(err.message));
    page.on('framenavigated', (frame) => { if (armed && frame === page.mainFrame()) navigations += 1; });

    await page.route('**/*', async (route) => {
      const url = new URL(route.request().url());
      const isStage = url.origin === origin && url.pathname.endsWith('/demo.stage');
      const isRig = url.origin === origin && url.pathname.endsWith('/demo.rig');
      if (!isStage && !isRig) return route.continue();
      if (isStage) hits.stage += 1;
      if (isRig) hits.rig += 1;
      const headers = { 'Cache-Control': 'no-store', 'Cross-Origin-Resource-Policy': 'same-origin' };
      if (mode === 'broken' && isRig) {
        return route.fulfill({ status: 200, contentType: 'application/octet-stream', headers, body: BROKEN_RIG });
      }
      if (mode === 'missing-camera' && isStage) {
        const body = stageB.toString().replace(/^[ \t]*(cut|move)\b.*$/gm, '');
        return route.fulfill({ status: 200, contentType: 'text/plain; charset=utf-8', headers, body });
      }
      if (mode === 'b') {
        const contentType = isStage ? 'text/plain; charset=utf-8' : 'application/octet-stream';
        return route.fulfill({ status: 200, contentType, headers, body: isStage ? stageB : rigB });
      }
      return route.continue();
    });

    const check = async (step, shot) => {
      await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
      const st = await page.evaluate(() => ({
        curtainHidden: Boolean(document.getElementById('curtain')?.hidden),
        sentinel: document.documentElement.dataset.reloadSentinel ?? null,
        errors: Array.isArray(window.errors) ? [...window.errors] : [],
      }));
      assert.equal(navigations, 0, `${step}: unexpected page navigation`);
      assert.equal(st.sentinel, sentinel, `${step}: document sentinel lost`);
      assert.equal(st.curtainHidden, true, `${step}: fatal curtain visible`);
      assert.deepEqual(st.errors, [], `${step}: window.errors non-empty`);
      assert.deepEqual(pageErrors, [], `${step}: pageerror encountered`);
      await page.screenshot({ path: join(outDir, shot) });
    };

    const waitUi = (metaParts, toastSub = '') => page.waitForFunction(({ m, t }) => {
      const meta = document.getElementById('scene-meta')?.textContent ?? '';
      const toast = document.getElementById('toast');
      const msg = document.getElementById('toast-message')?.textContent ?? '';
      return m.every((s) => meta.includes(s)) && (!t || (!toast?.hidden && msg.includes(t)));
    }, { m: metaParts, t: toastSub });

    // Wait for the 16-sample Studio sequence to settle before comparing the displayed frame.
    const pausedImage = async name => {
      await page.evaluate(async () => {
        for (let i = 0; i < 20; ++i) await new Promise(resolve => requestAnimationFrame(resolve));
      });
      return page.screenshot({
        path: join(outDir, name + '.png'),
        style: '#stage > :not(canvas), body > :not(main) {visibility:hidden!important} canvas {outline:none!important}',
      });
    };
    const pressU = async (keep = false) => {
      hits = { stage: 0, rig: 0 };
      await page.locator('#canvas').focus();
      await page.keyboard.press(keep ? 'Shift+u' : 'u');
    };

    const seek = shot === undefined ? '' : '&shot=' + shot;
    await page.goto(`${server.url}?stage&rig&still${seek}`, { waitUntil: 'domcontentloaded' });
    const ready = await page.evaluate(async (s) => {
      document.documentElement.dataset.reloadSentinel = s;
      return window.ready;
    }, sentinel);
    console.log('Viewer adapter', ready?.adapter);
    assert.ok(ready?.adapter && !/swiftshader|llvmpipe|software|basic render/i.test(ready.adapter), 'Expected hardware WebGPU');
    armed = true;
    if (shot !== undefined) {
      const frame = `Frame ${shot} ·`;
      const reload = async (source, status, toast = 'Kept camera take') => {
        mode = source;
        await pressU(true);
        await waitUi([status], toast);
        assert(hits.stage && hits.rig, `${source}: expected stage and rig requests`);
      };
      await waitUi([frame]);
      const before = await pausedImage('before');
      await reload('a', frame);
      assert(before.equals(await pausedImage('unchanged')), 'Shift+U changed the settled take');
      for (const [source, message] of [['broken', 'Reload refused'], ['missing-camera', 'Camera take changed']]) {
        await reload(source, frame, message);
        await check(source, source + '-ui.png');
        assert(before.equals(await pausedImage(source)), `${source} changed the live take`);
      }
      await reload('b', frame);
      const edited = await pausedImage('edited');
      assert(!before.equals(edited), 'Expected a visible edit at the same camera frame');
      await page.keyboard.press('j');
      await waitUi([`Frame ${Number(shot) - 1} ·`]);
      await page.keyboard.press('l');
      await waitUi([frame]);
      assert(edited.equals(await pausedImage('stepped')), 'Stepping back and forward lost the edit');
      await page.keyboard.press('Backquote');
      await waitUi(['Take held']);
      await reload('b', 'Take held');
      await check('flight', 'flight-ui.png');
      await page.keyboard.press('Backquote');
      await waitUi([frame]);
      assert(edited.equals(await pausedImage('returned')), 'Returning from flight changed the shot');
      await reload('a', frame);
      assert(before.equals(await pausedImage('restored')), 'Reverting the edit did not restore the take');
      await page.keyboard.press('p');
      await waitUi(['Playing take']);
      await reload('a', 'Playing take');
      await check('playing', 'playing-ui.png');
      await page.keyboard.press('t');
      await waitUi(['T camera take', 'Paused at 0.00 s']);
      await page.keyboard.press('t');
      await waitUi(['Playing take']);
      await pressU();
      await waitUi(['T camera take', 'Playing'], 'Reloaded');
      await check('restart', 'restart-ui.png');
      console.log(`PASS take reload at frame ${shot} -> ${outDir}`);
      return;
    }
    await waitUi(['Clip 1/3', 'Paused']);
    await check('initial-a', '01-initial-a.png');
    const before = await pausedImage('before');
    mode = 'broken';
    await pressU();
    await waitUi(['Clip 1/3', 'Paused'], 'Reload refused');
    assert(hits.rig >= 1, 'broken-a: expected demo.rig request');
    await check('broken-a', '02-broken-a.png');
    assert.ok(before.equals(await pausedImage('after')), 'A refused rig changed the paused image');
    mode = 'b';
    await pressU();
    await waitUi(['Clip 1/1', 'Playing'], 'Reloaded');
    assert(hits.stage >= 1 && hits.rig >= 1, 'reloaded-b: expected demo.stage and demo.rig requests');
    await check('reloaded-b', '03-reloaded-b.png');
    mode = 'a';
    await pressU();
    await waitUi(['Clip 1/3', 'Playing'], 'Reloaded');
    assert(hits.stage >= 1 && hits.rig >= 1, 'returned-a: expected demo.stage and demo.rig requests');
    await check('returned-a', '04-returned-a.png');
    console.log(`PASS reload smoke test -> ${outDir}`);
  } finally {
    try { await browser?.close(); } finally { await server.close(); }
  }
}

if (import.meta.main) {
  run(process.argv.slice(2)).catch((err) => {
    console.error(err instanceof Error ? err.message : String(err));
    process.exitCode = 1;
  });
}
