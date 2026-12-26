// SPDX-License-Identifier: MIT
// The open sky (docs/open-sky.md) in the scene of open-sky.cpp.
//   node open-sky.mjs --off <player> <player of the engine before> <new folder>
//     draws each feature without a sky with both web players. Every picture must be the same, byte for byte, and also when
//     the first player draws it twice. Probes gather in the order that the card finishes, so a few pixels differ by one code
//     from run to run. Such a picture may differ as much from the engine before. For the second player build this kit check
//     with -DRAYSYNAPSE_ROOT=<folder of the other engine>
//   node open-sky.mjs --web <player> <new folder> <name>...
//     draws some shots of the lists below, each in a page of its own. Only such a picture compares with one from Windows: the
//     rays through clouds take turns, which are counted from the first frame of the player that has clouds
//   node open-sky.mjs --light <player> [<name>...]
//     measures the light of the sky on white land, a wall, a ceiling and in a mirror against the sky that a camera sees there
//   node open-sky.mjs --deck <player>
//     looks at a thick closed deck, whose clouds come in play and behind a cut: no hole, no sun and no moon through it
//   node open-sky.mjs --windows <folder of the players> <new folder> [<name>...]
//     draws the sky, and rain, snow and mist in a street, with Direct3D 12 on the processor (WARP), for a computer without a graphics
//     card. Every picture must show something, and the debug layer of Windows must have nothing to say. Takes 25 minutes
// Needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import { lookAt } from '../../tools/draw-windows.mjs';

const lit = 'nosky=1 baked=1 ambient=.2 frames=8 x-step=.02';
// Everything that shares a program or a buffer with the sky, without one.
const off = {
  plain: 'nosky=1 frames=4', lamps: lit, still: `${lit} temporal=0`, many: `${lit} samples=4 temporal=0`, reversed: `${lit} reversed=1`, scaled: `${lit} scale=67`,
  fog: `${lit} fog=1`, 'fog-many': `${lit} fog=1 samples=4 temporal=0 reversed=1`, fire: `${lit} volumes=1`, 'fire-fog': `${lit} volumes=1 fog=1`,
  probes: `${lit} probes=1`, 'probes-fire': `${lit} probes=1 volumes=1 fog=1`, mirrors: `${lit} mirrors=1`, planes: `${lit} planes=1 fog=1`, shade: `${lit} ao=1 contact=1`,
  parallel: `${lit} ortho=20 fog=1`, output: `${lit} output=1 bloom=.3 auto=1`, patches: 'nosky=1 baked=1 patches=1 lobes=0 frames=8', cutouts: `${lit} lobes=0 cutouts=1 samples=4 temporal=0`,
  bare: `${lit} lobes=0 cascades=0`, all: `${lit} fog=1 volumes=1 probes=1 mirrors=1 ao=1 contact=1 scale=67 bloom=.3`,
};

