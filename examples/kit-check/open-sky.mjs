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
//     measures the light of the sky on white land, a wall, a ceiling and in a mirror against the sky that a camera sees there.
//     `rooms` measures how light that bounces follows the clouds, in a room and under a roof. `panes` compares three plates that
//     blend with solid ones: they stand in the same air and in the shade of the same clouds
//   node open-sky.mjs --deck <player>
//     looks at a thick closed deck, whose clouds come in play and behind a cut: no hole, no sun and no moon through it
//   node open-sky.mjs --windows <folder of the players> <new folder> [<name>...]
//     draws the sky, and rain, snow and mist in a street, with Direct3D 12 on the processor (WARP), for a computer without a graphics
//     card. Every picture must show something, and the debug layer of Windows must have nothing to say. Takes 13 to 25 minutes, and
//     stops after 40, or a shot after 8
//   node open-sky.mjs --rooms <folder of the players> <new folder>
//     measures `rooms` with the graphics card of a Windows computer, where the grid on surfaces can trace rays
//   node open-sky.mjs --rays <folder of the players> <new folder> [--software]
//     compares ray-traced shadows of the sun with shadow maps while clouds pass, with a card that traces rays
// Needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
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
const passing = `width=1280 height=720 ev=-.7 lobes=0 yard=1 rooms=1 land=.8 sun=35 clouds=.5 tier=2 x=40 z=-26 y=3 pitch=-8 drift=1500 drift-step=5 frames=60`; // Posts, a roof and a tower in the sun.
const under = `${solid} yard=1 rooms=1 land=.8 sun=35 clouds=1 heaps=0 cloud-depth=1500 tier=1 x=40 z=-33 y=1.7`; // A roof under a closed deck.
const models = 'ev=-.7 lobes=0 sun=35 clouds=.5 cirrus=.3 weather=1 rain=10 knobs=24 y=3 pitch=2 yaw-step=2';
const two = 'width=512 height=120 ev=-.7 targets=1 probes=1 lobes=0 yard=1 rooms=1 land=.8 sun=35 clouds=.5 cirrus=.3 x=40 z=-33 y=1.7 weather=1 closed=0 wet=0 puddles=0 fog=1 fog-density=.002 rain=8 rain-from=5 turn=2 to-width=640 to-height=144';
const windows = {
  solid: [`${solid} sun=35 frames=4`, 'checked'], low: [`${solid} sun=35 clouds=.4 cirrus=.5 tier=1 frames=4`, 'checked'], settled: [`${solid} sun=35 clouds=.4 cirrus=.5 tier=1 frames=40`],
  turning: [`width=480 height=270 lobes=0 sun=34 azimuth=75 clouds=.5 pitch=14 tier=2 auto=1 film=1 yaw-step=.0833 frames=40`],
  medium: [`${solid} sun=20 clouds=.4 cirrus=.4 ripples=.3 tier=2 frames=8`, 'checked'], high: [`${solid} sun=35 clouds=.4 cirrus=.4 tier=3 frames=8`],
  storm: [`${solid} sun=35 clouds=.1 storm=5000 storm-z=-25000 tier=2 frames=8`],
  storms: [`${solid} sun=35 clouds=.1 storm=5000 storm-x=-8000 storm-z=-25000 joins=8 tier=2 frames=14`, 'checked'], // The array of storms grows in play.
  changing: [`width=320 height=180 ev=-1.5 lobes=0 sun=35 clouds=.25 cover-to=.9 blend-step=.0125 storm=5000 storm-z=-25000 pitch=14 fov=60 tier=2 time-step=.1 frames=75`, 'checked'], // Half way from fair weather to a closed sky: two sets of clouds.
  dusk: [`width=480 height=270 ev=1 lobes=0 sun=4 clouds=.35 cirrus=.6 tier=2 frames=8`],
  night: [`width=480 height=270 ev=17 lobes=0 sun=-30 moon=40 clouds=.3 tier=2 frames=4`],
  stars: [`width=480 height=270 ev=22 lobes=0 sun=-50 moon=-40 stars-turn=4.9 pole-azimuth=180 galaxy-light=3 pitch=30 fov=74 tier=3 frames=4`, 'checked'], // Without a moon.
  above: [`${solid} sun=35 clouds=.4 y=3500 pitch=-15 tier=2 frames=8`],
  rain: [`${solid} sun=35 clouds=1 rain=10 wind=3 wet=1 puddles=.4 lamps=1 frames=4`, 'checked', 'weather'],
  strike: [`width=480 height=270 ev=-2 lobes=0 sun=-25 moon=-30 clouds=1 rain=12 wind=2 wet=1 puddles=.6 storm=2600 storm-x=6 storm-z=-16 flashes=10 flash-number=6 flash=.06 strength=1000 tier=2 frames=4`, 'checked', 'weather'], // Behind the houses.
  many: [`${solid} sun=35 clouds=.4 tier=2 samples=4 temporal=0 reversed=1 frames=3`, 'checked'],
  partners: [`${solid} sun=20 clouds=.4 cirrus=.4 tier=2 fog=1 volumes=1 probes=1 mirrors=1 ao=1 contact=1 scale=67 bloom=.3 frames=4`, 'checked'],
  bounce: [`${under} probes=1 ao=2 frames=40`, 'checked'], // The probes still hold the light from before the clouds in the first frames.
  grid: [`${under} probes=3 frames=4`, 'checked'], patches: [`${under} patches=1 bounce=8 frames=4`, 'checked'],
  snow: [`${solid} sun=30 rain=3 temperature=-3 cover=40 wind=1 frames=4`, 'checked', 'weather'],
  mist: [`${solid} sun=20 closed=0 mist=.06 mist-top=2 dust=.002 fog=1 frames=4`, 'checked', 'weather'],
  panes: [`${solid} yard=1 land=.8 sun=35 clouds=.6 tier=2 x=300 z=300 y=60 fov=60 panes=3 frames=8`, 'checked'], // Plates far away, half of each blends.
  'wet-panes': [`${solid} sun=35 clouds=.6 rain=10 wet=1 x=62 y=3 z=20 pitch=-70 fov=50 mirrors=0 ao=0 frames=8`, 'checked', 'weather'], // And one in the rain.
  wet: [`width=480 height=270 nosky=1 ambient=.3 sunlight=1 rain=10 wet=1 puddles=.6 mirrors=0 ao=0 frames=3`, 'checked', 'weather'],
  // Models that the engine draws in clusters and hides behind others, while the camera turns.
  clusters: [`width=384 height=216 ${models} tier=1 yaw=-20 rain-from=2 rests=5 frames=8`, 'checked'],
  // Two views beside the window, drawn before it. Haze and rain come in play, and the window is larger for two frames.
  targets: [`${two} tier=1 fog-from=2 turn-at=7 turn-back=2 frames=12`, 'checked'],
};
// The same places for longer, and once more with the setting at the end, which must give the same picture. By name only, because rain
// takes the processor of Windows about a second for each view.
const pairs = {
  'same-clusters': [`width=480 height=270 ${models} tier=2 yaw=-24 rests=12 frames=20`, 'checked', 'open-sky', 'clusters=0'],
  'same-targets': [`${two} tier=2 fog-from=3 turn-at=8 turn-back=3 frames=30`, 'checked', 'open-sky', 'targets=0'],
  // The last frame is lost in a pass of the game and drawn again. The clouds must go on as if it had not been.
  'same-lost': [`${solid} sun=35 clouds=.8 tier=1 temporal=0 lost=24 frames=25`, 'checked', 'open-sky', 'lost=0'],
};
const change = (settings, changes) => [...settings.split(' ').filter((each) => !changes.some((one) => one.split('=')[0] === each.split('=')[0])), ...changes].join(' ');
// For a real card, by name only. WARP of the runner takes minutes for the program that has lobes and shadow pages and
// draws glass black or white and cloth grey (26 December 2026). An RTX 4090 draws the same files right in a second.
const cards = {
  clear: [`${small} sun=35 frames=3`, 'checked'], 'glass-alone': [`${small} nosky=1 baked=1 frames=3`, 'checked'],
  'cloth-alone': [`${small} nosky=1 baked=1 cloth=1 frames=3`, 'checked'],
  // The same place with shadow maps and with rays, below clouds that pass.
  maps: [`${passing} rays=0`, 'checked'], rays: [`${passing} rays=1`, 'checked'],
};

