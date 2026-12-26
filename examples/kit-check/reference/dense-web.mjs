// The dense comparison in a browser: the town of dense-scene.mjs, drawn by our WebGPU player.
//   node dense-web.mjs <web player folder of kit-check> <folder of dense-scene.mjs> <new folder> [--time [--medium] [--reverse] [--flow] | --contact [--clusters] | --wide [--clusters] | --travel]
// Writes <kind>-<shot>-<frame>.png like kit-check --dense-scene, or prints times with --time: the median and the 95th
// percentile of the processor and of the graphics card, in ms, at High or at the starter's Medium. `clusters` needs packs that have them. --flow adds the time from
// frame to frame at full load, which is what a player gets, and leaves out the rows without the test for hidden objects. --contact prints what
// contact shadows cost and --wide what the wide sun maps do, with near-*.png and wide-*.png of the first view of each path. --travel is the journey of
// kit-check --dense-travel: models that were imported with --stream, read from a server while they draw.
import { spawn } from 'node:child_process';
import { closeSync, mkdirSync, openSync, readFileSync, readSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';

const args = process.argv.slice(2), time = args.includes('--time'), travel = args.includes('--travel'), medium = args.includes('--medium'), flow = args.includes('--flow'), wide = args.includes('--wide'), contact = args.includes('--contact') || wide;
// A machine without a fan gets slower while it works. Time it once in each order and take the mean.
const reverse = args.includes('--reverse');
const [player, scene, to] = args.filter((a) => !a.startsWith('--')).map((a) => resolve(a));
const known = ['--time', '--medium', '--reverse', '--flow', '--contact', '--wide', '--clusters', '--travel'];
for (const a of args) if (a.startsWith('--') && !known.includes(a)) throw Error(`${a} is not a switch. There are ${known.join(', ')}`);
if (flow && !time) throw Error('--flow needs --time');
if (!to) throw Error('Usage: node dense-web.mjs <player folder> <scene folder> <new folder> [--time [--medium] [--reverse] [--flow] | --contact [--clusters] | --wide [--clusters] | --travel]');
mkdirSync(to);
const words = readFileSync(join(scene, 'scene.txt'), 'utf8').split(/\s+/);
let at = 16 + Number(words[15]);
at += 1 + 6 * Number(words[at]);
const [shots, frames] = words.slice(at, at + 2).map(Number);
const names = Array.from({ length: shots }, (_, i) => words[at + 2 + i * (1 + 6 * frames)]);
const night = JSON.parse(readFileSync(join(scene, 'scene.json'), 'utf8')).lamps?.length > 0;

const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
const port = 20000 + Math.floor(Math.random() * 20000);
const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../../website/serve.mjs'), String(port), player]);
const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
  ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : []),
  // At 60 frames a second a fast card has little to do. It lowers its clock and every pass takes longer.
  ...(time || contact ? ['--disable-gpu-vsync', '--disable-frame-rate-limit'] : [])] });