// What Windows draws: all programs of the sky at least once, and those that share buffers with it. Few frames of small pictures,
// because the processor draws them. `checked` ones run with the debug layer of Windows. None has a surface with lobes, see `cards`.
const small = 'width=480 height=270 ev=-.7', solid = `${small} lobes=0`;
const windows = {
  solid: [`${solid} sun=35 frames=4`, 'checked'], low: [`${solid} sun=35 clouds=.4 cirrus=.5 tier=1 frames=4`, 'checked'],
  medium: [`${solid} sun=20 clouds=.4 cirrus=.4 ripples=.3 tier=2 frames=8`, 'checked'], high: [`${solid} sun=35 clouds=.4 cirrus=.4 tier=3 frames=8`],
  storm: [`${solid} sun=35 clouds=.1 storm=5000 storm-z=-25000 tier=2 frames=8`],
  dusk: [`width=480 height=270 ev=1 lobes=0 sun=4 clouds=.35 cirrus=.6 tier=2 frames=8`],
  night: [`width=480 height=270 ev=17 lobes=0 sun=-30 moon=40 clouds=.3 tier=2 frames=4`],
  above: [`${solid} sun=35 clouds=.4 y=3500 pitch=-15 tier=2 frames=8`],
  rain: [`${solid} sun=35 clouds=1 rain=10 wind=3 wet=1 puddles=.4 lamps=1 frames=4`, 'checked', 'weather'],
  many: [`${solid} sun=35 clouds=.4 tier=2 samples=4 temporal=0 reversed=1 frames=3`, 'checked'],
  partners: [`${solid} sun=20 clouds=.4 cirrus=.4 tier=2 fog=1 volumes=1 probes=1 mirrors=1 ao=1 contact=1 scale=67 bloom=.3 frames=4`, 'checked'],
  snow: [`${solid} sun=30 rain=3 temperature=-3 cover=40 wind=1 frames=4`, 'checked', 'weather'],
  mist: [`${solid} sun=20 closed=0 mist=.06 mist-top=2 dust=.002 fog=1 frames=4`, 'checked', 'weather'],
  wet: [`width=480 height=270 nosky=1 ambient=.3 sunlight=1 rain=10 wet=1 puddles=.6 mirrors=0 ao=0 frames=3`, 'checked', 'weather'],
};
// For a real card, by name only. WARP of the runner takes minutes for the program that has lobes and shadow pages and
// draws glass black or white and cloth grey (26 December 2026). An RTX 4090 draws the same files right in a second.
const cards = {
  clear: [`${small} sun=35 frames=3`, 'checked'], 'glass-alone': [`${small} nosky=1 baked=1 frames=3`, 'checked'],
  'cloth-alone': [`${small} nosky=1 baked=1 cloth=1 frames=3`, 'checked'],
};

// Opens a player in a browser and hands its page to `use`.
async function visit(player, use) {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => { const { port } = probe.address(); probe.close(() => done(port)); });
  });
  const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../website/serve.mjs'), String(port), player]);
  const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : process.platform === 'darwin' ? ['--use-angle=metal'] : [])] });
  try {
    const page = await browser.newPage({ viewport: { width: 1000, height: 600 }, deviceScaleFactor: 1 });
    page.on('console', (message) => message.text().trim() && console.log(message.text().slice(0, 600)));
    for (let tries = 0; ; ++tries) {
      try { await page.goto(`http://127.0.0.1:${port}/`); break; } catch (error) {
        if (tries === 30) throw error;
        await new Promise((done) => setTimeout(done, 100));
      }
    }
    console.log('open sky', JSON.stringify(await page.evaluate(() => window.ready)));
    await use(page);
  } finally {
    await browser.close();
    server.kill();
  }
}
// Draws a shot and gives its last picture and state.
async function shoot(page, settings, file) {
  const frames = Number(/frames=(\d+)/.exec(settings)?.[1] ?? 24);
  const draw = (k) => page.evaluate(([s, k]) => window.draw(s, k), [settings, k]);
  let state = await draw(0);
  for (let tries = 0; state.coming && tries < 2000; ++tries) { // The browser compiles what draws clouds meanwhile.
    await new Promise((done) => setTimeout(done, 16));
    state = await draw(0);
  }
  for (let k = 0; k < frames; ++k) state = await draw(k);
  const bytes = await page.locator('#view').screenshot();
  if (file) writeFileSync(file, bytes);
  return { state, picture: PNG.sync.read(bytes) };
}

const differ = (a, b) => {
  let pixels = 0, most = 0;
  for (let i = 0; i < a.length; i += 4) {
    const d = Math.max(Math.abs(a[i] - b[i]), Math.abs(a[i + 1] - b[i + 1]), Math.abs(a[i + 2] - b[i + 2]));
    pixels += d > 0;
    most = Math.max(most, d);
  }
  return { pixels, most };
};
async function without(player, before, out) {
  mkdirSync(out);
  const made = {};
  for (const [folder, each] of Object.entries({ now: player, again: player, before })) {
    mkdirSync(join(out, folder));
    await visit(each, async (page) => {
      for (const [name, settings] of Object.entries(off)) (made[name] ??= {})[folder] = (await shoot(page, settings, join(out, folder, `${name}.png`))).picture.data;
    });
  }
  let changed = 0;
  for (const [name, { now, again, before }] of Object.entries(made)) {
    assert(new Set(now).size > 40, `${name} shows nothing`); // It would agree with anything.
    const own = differ(now, again), old = differ(now, before), good = old.most <= own.most && old.pixels <= 4 * own.pixels;
    console.log(`off ${name.padEnd(12)} ${old.pixels ? `${old.pixels} pixels differ by up to ${old.most} codes, and ${own.pixels} by up to ${own.most} from run to run` : 'same'}${good ? '' : ' LIMIT NOT MET'}`);
    changed += !good;
  }
  assert.equal(changed, 0, `${changed} pictures without a sky are not those of the engine before`);
}

