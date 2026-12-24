// The dense comparison in a browser: the town of dense-scene.mjs, drawn by our WebGPU player.
//   node dense-web.mjs <web player folder of kit-check> <folder of dense-scene.mjs> <new folder> [--time]
// Writes <kind>-<shot>-<frame>.png like kit-check --dense-scene, or prints times with --time: the median and the 95th
// percentile of the processor and of the graphics card, in ms. `clusters` needs packs that have them.
import { spawn } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';

const args = process.argv.slice(2), time = args.includes('--time');
const [player, scene, to] = args.filter((a) => a !== '--time').map((a) => resolve(a));
if (!to) throw Error('Usage: node dense-web.mjs <player folder> <scene folder> <new folder> [--time]');
mkdirSync(to);
const words = readFileSync(join(scene, 'scene.txt'), 'utf8').split(/\s+/);
let at = 16 + Number(words[15]);
at += 1 + 6 * Number(words[at]);
const [shots, frames] = words.slice(at, at + 2).map(Number);
const names = Array.from({ length: shots }, (_, i) => words[at + 2 + i * (1 + 6 * frames)]);

const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
const port = 20000 + Math.floor(Math.random() * 20000);
const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../../website/serve.mjs'), String(port), player]);
const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
  ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : []),
  // At 60 frames a second a fast card has little to do. It lowers its clock and every pass takes longer.
  ...(time ? ['--disable-gpu-vsync', '--disable-frame-rate-limit'] : [])] });
try {
  const page = await browser.newPage({ viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 1 });
  page.on('console', (m) => console.log(m.text()));
  await page.route('**/dense/*', (route) => route.fulfill({ path: join(scene, new URL(route.request().url()).pathname.split('/').pop()) }));
  for (let tries = 0; ; ++tries)
    try { await page.goto(`http://127.0.0.1:${port}/?dense`); break; } catch (error) {
      if (tries === 20) throw error;
      await new Promise((done) => setTimeout(done, 100));
    }
  console.log(JSON.stringify(await page.evaluate(() => window.ready)));
  const middle = (list, part = .5) => list.sort((a, b) => a - b)[Math.floor(list.length * part)].toFixed(2);
  // With --time also without the test for hidden objects.
  for (const kind of time ? ['ours-all', 'ours', 'clusters-all', 'clusters'] : ['ours', 'clusters']) {
    await page.evaluate(([clusters, culling]) => window.denseOpen(clusters, culling), [kind.startsWith('clusters'), !kind.endsWith('-all')]);
    for (const [shot, name] of names.entries()) {
      if (time) {
        const spent = await page.evaluate(async ([shot, frames]) => {
          const all = [];
          for (let i = -40; i < 2 * frames; ++i) {
            const one = await window.denseDraw(shot, i < 0 ? 0 : i < frames ? i : 2 * frames - 1 - i, i === -40);
            if (i >= 0) all.push(one);
            await window.denseBusy();
          }
          return all;
        }, [shot, frames]);
        const [sent, done] = [0, 1].map((k) => spent.map((s) => s[k]));
        console.log(`${kind} ${name}  processor ${middle(sent)} ${middle(sent, .95)}  graphics card ${middle(done)} ${middle(done, .95)}`);
      } else
        for (const pose of [0, Math.floor(frames / 2), frames - 1]) {
          await page.evaluate(async ([shot, pose]) => {
            for (let i = 0; i < 40; ++i) await window.denseDraw(shot, pose, i === 0);
            await new Promise(requestAnimationFrame);
          }, [shot, pose]);
          writeFileSync(join(to, `${kind}-${name}-${pose}.png`), await page.locator('#view').screenshot());
        }
      await page.evaluate(() => window.denseReport());
    }
  }
} finally {
  await browser.close();
  server.kill();
}