try {
  const page = await browser.newPage({ viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 1 });
  page.on('console', (m) => console.log(m.text()));
  let requests = 0, fetched = 0;
  await page.route('**/dense/*', (route) => {
    const path = join(scene, new URL(route.request().url()).pathname.split('/').pop()), range = /^bytes=(\d+)-(\d+)$/.exec(route.request().headers().range ?? '');
    if (!range) return route.fulfill({ path });
    const [from, last] = range.slice(1).map(Number), body = Buffer.alloc(last + 1 - from), file = openSync(path, 'r');
    readSync(file, body, 0, body.length, from);
    closeSync(file);
    ++requests; fetched += body.length;
    return route.fulfill({ status: 206, body, headers: { 'Content-Range': `bytes ${from}-${last}/*` } });
  });
  for (let tries = 0; ; ++tries)
    try { await page.goto(`http://127.0.0.1:${port}/?dense`); break; } catch (error) {
      if (tries === 20) throw error;
      await new Promise((done) => setTimeout(done, 100));
    }
  console.log(JSON.stringify(await page.evaluate(() => window.ready)));
  const middle = (list, part = .5, digits = 2) => list.sort((a, b) => a - b)[Math.floor(list.length * part)].toFixed(digits);
  // All shots in turn, a frame for each picture of the screen, with this much room.
  const play = async (name, room, images, rounds) => {
    // The end of the last path first, so the start of the renderer is not part of the journey.
    await page.evaluate(async ([room, images, shot, pose]) => {
      window.denseOpen(true, true, room, images);
      for (let i = 0; i < 40; ++i) await window.denseDraw(shot, pose, i === 0);
    }, [room, images, shots - 1, frames - 1]);
    for (let round = 0; round < rounds; ++round)
      for (const [shot, title] of names.entries()) {
        const seen = await page.evaluate(async ([shot, frames, stops]) => {
          const out = { gaps: [], calls: [], used: 0, all: 0, waiting: 0, failed: 0, error: '', settled: 0, images: { used: 0, wanted: 0, waiting: 0, sharp: 0 }, pictures: [] }, canvas = document.querySelector('#view');
          let last = 0;
          for (let i = 0; i < frames; ++i) {
            const now = await new Promise(requestAnimationFrame);
            if (i) out.gaps.push(now - last);
            last = now;
            const start = performance.now();
            window.denseFrame(shot, i, i === 0);
            out.calls.push(performance.now() - start);
            const state = window.denseState();
            out.used = Math.max(out.used, state.used); out.all = state.all; out.waiting = Math.max(out.waiting, state.waiting);
            out.failed = Math.max(out.failed, state.failed); out.error ||= state.error;
            if (state.waiting || state.missing) out.settled = i + 1;
            for (const kind of ['used', 'wanted', 'waiting']) out.images[kind] = Math.max(out.images[kind], state.images[kind]);
            out.images.all = state.images.all; out.failed = Math.max(out.failed, state.images.failed); out.error ||= state.images.error;
            if (state.images.waiting) out.images.sharp = i + 1;
            if (stops.includes(i)) out.pictures.push([i, canvas.toDataURL('image/png')]);
          }
          return out;
        }, [shot, frames, name && round === rounds - 1 ? [5, 15, 30, 60, frames - 1] : []]);
        for (const [i, url] of seen.pictures) writeFileSync(join(to, `${name}-${title}-${i}.png`), Buffer.from(url.split(',')[1], 'base64'));
        const MiB = (bytes) => (bytes / 2 ** 20).toFixed(2);
        console.log(`${(name || 'timed').padEnd(6)} ${title.padEnd(6)} processor ${middle(seen.calls)} longest ${middle(seen.calls, .9999)}  between frames ${middle(seen.gaps)} longest ${middle(seen.gaps, .9999)} ms, pieces ${MiB(seen.used)} of ${MiB(seen.all)} MiB with room for ${room}, at most ${seen.waiting} waiting, none after frame ${seen.settled}, images ${MiB(seen.images.used)} of ${MiB(seen.images.all)} MiB with room for ${images}, ${MiB(seen.images.wanted)} asked for, at most ${seen.images.waiting} waiting, none after frame ${seen.images.sharp}, ${seen.failed} failed ${seen.error}`);
      }
    console.log(`${requests} requests so far, ${(fetched / 2 ** 20).toFixed(1)} MiB`);
  };
  // Each path without, with, without and with one of them, in one renderer. The wide maps are timed with contact shadows on.
  if (contact) {
    const [without, both] = wide ? [1, 3] : [0, 1], what = wide ? 'the wide sun maps' : 'contact shadows';
    await page.evaluate(([clusters, both]) => { window.denseContact(both); window.denseOpen(clusters, true); }, [args.includes('--clusters'), both]);
    for (const [shot, name] of names.entries()) {
      const times = [];
      for (const on of [without, both, without, both]) {
        const all = await page.evaluate(async ([shot, frames, on]) => {
          const all = [];
          window.denseContact(on);
          for (let i = -20; i < frames; ++i) {
            const [, spent] = await window.denseDraw(shot, Math.max(i, 0), i === -20);
            if (i >= 0) all.push(spent);
            await window.denseBusy();
          }
          return all;
        }, [shot, frames, on]);
        times.push(`${middle(all, .5, 3)} (${Math.max(...all).toFixed(3)})`);
      }
      console.log(`${name}  graphics card without, with, without and with ${what}, median and longest: ${times.join('  ')}`);
      {
        for (const [kind, on] of wide ? [['near', without], ['wide', both]] : [['plain', without], ['contact', both]]) {
          const url = await page.evaluate(async ([shot, on]) => {
            window.denseContact(on);
            for (let i = 0; i < 40; ++i) await window.denseDraw(shot, 0, i === 0);
            window.denseFrame(shot, 0, false);
            return document.querySelector('#view').toDataURL('image/png');
          }, [shot, on]);
          writeFileSync(join(to, `${kind}-${name}-0.png`), Buffer.from(url.split(',')[1], 'base64'));
        }
        if (wide) continue;
      }
      // A whole frame also has the waits between its parts. The pass has its own clock.
      // At night first with the four lamps that matter most, then with one.
      for (const most of night ? [4, 1] : [0]) {
      const alone = await page.evaluate(async ([shot, frames, on]) => {
        const all = [];
        window.denseContact(on);
        for (let i = 0; i < frames; ++i) { all.push(await window.densePass('Contact shadows', shot, i, i === 0)); await window.denseBusy(); }
        return all;
      }, [shot, frames, most === 1 ? 5 : 1]);
      if (alone.includes(null)) throw Error('Contact shadows did not draw');
      console.log(`${name}  the pass alone${most ? ` with ${most} of the lamps` : ''}: ${middle(alone, .5, 3)}, 95% below ${middle(alone, .95, 3)}`);
      }
    }
  } else if (travel) {
    await page.evaluate(() => window.denseOpen(true, true, 1024));
    const { all, images: { quarter } } = await page.evaluate(() => window.denseState()), most = Math.floor(all / 4 / 2 ** 20);
    await play('', most, quarter, 1);
    await play('travel', most, quarter, 1);
    if (quarter < 1024) for (const [name, room] of [['images', quarter], ['fits', quarter * 2.5]]) await play(name, 1024, room, 2);
    await play('whole', 1024, 1024, 3);
  }
  // With --time also without the test for hidden objects.
  const kinds = time && !flow ? ['ours-all', 'ours', 'clusters-all', 'clusters'] : ['ours', 'clusters'];
  if (!travel && !contact) for (const kind of reverse ? kinds.reverse() : kinds) {
    await page.evaluate(([clusters, culling, medium]) => window.denseOpen(clusters, culling, 1024, 1024, medium), [kind.startsWith('clusters'), !kind.endsWith('-all'), medium]);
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
        const each = flow ? await page.evaluate(([shot, frames]) => window.denseFlow(shot, frames), [shot, frames]) : 0;
        console.log(`${kind} ${name}  processor ${middle(sent)} ${middle(sent, .95)}  graphics card ${middle(done)} ${middle(done, .95)}${flow ? `  from frame to frame ${each.toFixed(2)}` : ''}`);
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