// Each picture has a process of its own, so that one that fails says nothing about the next.
// A name can say how as well, to find out why a device is lost. `low:2` is low once more in a process of its own, `low:one` has
// one processor, and with `low:traced` Windows checks every read and write of the shaders. They have the debug layer, `low:bare` does not.
// `low:cirrus=0+frames=1` changes settings, and all of that goes together: `low:traced+nosky=1`. `clear:software` draws a
// shot of the cards with the processor.
const watch = (id, one) => `$p = Get-Process -Id ${id}; ${one ? '$p.ProcessorAffinity = 1; ' : ''}$most = 0; $free = 1e9
  while (!$p.HasExited) { $p.Refresh(); $most = [Math]::Max($most, $p.PagedMemorySize64); $free = [Math]::Min($free, (Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory); Start-Sleep -Milliseconds 500 }
  "it took up to $([int]($most / 1MB)) MB, and the computer had $([int]($free / 1KB)) MB left"`;
async function onWindows(players, out, ...names) {
  mkdirSync(out, { recursive: true });
  const waiting = names.length ? names : Object.keys(windows), failed = [], began = Date.now(), end = began + 1500000;
  const draw = async (order) => {
    const [shot, way = ''] = order.split(':'), ways = way.split('+'), name = order.replace(/[^\w.-]/g, '-'), one = ways.includes('one'), traced = ways.includes('traced');
    const [usual, how, player = 'open-sky'] = windows[shot] ?? cards[shot], changes = ways.filter((each) => each.includes('=')), settings = [...usual.split(' ').filter((each) => !changes.some((change) => change.split('=')[0] === each.split('=')[0])), ...changes].join(' ');
    const folder = join(out, name), list = join(out, `${name}.txt`), parts = [], began = Date.now();
    writeFileSync(list, `${name} | ${settings}\n`);
    const code = await new Promise((done, fail) => {
      const child = spawn(resolve(players, `${player}-player`, `kit-check-${player}.exe`), [folder, list, ...(windows[shot] || ways.includes('software') ? ['--software'] : []), ...((how || way) && !ways.includes('bare') ? ['--debug'] : []), ...(traced ? ['--trace'] : [])],
                          { windowsHide: true, timeout: Math.max(1000, Math.min(300000, end - Date.now())) });
      for (const stream of [child.stdout, child.stderr]) stream.on('data', (chunk) => parts.push(chunk));
      if (way) spawn('powershell', ['-NoProfile', '-Command', watch(child.pid, one)], { windowsHide: true }).stdout.on('data', (chunk) => process.stdout.write(`  ${name}: ${chunk}`));
      child.once('error', fail).once('exit', (value, signal) => done(value ?? signal));
    });
    const output = Buffer.concat(parts).toString(), found = [];
    writeFileSync(join(out, `${name}.log`), output);
    if (code !== 0) found.push(`it ended with ${code}`, ...output.trim().split('\n').slice(-12));
    for (const line of new Set(output.split('\n').filter((text) => /D3D12 \[\d+\]/.test(text)))) found.push(line.trim());
    if (/^fault /m.test(output)) found.push(...output.split('\n').filter((text) => /^fault |^ {2}(ax|r8|code) /.test(text)).slice(0, 12));
    try {
      const picture = lookAt(PNG.sync.read(readFileSync(join(folder, `${name}.png`))));
      if (picture.colours < 1000 || picture.brightness < 3 || picture.brightness > 95) found.push(`it has ${picture.colours} colours and a brightness of ${picture.brightness}%`);
    } catch { found.push('it was not drawn'); }
    console.log(`${found.length ? 'FAILED' : 'ok'}  sky on Windows, ${name}, ${Math.round((Date.now() - began) / 1000)} s`);
    for (const line of new Set(found)) console.log(`  ${line.slice(0, 1500)}`);
    if (found.length) failed.push(name);
  };
  const all = [...waiting];
  while (waiting.length && Date.now() < end) await draw(waiting.shift()); // Each uses the whole processor.
  assert(!waiting.length, `No time was left for ${waiting.join(', ')}`);
  assert.equal(failed.length, 0, `Not right with Direct3D 12, of ${all.length}: ${failed.join(', ')}`);
}