// What is wrong in a picture of even places, in the browser and on Windows.
// Rays through clouds that last must follow an exposure that moves, or dark dots show in the clouds. And the pattern of steps.slang must be
// in the picture, also behind the output pass of a new game: `share` is about 1 with it and 0 without.
function marks({ width, height, data }) {
  const light = Float32Array.from({ length: width * height }, (_, i) => luma(data.subarray(4 * i, 4 * i + 3))), near = new Float32Array(25);
  const pattern = (x, y) => { const v = 52.9829189 * ((x * .06711056 + y * .00583715) % 1); return v % 1 - .5; };
  let dots = 0, both = 0, own = 0;
  for (let y = 2; y < height - 2; ++y) for (let x = 2; x < width - 2; ++x) {
    let sum = 0;
    for (let i = 0; i < 25; ++i) sum += near[i] = light[(y + Math.floor(i / 5) - 2) * width + x + i % 5 - 2];
    const middle = near.sort()[12], here = light[y * width + x];
    if (middle - here > 6 && near.filter((v) => Math.abs(v - middle) < 3).length > 17) ++dots;
    if (near[24] - near[0] < 4) both += (here - sum / 25) * pattern(x, y), own += pattern(x, y) ** 2;
  }
  return { dots, share: both / own };
}
// A grey roof under a grey deck has few colours. So the light of its parts is compared with that of the land far away, which no
// bounced light reaches: the land behind the roof and near it is as bright, and the roof from below and its posts, which the
// land lights, a little darker. Where a part gets no light it is black. A part is left, top, right and bottom in a picture of
// 480 by 270, and the least and most that it may have of the brightness that the screen shows of the far land.
const parts = {
  'the roof from below': [180, 70, 300, 98, .7, 1.05], 'a post': [60, 80, 74, 230, .7, 1.05],
  'the land 40 m away': [180, 144, 300, 148, .85, 1.1], 'the land 25 m away': [180, 149, 300, 156, .85, 1.1],
  'the land 15 m away': [180, 158, 300, 168, .85, 1.1], 'the land 10 m away': [180, 172, 300, 184, .85, 1.1],
  'the land near the roof': [180, 190, 300, 262, .8, 1.1],
};
const even = ({ width, data }) => {
  const light = (place) => {
    const [left, top, right, bottom] = place.slice(0, 4).map((at) => at * width / 480);
    let sum = 0;
    for (let y = top; y < bottom; ++y) for (let x = left; x < right; ++x) sum += luma(data.subarray(4 * (y * width + x)));
    return sum / (right - left) / (bottom - top);
  };
  const far = light([180, 137, 300, 140]), shares = Object.entries(parts).map(([part, place]) => [part, light(place) / far, ...place.slice(4)]);
  return shares.every(([, share, least, most]) => share >= least && share <= most) ? []
    : [`the land far away has a brightness of ${far.toFixed(1)}, and of that has ${shares.map(([part, share, least, most]) => `${part} ${share.toFixed(2)} (${least} to ${most})`).join(', ')}`];
};
// The brightness on both sides of a seam, eight pixels wide and two away from it. Left is solid, and right blends.
const beside = (seams) => ({ width, data }) => seams.flatMap(([what, seam, top, bottom]) => {
  const [left, right] = [seam - 10, seam + 2].map((from) => {
    let sum = 0;
    for (let y = top; y < bottom; ++y) for (let x = from; x < from + 8; ++x) sum += luma(data.subarray(4 * (y * width + x)));
    return sum / 8 / (bottom - top);
  });
  return Math.abs(right / left - 1) < .02 ? [] : [`what blends ${what} has ${(right / left).toFixed(3)} of the brightness of what is solid (${left.toFixed(1)})`];
});
// The plate fills the picture. Dry it shows a brightness of 89, half wet 74 and wet 61.
const wetPlate = (picture) => {
  let sum = 0;
  for (let y = 90; y < 180; ++y) for (let x = 180; x < 300; ++x) sum += luma(picture.data.subarray(4 * (y * picture.width + x)));
  const now = sum / 90 / 120;
  return [...beside([['in the rain', 240, 90, 180]])(picture), ...now > 50 && now < 68 ? [] : [`the plate has a brightness of ${now.toFixed(1)}, not that of a wet one (50 to 68)`]];
};
// A flash is the only light in that street but for its windows. Without its light on surfaces the road has a brightness of 1 and the wall of 3.
const struck = ({ width, data }) => Object.entries({ 'the sky': [230, 20, 270, 60, 55, 95], 'the road': [150, 200, 260, 250, 14, 36], 'the wall on the left': [60, 60, 100, 100, 15, 32] }).flatMap(([part, [left, top, right, bottom, least, most]]) => {
  let sum = 0;
  for (let y = top; y < bottom; ++y) for (let x = left; x < right; ++x) sum += luma(data.subarray(4 * (y * width + x)));
  const now = sum / (right - left) / (bottom - top);
  return now > least && now < most ? [] : [`${part} has a brightness of ${now.toFixed(1)} in a flash (${least} to ${most})`];
});
// Blocks of 8 by 8 pixels of two pictures, from a corner of each: the mean and the largest step between them, of 255.
const apart = (a, [ax, ay], b, [bx, by], width, height) => {
  let sum = 0, most = 0, count = 0;
  for (let v = 0; v + 8 <= height; v += 8) for (let u = 0; u + 8 <= width; u += 8) {
    let step = 0;
    for (let y = v; y < v + 8; ++y) for (let x = u; x < u + 8; ++x) step += luma(a.data.subarray(4 * ((ay + y) * a.width + ax + x))) - luma(b.data.subarray(4 * ((by + y) * b.width + bx + x)));
    sum += Math.abs(step) / 64, most = Math.max(most, Math.abs(step) / 64), ++count;
  }
  return { mean: sum / count, most };
};
const differs = (what, { mean, most }, limits) => mean < limits[0] && most < limits[1] ? [] : [`${what} differs by ${mean.toFixed(2)} of 255 and by up to ${most.toFixed(1)} (${limits.join(' and ')})`];
const lightOn = ({ width, data }, left, top, right, bottom) => {
  let sum = 0;
  for (let y = top; y < bottom; ++y) for (let x = left; x < right; ++x) sum += luma(data.subarray(4 * (y * width + x)));
  return sum / (right - left) / (bottom - top);
};
// The HUD lays both views over the left half of the window. The first stands where the window does and is half as wide, so between a
// quarter and a half of the width it shows what the window shows a quarter further to the right. The roof from below has .95 of the
// brightness of the land, and 1.1 while probes hold the light from before the clouds.
const besides = (picture, state, alone, settings) => {
  const { width, height } = picture, quarter = width / 4, of = (key) => Number(new RegExp(`(?:^| )${key}=(\\S+)`).exec(settings)[1]);
  const roof = lightOn(picture, 258, 30, 295, 40) / lightOn(picture, 400, 75, 500, 110), since = of('frames') - 1 - of('turn-at') - of('turn-back');
  return [
    ...alone ? differs('the window beside two views', apart(picture, [2 * quarter, 0], alone, [2 * quarter, 0], 2 * quarter, height), [.5, 3]) : [],
    ...differs('a view from the same place', apart(picture, [quarter, 0], picture, [2 * quarter, 0], quarter, height), [2, 12]),
    !(roof > .85 && roof < 1.02) && `the roof from below has ${roof.toFixed(2)} of the brightness of the land (.85 to 1.02)`,
    state.history !== since && `the window has ${state.history} frames since its size changed, not ${since}`, !state.sheltered && 'the roof keeps no rain off', !(state.drops > 1000) && `${state.drops} drops fall`,
  ].filter(Boolean);
};
// Two rows of eight models. Each has a brightness of about 80, and what is behind them 104 to 128 in the upper row.
const rows = [78, 111].flatMap((y) => [87, 122, 158, 196, 234, 276, 318, 362].map((x) => [x, y]));
const clustered = (picture, state, levels) => [
  ...levels ? differs('what clusters draw', apart(picture, [0, 0], levels, [0, 0], picture.width, picture.height), [.5, 6])
    : rows.map(([x, y]) => [x, y, lightOn(picture, x - 7, y - 7, x + 7, y + 7)]).filter(([,, now]) => now < 66 || now > 94).map(([x, y, now]) => `the model at ${x}, ${y} has a brightness of ${now.toFixed(1)} (66 to 94)`),
  !state.clustered && `no clusters: ${state.why}`, !(state.draws > 11 && state.clusters > 500) && `${state.draws} models have ${state.clusters} clusters`,
  !state.hides && `nothing hides behind others: ${state.whyNot}`, !state.sheltered && 'nothing keeps the rain off',
  'browser' in state && !state.skipped && 'no frame did without a second look',
].filter(Boolean);
const wrong = {
  clusters: clustered, targets: besides, 'same-clusters': clustered, 'same-targets': besides,
  'same-lost': ({ data }, state, whole) => {
    const { pixels, most } = differ(data, whole.data);
    return most > 1 ? [`the picture after a lost frame differs in ${pixels} pixels by up to ${most}/255`] : [];
  },
  panes: beside([['at 400 m', 146, 102, 122], ['at 1500 m', 240, 102, 122], ['at 5000 m', 334, 102, 122]]), 'wet-panes': wetPlate, strike: struck,
  bounce: even, grid: even, patches: even,
  turning: (picture) => { const { dots, share } = marks(picture); return [dots > 9 && `${dots} dots`, !(share > .5) && `the pattern that hides steps is not in it (${share.toFixed(2)})`].filter(Boolean); },
};