// The light of the sky must be that of the sky in the picture. The camera looks all around, and the sum of what it sees is
// what white land gives back, a wall gets half of it and half of the light of the land, a ceiling the land alone. The sky knows
// the land by its mean over the 48 km that its map of shade spans, so under a storm that mean counts and not the shade close by.
const yard = 'yard=1 land=.8 width=288 height=288 azimuth=40 ev=0 temporal=0 cascades=3';
const skies = {
  clear: 'sun=35 tier=2', low: 'sun=8 tier=2', broken: 'sun=35 clouds=.5 tier=2', closed: 'sun=35 clouds=1 heaps=0 cloud-depth=1500 tier=2',
  'closed-low': 'sun=35 clouds=1 heaps=0 cloud-depth=1500 tier=1', rain: 'sun=35 clouds=1 heaps=0 cloud-depth=1500 cloud-rain=5 tier=2',
  storm: 'sun=35 clouds=.2 storm=6000 storm-z=-1500 tier=2', veil: 'sun=35 cirrus=.6 veil=.5 tier=2', dusk: 'sun=-3 clouds=.5 ev=6 tier=2',
};
// Between clouds the shade differs from place to place, and the picture of the whole sky is coarser than what a camera sees.
const gaps = ['broken', 'storm', 'veil', 'dusk'];
const size = 288, luma = (c) => .2126 * c[0] + .7152 * c[1] + .0722 * c[2];
// The linear light of each pixel, three numbers. `draw`: one more frame that shows one of them, spread over the bytes of the picture.
async function lightIn(page, draw) {
  const light = new Float32Array(size * size * 3), one = new DataView(new ArrayBuffer(4));
  for (let c = 0; c < 3; ++c) {
    await draw(c);
    const { data } = PNG.sync.read(await page.locator('#view').screenshot());
    for (let i = 0; i < size * size; ++i) {
      one.setUint32(0, ((data[4 * i] << 24) | (data[4 * i + 1] << 16) | (data[4 * i + 2] << 8)) >>> 0);
      light[3 * i + c] = one.getFloat32(0);
    }
  }
  return light;
}
async function lightOf(page, name) {
  const say = (view, more = '') => `${yard} ${skies[name] ?? name} ${view} ${more}`;
  const see = async (view, first) => {
    const draw = (k, more) => page.evaluate(([s, k]) => window.draw(s, k), [say(view, more), k]);
    let state = await draw(0), frame = 1;
    for (let tries = 0; first && state.coming && tries < 2000; ++tries) {
      await new Promise((done) => setTimeout(done, 16));
      state = await draw(0);
    }
    for (; frame < (first ? 40 : 8); ++frame) state = await draw(frame);
    const light = await lightIn(page, (c) => draw(frame++, `channel=${c}`));
    return { light, state };
  };
  const mean = ({ light }, part = .5) => {
    const sum = [0, 0, 0], from = Math.round(size * (1 - part) / 2), to = size - from;
    for (let y = from; y < to; ++y) for (let x = from; x < to; ++x) for (let c = 0; c < 3; ++c) sum[c] += light[3 * (y * size + x) + c] / (to - from) ** 2;
    return sum;
  };
  const away = 'x=300 z=300 y=1.7 fov=90', level = [0, 0, 0], upright = [0, 0, 0];
  const turn = (degrees) => degrees * Math.PI / 180;
  let state;
  for (const [yaw, pitch] of [[0, 0], [90, 0], [180, 0], [270, 0], [0, 90]]) {
    const seen = await see(`${away} yaw=${yaw} pitch=${pitch}`, !state);
    state ??= seen.state;
    const forward = pitch ? [0, 1, 0] : [Math.sin(turn(yaw)), 0, -Math.cos(turn(yaw))], up = pitch ? [0, 0, 1] : [0, 1, 0];
    const right = pitch ? [1, 0, 0] : [Math.cos(turn(yaw)), 0, Math.sin(turn(yaw))];
    for (let y = 0; y < size; ++y) for (let x = 0; x < size; ++x) {
      const u = 2 * (x + .5) / size - 1, v = 1 - 2 * (y + .5) / size, long = Math.hypot(1, u, v);
      const d = [0, 1, 2].map((i) => (forward[i] + u * right[i] + v * up[i]) / long);
      if (d[1] <= 0) continue;
      const room = 4 / size ** 2 / long ** 3 / Math.PI, near = !pitch && d[0] * state.sun[0] + d[1] * state.sun[1] + d[2] * state.sun[2] > Math.cos(turn(1.2));
      // The disc of the sun has its own way to a surface. The ring around it stands for the sky before it.
      const i = 3 * (y * size + (near ? Math.max(0, x - 8) : x));
      for (let c = 0; c < 3; ++c) level[c] += seen.light[i + c] * d[1] * room, upright[c] += seen.light[i + c] * (pitch ? Math.abs(d[2]) / 2 : Math.max(0, d[2])) * room; // The half above it, whichever way the camera lies.
    }
  }
  const land = mean(await see('x=0 z=0 y=2 pitch=-90 fov=10')), open = mean(await see('x=300 z=300 y=1200 pitch=-90 fov=120'), 1); // With the shade of many clouds.
  const above = mean(await see('x=0 z=40 y=1.7 pitch=90 fov=40')), mirror = mean(await see('x=0 z=40 y=1.7 pitch=-90 fov=40'));
  const wall = mean(await see('x=40 z=5 y=2 fov=20')), ceiling = mean(await see('x=-40 z=0 y=1 pitch=90 fov=20'));
  let wide = open;
  if (name === 'storm') { // Each picture shows 8 km by 8 km, so 36 show all of it.
    wide = [0, 0, 0];
    for (let i = 0; i < 36; ++i) mean(await see(`x=${8000 * (i % 6) - 20000} z=${8000 * Math.floor(i / 6) - 20000} y=1200 pitch=-90 fov=${2 * Math.atan(4000 / 1200) * 180 / Math.PI}`), 1).forEach((v, c) => wide[c] += v / 36);
  }
  const onWall = (from) => upright.map((v, c) => .8 * (v + .5 * from[c])), onCeiling = (from) => from.map((v) => .8 * v);
  const rows = [['land', land, level.map((v) => .8 * v)], ['mirror', mirror, above], ['wall', wall, onWall(wide)], ['ceiling', ceiling, onCeiling(wide)]];
  const show = (c) => c.map((v) => v.toFixed(4)).join(' ');
  console.log(`${name}: sky above ${show(above)}, open land ${show(open)}, sun ${show(state.light)}`);
  if (wide !== open) {
    console.log(`  land of the 48 km around ${show(wide)}, ${(luma(wide) / luma(open)).toFixed(3)} of the land close by`);
    console.log(`  to the land close by, without a limit: wall ${(luma(wall) / luma(onWall(open))).toFixed(3)}, ceiling ${(luma(ceiling) / luma(onCeiling(open))).toFixed(3)}`);
  }
  return rows.map(([what, is, wants]) => {
    // The land that a wall and a ceiling see is measured from high above, through more air than they have before them.
    const share = luma(is) / luma(wants), hue = is.map((v, c) => v / wants[c] / share), limit = (gaps.includes(name) ? .1 : .05) * (what === 'land' || what === 'mirror' ? 1 : name === 'low' ? 3 : 2);
    const good = Math.abs(share - 1) < limit && hue.every((v) => Math.abs(v - 1) < limit);
    console.log(`  ${what.padEnd(8)} ${show(is)}  of the sky seen ${show(wants)}  ${share.toFixed(3)} of it, colour ${hue.map((v) => v.toFixed(3)).join(' ')}${good ? '' : '  LIMIT NOT MET'}`);
    return good;
  }).every(Boolean);
}

// Nothing of the sun, the moon or the blue sky comes through a deck three kilometres thick, on any tier. The deck is the same
// when the clouds came in play as behind a cut, and none of it is missing once the sky says that no cloud is still to come.
async function deckOf(visitor) {
  let failed = 0;
  for (const tier of [1, 2, 3]) for (const [when, light] of Object.entries({ day: 'sun=50 azimuth=40 yaw=40', night: 'sun=-40 moon=50 moon-azimuth=40 yaw=40 ev=16' })) {
    const say = (more) => `width=${size} height=${size} ev=0 temporal=0 pitch=50 fov=70 tier=${tier} clouds=1 heaps=0 cloud-depth=3200 ${light} ${more}`, found = [];
    for (const way of ['in play', 'behind a cut', 'later']) {
      await visitor(way === 'in play', async (page) => {
        const draw = (k, more = '') => page.evaluate(([s, k]) => window.draw(s, k), [say(more), k]);
        let frame = way === 'behind a cut' ? 0 : 1, state;
        do state = await draw(frame++); while (state.coming && frame < 3000);
        for (const end = frame + (way === 'behind a cut' ? 70 : 320); frame < end;) await draw(frame++); // They grow for a second. A picture forgets the thinner ones over a few more.
        const seen = await lightIn(page, (c) => draw(frame++, `channel=${c}`)), each = [];
        for (let i = 0; i < seen.length; i += 3) each.push(luma([seen[i], seen[i + 1], seen[i + 2]]));
        const mean = each.reduce((a, b) => a + b, 0) / each.length, most = Math.max(...each), least = Math.min(...each);
        found.push({ way, mean, most: most / mean, least: least / mean });
      });
    }
    for (const { way, mean, most, least } of found) {
      const good = most < 2 && least > .3 && Math.abs(mean / found[1].mean - 1) < .1;
      failed += !good;
      console.log(`deck of tier ${tier} by ${when}, ${way.padEnd(12)} ${mean.toExponential(3)}, the brightest pixel ${most.toFixed(2)} of that, the darkest ${least.toFixed(2)}${good ? '' : '  LIMIT NOT MET'}`);
    }
  }
  assert.equal(failed, 0, `${failed} decks have holes or let the sun through`);
}