// Opens a player in a browser and hands its page to `use`.
async function visit(player, use) {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => { const { port } = probe.address(); probe.close(() => done(port)); });
  });
  const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../tools/serve.mjs'), String(port), player]);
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
  const waits = () => state.coming || state.sky?.endsWith?.(' coming'); // The weather player says it with its reason.
  for (let tries = 0; waits() && tries < 2000; ++tries) { // The browser compiles what draws clouds meanwhile.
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
// shot of the cards with the processor, and `low:card` one of the others with the card.
const watch = (id, one) => `$p = Get-Process -Id ${id}; ${one ? '$p.ProcessorAffinity = 1; ' : ''}$most = 0; $free = 1e9
  while (!$p.HasExited) { $p.Refresh(); $most = [Math]::Max($most, $p.PagedMemorySize64); $free = [Math]::Min($free, (Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory); Start-Sleep -Milliseconds 500 }
  "it took up to $([int]($most / 1MB)) MB, and the computer had $([int]($free / 1KB)) MB left"`;
async function onWindows(players, out, ...names) {
  mkdirSync(out, { recursive: true });
  const waiting = names.length ? names : Object.keys(windows), failed = [], began = Date.now(), end = began + 2400000;
  const draw = async (order) => {
    const [shot, way = ''] = order.split(':'), ways = way.split('+'), name = order.replace(/[^\w.-]/g, '-'), one = ways.includes('one'), traced = ways.includes('traced');
    const [usual, how, player = 'open-sky', twin] = windows[shot] ?? cards[shot] ?? pairs[shot], settings = change(usual, ways.filter((each) => each.includes('=')));
    const folder = join(out, name), list = join(out, `${name}.txt`), parts = [], began = Date.now();
    writeFileSync(list, `${name} | ${settings}\n${twin ? `${name}-twin | ${change(settings, [twin])}\n` : ''}`);
    const code = await new Promise((done, fail) => {
      const child = spawn(resolve(players, `${player}-player`, `kit-check-${player}.exe`), [folder, list, ...((!cards[shot] && !ways.includes('card')) || ways.includes('software') ? ['--software'] : []), ...((how || way) && !ways.includes('bare') ? ['--debug'] : []), ...(traced ? ['--trace'] : [])],
                          { windowsHide: true, timeout: Math.max(1000, Math.min(480000, end - Date.now())) });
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
      const drawn = PNG.sync.read(readFileSync(join(folder, `${name}.png`))), picture = lookAt(drawn), other = twin && PNG.sync.read(readFileSync(join(folder, `${name}-twin.png`)));
      const line = player === 'open-sky' && readFileSync(join(folder, 'states.txt'), 'utf8').split('\n').find((each) => each.startsWith(`${name} `));
      found.push(...wrong[shot]?.(drawn, line && JSON.parse(line.slice(line.indexOf('{'))), other, settings) ?? []);
      if ((picture.colours < 1000 && ![even, wetPlate, besides].includes(wrong[shot])) || picture.brightness < 3 || picture.brightness > 95) found.push(`it has ${picture.colours} colours and a brightness of ${picture.brightness}%`);
    } catch (error) { found.push(`it was not drawn: ${error.message}`); }
    const times = output.split('\n').filter((text) => / s until /.test(text)).map((text) => text.trim().slice(text.indexOf(':') + 2)).join('. ');
    console.log(`${found.length ? 'FAILED' : 'ok'}  sky on Windows, ${name}, ${Math.round((Date.now() - began) / 1000)} s${times && `: ${times}`}`);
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

// Clouds shade the sun in light that bounces as they shade what the camera draws. `look` draws settings and says how bright
// each picture is in green, and which technique made the bounce (gpu::DiffuseTechnique). Three ways add the light of the
// sun that land gives back, so what they add must fall as the sun on open land does. Probes hold all light. The underside of
// a roof on posts sees nothing but land, so it must get darker with the land. In a storm a room is not judged: its window
// looks at the bright sky beside the storm.
const bounces = { none: '', probes: 'probes=1', 'traced occlusion': 'probes=1 ao=2', grid: 'probes=2', 'grid with rays': 'probes=3', 'sun map': 'bounce=8', patches: 'patches=1 bounce=8 lobes=0' };
async function roomsOf(look) {
  const views = { land: 'x=0 z=20 y=2 pitch=-90', room: 'x=-40 z=-38.5 y=1.5', roof: 'x=40 z=-40 y=1 pitch=90', 'under the roof': 'x=40 z=-40 y=2 pitch=-90' }, order = [];
  for (const [way, how] of Object.entries(bounces)) for (const name of ['clear', 'closed', 'storm'])
    for (const [view, at] of Object.entries(views)) order.push({ way, name, view, settings: `${yard} rooms=1 ${how} ${skies[name]} ${at} fov=30 channel=1` });
  const seen = await look(order.map(({ settings }) => settings)), at = (way, name, view) => seen[order.findIndex((o) => o.way === way && o.name === name && o.view === view)];
  const light = (...key) => at(...key).light, sunOn = (name) => light('none', name, 'land') - light('none', name, 'under the roof'); // No sun gets under it.
  let good = true, rows = 0;
  const say = (way, name, view, text, right) => {
    good &&= right;
    ++rows;
    console.log(`rooms, ${way.padEnd(16)} ${name.padEnd(6)} ${view.padEnd(14)} ${light(way, name, view).toFixed(4)}, clear ${light(way, 'clear', view).toFixed(4)}: ${text}${right ? '' : '  LIMIT NOT MET'}`);
  };
  for (const way of Object.keys(bounces).slice(1)) {
    if (way === 'grid with rays' && at(way, 'clear', 'land').bounce !== 2) {
      console.log(`rooms, ${way.padEnd(16)} not here, this device takes the grid without`);
      continue;
    }
    const before = rows;
    for (const name of ['closed', 'storm']) for (const view of ['room', 'roof', 'under the roof']) {
      if (at(way, 'clear', 'land').bounce === 3) {
        const now = light(way, name, view), even = light(way, 'clear', view) * light(way, name, 'land') / light(way, 'clear', 'land'), follows = now / even;
        say(way, name, view, `${follows.toFixed(2)} of what the land outside keeps`, (name === 'storm' && view === 'room') || (now > even / 1.6 - step(now) && now < even * 1.6 + step(now)));
        continue;
      }
      const added = (sky) => light(way, sky, view) - light('none', sky, view), sun = Math.max(0, sunOn(name) / sunOn('clear'));
      if (added('clear') < .005) continue; // Nothing bounces there.
      const kept = added(name) / added('clear');
      say(way, name, view, `it adds ${added(name).toFixed(4)}, ${kept.toFixed(2)} of clear, and the land has ${sun.toFixed(2)} of the sun`, Math.abs(kept - sun) < Math.max(.1, step(light(way, name, view)) / added('clear')));
    }
    if (rows === before) {
      good = false;
      console.log(`rooms, ${way.padEnd(16)} adds no light anywhere  LIMIT NOT MET`);
    }
  }
  console.log(`rooms: ${good ? 'all right' : 'NOT RIGHT'}, ${rows} rows, the grid was made ${at('grid with rays', 'clear', 'land').bounce === 2 ? 'with' : 'without'} rays`);
  return good;
}
// Probes do not repeat to the byte with Direct3D 12, so the mean of a picture may be off by one step of 255 as a screen shows it.
const step = (light) => { const shown = Math.max(0, light) ** (1 / 2.2) + 1 / 255; return shown ** 2.2 - Math.max(0, light); };
const settled = 90; // Frames. Probes need about 60 after the camera jumps.
// The mean of a picture that `channel` drew.
function green(png) {
  const { data } = PNG.sync.read(png), one = new DataView(new ArrayBuffer(4));
  let sum = 0;
  for (let i = 0; i < data.length; i += 4) {
    one.setUint32(0, ((data[i] << 24) | (data[i + 1] << 16) | (data[i + 2] << 8)) >>> 0);
    sum += one.getFloat32(0);
  }
  return 4 * sum / data.length;
}
// Plates at 400, 1500 and 5000 metres, in the middle third of the height. Only what blends has no shorter program in a browser.
async function panesOf(page) {
  const seen = [];
  for (const kind of [1, 2]) {
    const draw = (k, more = '') => page.evaluate(([s, k]) => window.draw(s, k), [`${yard} sun=35 clouds=.6 tier=2 x=300 z=300 y=60 fov=60 panes=${kind} ${more}`, k]);
    let state = await draw(0), frame = 1;
    for (let tries = 0; state.coming && tries < 2000; ++tries) await new Promise((done) => setTimeout(done, 16)), state = await draw(0);
    for (; frame < 100; ++frame) await draw(frame);
    const light = await lightIn(page, (c) => draw(frame++, `channel=${c}`));
    seen.push([-.4, 0, .4].map((side) => {
      const sum = [0, 0, 0], middle = [side, .1].map((v, i) => size / 2 * (1 + (i ? -1 : 1) * v / Math.tan(Math.PI / 6))), wide = 12;
      for (let y = Math.round(middle[1] - wide / 2); y < middle[1] + wide / 2; ++y) for (let x = Math.round(middle[0] - wide); x < middle[0] + wide; ++x)
        for (let c = 0; c < 3; ++c) sum[c] += light[3 * (y * size + x) + c];
      return sum;
    }));
  }
  return [400, 1500, 5000].map((away, i) => {
    const shares = seen[1][i].map((v, c) => v / seen[0][i][c]), good = shares.every((v) => Math.abs(v - 1) < .02);
    console.log(`panes: at ${away} m what blends has ${shares.map((v) => v.toFixed(3)).join(' ')} of the light of what is solid${good ? '' : '  LIMIT NOT MET'}`);
    return good;
  }).every(Boolean);
}
const roomsIn = (page) => roomsOf(async (all) => {
  const seen = [];
  for (const settings of all) {
    const draw = (k) => page.evaluate(([s, k]) => window.draw(s, k), [settings, k]);
    let state = await draw(0);
    for (let tries = 0; state.coming && tries < 2000; ++tries) state = await draw(0);
    for (let k = 1; k < settled; ++k) state = await draw(k);
    seen.push({ light: green(await page.locator('#view').screenshot()), bounce: state.bounce });
  }
  return seen;
});
// The same with a player of Windows, where the grid on surfaces can trace rays.
const onCard = (players, out, name, software) => async (all) => {
  mkdirSync(out, { recursive: true });
  const list = join(out, `${name}.txt`), folder = join(out, name);
  writeFileSync(list, all.map((settings, i) => `${i} | ${settings}${/frames=/.test(settings) ? '' : ` frames=${settled}`}\n`).join(''));
  const minutes = software ? 5 : 15, began = Date.now(), { status, stderr } = spawnSync(resolve(players, 'open-sky-player', 'kit-check-open-sky.exe'), [folder, list, ...(software ? ['--software'] : [])], { encoding: 'utf8', windowsHide: true, timeout: minutes * 60000 });
  assert.equal(status, 0, stderr || `Nothing came within ${minutes} minutes`);
  console.log(`${name}: ${all.length} pictures in ${Math.round((Date.now() - began) / 1000)} s`);
  const states = readFileSync(join(folder, 'states.txt'), 'utf8').trim().split('\n').map((line) => JSON.parse(line.slice(line.indexOf(' '))));
  return all.map((_, i) => ({ ...states[i], light: green(readFileSync(join(folder, `${i}.png`))) }));
};
// Rays and shadow maps say what objects hide of the sun, and clouds shade what is left of it either way. So land looks the
// same with both while clouds pass over it, and the shade below a roof does not get darker twice.
// The processor instead of a card gets one pair, and need not trace.
async function raysOf(look, software) {
  const places = { 'open land': 'x=0 z=20 y=2 pitch=-90', 'under the roof': 'x=40 z=-40 y=2 pitch=-90' }, pairs = [], sky = software ? skies.broken.replace('tier=2', 'tier=1') : skies.broken;
  for (const [place, at] of Object.entries(places)) for (let drift = 0; drift < 4000; drift += 500)
    pairs.push({ place, drift, settings: `${yard} rooms=1 ${sky} ${at} fov=30 channel=1 drift=${drift} drift-step=5 frames=${software ? 6 : 40}` });
  if (software) pairs.splice(0, pairs.length, pairs[1]);
  const ways = pairs.map(({ settings }) => settings), seen = await look([...ways.map((way) => `${way} rays=0`), ...ways.map((way) => `${way} rays=1`)]), open = [];
  let good = true, most = 0;
  pairs.forEach(({ place, drift }, i) => {
    const maps = seen[i], rays = seen[i + pairs.length], apart = Math.abs(rays.light / maps.light - 1), right = (rays.rays || software) && !maps.rays && apart < .03;
    good &&= right;
    most = Math.max(most, apart);
    if (place === 'open land') open.push(rays.light);
    console.log(`rays, ${place.padEnd(14)} drift ${String(drift).padEnd(4)} maps ${maps.light.toFixed(4)}, rays ${rays.light.toFixed(4)}${rays.rays ? '' : ', but no rays were drawn'}${right ? '' : '  LIMIT NOT MET'}`);
  });
  const range = Math.max(...open) / Math.min(...open), passed = software || range > 1.5;
  if (!software) console.log(`rays, open land gets up to ${range.toFixed(2)} times its least light while clouds pass${passed ? '' : '  LIMIT NOT MET'}`);
  console.log(`rays: ${good && passed ? 'all right' : 'NOT RIGHT'}, ${pairs.length} pairs, ${(100 * most).toFixed(1)}% apart at most, ${seen.slice(pairs.length).filter((one) => one.rays).length} drawn with rays`);
  return good && passed;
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
    for (const name of names.length ? names : [...Object.keys(skies), 'rooms', 'panes']) if (!await (name === 'rooms' ? roomsIn(page) : name === 'panes' ? panesOf(page) : lightOf(page, name))) failed.push(name);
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
else if (way === '--rooms' && rest.length === 2) assert(await roomsOf(onCard(...rest, 'rooms')), 'Light that bounces does not follow the clouds');
else if (way === '--rays' && (rest.length === 2 || rest[2] === '--software')) assert(await raysOf(onCard(rest[0], rest[1], 'rays', rest[2]), rest[2]), 'Ray-traced shadows and clouds do not go together');
else if (way === '--web' && rest.length > 2) {
  const [player, out, ...names] = rest;
  mkdirSync(out);
  const all = { ...off, ...Object.fromEntries(Object.entries({ ...windows, ...cards, ...pairs }).map(([name, [settings]]) => [name, settings])) };
  const bad = [];
  for (const name of names) {
    let twin;
    const other = pairs[name]?.[3];
    if (other) await visit(player, async (page) => { twin = (await shoot(page, change(all[name], [other]), join(out, `${name}-twin.png`))).picture; });
    await visit(player, async (page) => {
      const { state, picture } = await shoot(page, all[name], join(out, `${name}.png`)), found = wrong[name]?.(picture, { ...state, browser: true }, twin, all[name]) ?? [];
      console.log(name, JSON.stringify(state));
      bad.push(...found.map((text) => `${name}: ${text}`));
    });
  }
  assert.equal(bad.length, 0, bad.join(', '));
} else {
  console.error('Usage: node open-sky.mjs --off <player> <player of the engine before> <new folder> | --web <player> <new folder> <name>... | --light <player> [<name>...] | --deck <player> | --windows <folder of the players> <new folder> [<name>...] | --rooms <folder of the players> <new folder> | --rays <folder of the players> <new folder> [--software]');
  process.exitCode = 2;
}