const [way, ...rest] = process.argv.slice(2);
if (way === '--off' && rest.length === 3) await without(...rest);
else if (way === '--light' && rest.length > 0) {
  const [player, ...names] = rest, failed = [];
  await visit(player, async (page) => {
    for (const name of names.length ? names : Object.keys(skies)) if (!await lightOf(page, name)) failed.push(name);
  });
  assert.equal(failed.length, 0, `The light is not that of the sky: ${failed.join(', ')}`);
} else if (way === '--deck' && rest.length === 1) {
  // A new page for clouds that come in play, whose programs and maps are not there yet.
  let page, close;
  const visitor = async (fresh, use) => {
    if (fresh || !page) {
      await close?.();
      await new Promise((ready, fail) => {
        const over = visit(rest[0], (opened) => new Promise((done) => { page = opened, close = () => (done(), over), ready(); }));
        over.catch(fail);
      });
    }
    await use(page);
  };
  try { await deckOf(visitor); } finally { await close?.(); }
} else if (way === '--windows' && rest.length >= 2) await onWindows(...rest);
else if (way === '--web' && rest.length > 2) {
  const [player, out, ...names] = rest;
  mkdirSync(out);
  const all = { ...off, ...Object.fromEntries(Object.entries({ ...windows, ...cards }).map(([name, [settings]]) => [name, settings])) };
  for (const name of names)
    await visit(player, async (page) => console.log(name, JSON.stringify((await shoot(page, all[name], join(out, `${name}.png`))).state)));
} else {
  console.error('Usage: node open-sky.mjs --off <player> <player of the engine before> <new folder> | --web <player> <new folder> <name>... | --light <player> [<name>...] | --deck <player> | --windows <folder of the players> <new folder> [<name>...]');
  process.exitCode = 2;
}
